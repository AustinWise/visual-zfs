use std::ffi::{CString, c_char};
use std::ptr;

use zpool_sys::{
    VZ_MASTER_NODE_OBJ, VZ_PAYLOAD_BPOBJ, VZ_PAYLOAD_BPOBJ_SUBOBJS, VZ_PAYLOAD_ENCRYPTED,
    VZ_PAYLOAD_OBJECT_ARRAY, VZ_PAYLOAD_PACKED_NVLIST, VZ_PAYLOAD_RAW_PREVIEW,
    VZ_PAYLOAD_SA_ATTR_LAYOUTS, VZ_PAYLOAD_SA_ATTR_REG, VZ_PAYLOAD_UINT64_ARRAY, VZ_PAYLOAD_ZAP,
    VZ_PAYLOAD_ZPL_DIR, vz_blkptr_t, vz_bpobj_header_t, vz_checksum_name, vz_compress_name,
    vz_dmu_read_bytes, vz_dnode_detail_free, vz_dnode_detail_t, vz_dnode_get_detail,
    vz_dnode_get_summary, vz_dnode_summary_t, vz_is_directory_object_type,
    vz_objset_check_zpl_path_target, vz_objset_close, vz_objset_get_summary, vz_objset_id_val,
    vz_objset_next_object, vz_objset_object_type, vz_objset_open, vz_objset_rootbp_is_hole,
    vz_objset_special_exists, vz_objset_special_type, vz_objset_summary_t, vz_objset_t, vz_ot_name,
    vz_read_bpobj, vz_sa_bonus_t, vz_spa_t, vz_zap_get_stats, vz_zap_is_binary_key,
    vz_zap_lookup_bytes, vz_zap_lookup_u64, vz_zap_resolve_link, vz_zap_stats_t,
};

use crate::error::ZpoolError;
use crate::format::{
    c_buf_to_string, c_ptr_to_opt_string, c_ptr_to_string, convert_blkptr, dirent_type_name,
    dnode_flag_names, format_display_obj_id, format_posix_mode, format_sa_attr_summary, hex_encode,
    is_printable_cstr, mode_file_type, sa_bswap_name, trim_nul_cstr, zpl_pflag_names,
};
use crate::models::{
    DnodeDetail, DnodeSummary, DslDatasetBonus, DslDirBonus, ObjectDetailResponse,
    ObjectListResponse, ObjectPayload, ObjsetSummary, PathResolveResponse, PathStep, SaAttrEntry,
    SaAttrLayoutEntry, SaAttrRegEntry, SaBonus, SaTimestamp, SaXattrEntry, UsedBreakdown, ZapEntry,
    ZapStats, ZplDirEntry,
};
use crate::nvlist::{NvList, NvValue, OwnedNvList};

use super::{SpaHandle, ZapCursor, libc_errno, map_errno, to_cstring};

const DMU_META_DNODE_OBJECT: u64 = 0;
const DMU_USERUSED_OBJECT: u64 = u64::MAX;
const DMU_GROUPUSED_OBJECT: u64 = u64::MAX - 1;
const DMU_PROJECTUSED_OBJECT: u64 = u64::MAX - 2;

struct ObjsetGuard {
    ptr: *mut vz_objset_t,
}

impl ObjsetGuard {
    fn open(spa: *mut vz_spa_t, objset_id: u64, target: &str) -> Result<Self, ZpoolError> {
        let mut ptr: *mut vz_objset_t = ptr::null_mut();
        let mut err_buf = [0 as c_char; 512];
        let rc = unsafe {
            vz_objset_open(
                spa,
                objset_id,
                &mut ptr,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };
        if rc != 0 {
            return Err(map_errno(rc, target, &err_buf, false));
        }
        Ok(Self { ptr })
    }
}

impl Drop for ObjsetGuard {
    fn drop(&mut self) {
        if !self.ptr.is_null() {
            unsafe { vz_objset_close(self.ptr) };
            self.ptr = ptr::null_mut();
        }
    }
}

struct DnodeDetailGuard(vz_dnode_detail_t);

impl Drop for DnodeDetailGuard {
    fn drop(&mut self) {
        unsafe { vz_dnode_detail_free(&mut self.0) };
    }
}

impl SpaHandle {
    pub fn list_objects(
        &self,
        objset_id: u64,
        after: Option<u64>,
        limit: u32,
        type_filter: Option<&str>,
    ) -> Result<ObjectListResponse, ZpoolError> {
        let limit = match limit {
            0 => 100,
            n if n > 1000 => 1000,
            n => n,
        };
        let clean_filter = type_filter.filter(|s| !s.is_empty());

        let os = ObjsetGuard::open(self.ptr, objset_id, &format!("objset {objset_id}"))?;
        let objset = unsafe { read_objset_summary(self.ptr, os.ptr, objset_id) };
        let root_is_hole = unsafe { vz_objset_rootbp_is_hole(os.ptr) != 0 };

        let mut special_objects = Vec::new();
        if after.is_none() && !root_is_hole {
            const SPECIALS: [u64; 4] = [
                DMU_PROJECTUSED_OBJECT,
                DMU_GROUPUSED_OBJECT,
                DMU_USERUSED_OBJECT,
                DMU_META_DNODE_OBJECT,
            ];
            for sid in SPECIALS {
                if unsafe { vz_objset_special_exists(os.ptr, sid) == 0 } {
                    continue;
                }
                if let Some(filter) = clean_filter {
                    let mut tid: u32 = 0;
                    if unsafe { vz_objset_special_type(os.ptr, sid, &mut tid) != 0 } {
                        continue;
                    }
                    let tname = unsafe { c_ptr_to_string(vz_ot_name(tid)) };
                    if !contains_ascii_ci(&tname, filter) {
                        continue;
                    }
                }
                let mut raw_sum = vz_dnode_summary_t::default();
                if unsafe { vz_dnode_get_summary(os.ptr, sid, &mut raw_sum, ptr::null_mut(), 0) }
                    == 0
                {
                    special_objects.push(convert_dnode_summary(&raw_sum));
                }
            }
        }

        let cursor = after.unwrap_or(0);
        let mut collected: u32 = 0;
        let mut scanned: u32 = 0;
        let mut last_seen = cursor;
        let mut has_more = false;
        let max_scan: u32 = if clean_filter.is_some() {
            50_000
        } else {
            limit + 1
        };

        let mut objects = Vec::new();
        if !root_is_hole {
            let mut obj = cursor;
            while unsafe { vz_objset_next_object(os.ptr, &mut obj) == 0 } {
                scanned += 1;
                if let Some(filter) = clean_filter {
                    let mut tid: u32 = 0;
                    if unsafe { vz_objset_object_type(os.ptr, obj, &mut tid) != 0 } {
                        continue;
                    }
                    let tname = unsafe { c_ptr_to_string(vz_ot_name(tid)) };
                    if !contains_ascii_ci(&tname, filter) {
                        last_seen = obj;
                        if scanned >= max_scan {
                            has_more = true;
                            break;
                        }
                        continue;
                    }
                }

                if collected >= limit {
                    has_more = true;
                    break;
                }

                let mut raw_sum = vz_dnode_summary_t::default();
                if unsafe { vz_dnode_get_summary(os.ptr, obj, &mut raw_sum, ptr::null_mut(), 0) }
                    == 0
                {
                    objects.push(convert_dnode_summary(&raw_sum));
                    collected += 1;
                    last_seen = obj;
                }
            }
        }

        Ok(ObjectListResponse {
            objset,
            special_objects,
            objects,
            next_cursor: has_more.then(|| last_seen.to_string()),
            has_more,
            scanned,
            type_filter: clean_filter.map(str::to_owned),
        })
    }

    pub fn get_object(
        &self,
        objset_id: u64,
        obj_id: u64,
    ) -> Result<ObjectDetailResponse, ZpoolError> {
        let target = format!("objset {objset_id} object {obj_id}");
        let os = ObjsetGuard::open(self.ptr, objset_id, &target)?;
        let objset = unsafe { read_objset_summary(self.ptr, os.ptr, objset_id) };
        let object = unsafe { read_dnode_detail(os.ptr, obj_id, &target)? };
        Ok(ObjectDetailResponse { objset, object })
    }

    pub fn resolve_path(
        &self,
        objset_id: u64,
        posix_path: &str,
    ) -> Result<PathResolveResponse, ZpoolError> {
        let _ = to_cstring(posix_path)?;
        let os = ObjsetGuard::open(self.ptr, objset_id, posix_path)?;

        let mut err_buf = [0 as c_char; 512];
        let check_rc = unsafe {
            vz_objset_check_zpl_path_target(os.ptr, objset_id, err_buf.as_mut_ptr(), err_buf.len())
        };
        if check_rc != 0 {
            return Err(map_errno(check_rc, posix_path, &err_buf, false));
        }

        let c_root_key = CString::new("ROOT").unwrap();
        let mut root_obj: u64 = 0;
        let root_rc = unsafe {
            vz_zap_lookup_u64(
                os.ptr,
                u64::from(VZ_MASTER_NODE_OBJ),
                c_root_key.as_ptr(),
                &mut root_obj,
            )
        };
        if root_rc != 0 {
            return Err(ZpoolError::Zpool {
                code: root_rc,
                message: format!(
                    "failed to lookup ZFS root znode in MASTER_NODE_OBJ (errno {root_rc})"
                ),
            });
        }

        let mut root_type_id: u32 = 0;
        let _ = unsafe { vz_objset_object_type(os.ptr, root_obj, &mut root_type_id) };

        let mut steps = vec![PathStep {
            name: "/".to_string(),
            object_id: root_obj.to_string(),
            dirent_type: "Directory".to_string(),
            type_name: unsafe { c_ptr_to_string(vz_ot_name(root_type_id)) },
        }];

        let mut cur_obj = root_obj;
        let mut cur_type_id = root_type_id;
        let mut norm_path = String::new();

        for comp in posix_path.split('/') {
            if comp.is_empty() || comp == "." {
                continue;
            }

            if unsafe { vz_is_directory_object_type(cur_type_id) == 0 } {
                let cur_tname = unsafe { c_ptr_to_string(vz_ot_name(cur_type_id)) };
                return Err(ZpoolError::NotFound {
                    target: posix_path.to_string(),
                    message: format!(
                        "cannot traverse '{comp}': object {cur_obj} is '{cur_tname}', not a directory"
                    ),
                });
            }

            let c_comp = to_cstring(comp)?;
            let mut dirent: u64 = 0;
            let lrc = unsafe { vz_zap_lookup_u64(os.ptr, cur_obj, c_comp.as_ptr(), &mut dirent) };
            if lrc != 0 {
                let msg = format!(
                    "path component '{comp}' not found in directory object {cur_obj} (errno {lrc})"
                );
                return Err(if lrc == libc_errno::ENOENT {
                    ZpoolError::NotFound {
                        target: posix_path.to_string(),
                        message: msg,
                    }
                } else {
                    ZpoolError::Zpool {
                        code: lrc,
                        message: msg,
                    }
                });
            }

            let child_obj = dirent & ((1u64 << 48) - 1);
            let dtype = ((dirent >> 60) & 0x0f) as u8;

            let mut child_type_id: u32 = 0;
            let src = unsafe { vz_objset_object_type(os.ptr, child_obj, &mut child_type_id) };
            if src != 0 {
                return Err(ZpoolError::NotFound {
                    target: posix_path.to_string(),
                    message: format!("failed to stat resolved object {child_obj} (errno {src})"),
                });
            }

            steps.push(PathStep {
                name: comp.to_string(),
                object_id: child_obj.to_string(),
                dirent_type: dirent_type_name(dtype).to_string(),
                type_name: unsafe { c_ptr_to_string(vz_ot_name(child_type_id)) },
            });

            norm_path.push('/');
            norm_path.push_str(comp);
            cur_obj = child_obj;
            cur_type_id = child_type_id;
        }

        if norm_path.is_empty() {
            norm_path.push('/');
        }

        let objset = unsafe { read_objset_summary(self.ptr, os.ptr, objset_id) };
        let object = unsafe { read_dnode_detail(os.ptr, cur_obj, posix_path)? };

        Ok(PathResolveResponse {
            objset,
            input_path: posix_path.to_string(),
            normalized_path: norm_path,
            object_id: cur_obj.to_string(),
            steps,
            object,
        })
    }
}

fn contains_ascii_ci(haystack: &str, needle: &str) -> bool {
    if needle.is_empty() {
        return true;
    }
    let hb = haystack.as_bytes();
    let nb = needle.as_bytes();
    if nb.len() > hb.len() {
        return false;
    }
    hb.windows(nb.len()).any(|w| w.eq_ignore_ascii_case(nb))
}

unsafe fn read_objset_summary(
    spa: *mut vz_spa_t,
    os: *const vz_objset_t,
    objset_id: u64,
) -> ObjsetSummary {
    let mut raw = vz_objset_summary_t::default();
    unsafe { vz_objset_get_summary(spa, os, objset_id, &mut raw) };
    let is_mos = raw.is_mos != 0;

    ObjsetSummary {
        id: raw.id.to_string(),
        name: c_buf_to_string(&raw.name),
        objset_type: c_buf_to_string(&raw.objset_type),
        is_mos,
        is_snapshot: raw.is_snapshot != 0,
        inconsistent: raw.inconsistent != 0,
        encrypted: raw.encrypted != 0,
        creation_txg: raw.creation_txg.to_string(),
        referenced_bytes: raw.referenced_bytes.to_string(),
        used_objects: raw.used_objects.to_string(),
        dir_obj: (raw.has_dir_obj != 0).then(|| raw.dir_obj.to_string()),
        root_znode_obj: (raw.has_root_znode != 0).then(|| raw.root_znode_obj.to_string()),
        mos_root_dir_obj: is_mos.then(|| raw.mos_root_dir_obj.to_string()),
        mos_dir_obj: is_mos.then(|| raw.mos_dir_obj.to_string()),
        free_dir_obj: is_mos.then(|| raw.free_dir_obj.to_string()),
        origin_snap_obj: is_mos.then(|| raw.origin_snap_obj.to_string()),
        rootbp: convert_blkptr(&raw.rootbp),
    }
}

fn convert_dnode_summary(raw: &vz_dnode_summary_t) -> DnodeSummary {
    let (display_id, is_special) = format_display_obj_id(raw.id);
    let type_name = unsafe { c_ptr_to_string(vz_ot_name(raw.type_id)) };
    let bonus_type_name = unsafe { c_ptr_to_string(vz_ot_name(raw.bonus_type_id)) };
    let checksum_name = unsafe { c_ptr_to_string(vz_checksum_name(raw.checksum_id)) };
    let effective_checksum_name =
        unsafe { c_ptr_to_string(vz_checksum_name(raw.effective_checksum_id)) };
    let compress_name = unsafe { c_ptr_to_string(vz_compress_name(raw.compress_id)) };
    let effective_compress_name =
        unsafe { c_ptr_to_string(vz_compress_name(raw.effective_compress_id)) };
    let percent_full = (raw.percent_full * 100.0).round() / 100.0;

    DnodeSummary {
        id: raw.id.to_string(),
        display_id,
        is_special,
        type_id: raw.type_id,
        type_name,
        is_metadata: raw.is_metadata != 0,
        is_encrypted: raw.is_encrypted != 0,
        bonus_type_id: raw.bonus_type_id,
        bonus_type_name,
        bonus_size: raw.bonus_size.to_string(),
        indirection: raw.indirection,
        indblkshift: raw.indblkshift,
        metadata_block_size: raw.metadata_block_size.to_string(),
        data_block_size: raw.data_block_size.to_string(),
        dnode_size: raw.dnode_size.to_string(),
        extra_slots: raw.extra_slots,
        dsize: raw.dsize.to_string(),
        used_bytes: raw.used_bytes.to_string(),
        lsize: raw.lsize.to_string(),
        fill_count: raw.fill_count.to_string(),
        percent_full,
        checksum_id: raw.checksum_id,
        checksum_name,
        effective_checksum_name,
        compress_id: raw.compress_id,
        compress_name,
        effective_compress_name,
        nblkptr: raw.nblkptr,
        max_blkid: raw.max_blkid.to_string(),
        flags: raw.flags,
        flag_names: dnode_flag_names(raw.flags),
        has_spill: raw.has_spill != 0,
        encrypted_bonus: raw.encrypted_bonus != 0,
        min_birth_txg: raw.min_birth_txg.to_string(),
        max_birth_txg: raw.max_birth_txg.to_string(),
    }
}

unsafe fn read_dnode_detail(
    os: *const vz_objset_t,
    obj_id: u64,
    target: &str,
) -> Result<DnodeDetail, ZpoolError> {
    let mut guard = DnodeDetailGuard(vz_dnode_detail_t::default());
    let mut err_buf = [0 as c_char; 512];

    let rc = unsafe {
        vz_dnode_get_detail(
            os,
            obj_id,
            &mut guard.0,
            err_buf.as_mut_ptr(),
            err_buf.len(),
        )
    };
    if rc != 0 {
        return Err(map_errno(rc, target, &err_buf, false));
    }

    let raw = &guard.0;
    let summary = convert_dnode_summary(&raw.summary);

    let bp_cnt = (raw.blkptr_count as usize).min(3);
    let blkptrs = raw.blkptrs[..bp_cnt].iter().map(convert_blkptr).collect();
    let spill_blkptr = (raw.has_spill_blkptr != 0).then(|| convert_blkptr(&raw.spill_blkptr));

    let dsl_dir_bonus = (raw.has_dsl_dir_bonus != 0).then(|| {
        let dd = &raw.dsl_dir_bonus;
        DslDirBonus {
            creation_time: dd.creation_time.to_string(),
            head_dataset_obj: dd.head_dataset_obj.to_string(),
            head_has_objset: dd.head_has_objset != 0,
            parent_dir_obj: dd.parent_dir_obj.to_string(),
            origin_obj: dd.origin_obj.to_string(),
            child_dir_zapobj: dd.child_dir_zapobj.to_string(),
            used_bytes: dd.used_bytes.to_string(),
            compressed_bytes: dd.compressed_bytes.to_string(),
            uncompressed_bytes: dd.uncompressed_bytes.to_string(),
            quota: dd.quota.to_string(),
            reserved: dd.reserved.to_string(),
            props_zapobj: dd.props_zapobj.to_string(),
            deleg_zapobj: dd.deleg_zapobj.to_string(),
            flags: dd.flags.to_string(),
            clones_obj: dd.clones_obj.to_string(),
            used_breakdown: UsedBreakdown {
                head: dd.used_head.to_string(),
                snap: dd.used_snap.to_string(),
                child: dd.used_child.to_string(),
                child_rsrv: dd.used_child_rsrv.to_string(),
                refrsrv: dd.used_refrsrv.to_string(),
            },
        }
    });

    let dsl_dataset_bonus = (raw.has_dsl_dataset_bonus != 0).then(|| {
        let ds = &raw.dsl_dataset_bonus;
        DslDatasetBonus {
            has_objset: ds.has_objset != 0,
            dir_obj: ds.dir_obj.to_string(),
            prev_snap_obj: ds.prev_snap_obj.to_string(),
            prev_snap_txg: ds.prev_snap_txg.to_string(),
            next_snap_obj: ds.next_snap_obj.to_string(),
            snapnames_zapobj: ds.snapnames_zapobj.to_string(),
            num_children: ds.num_children.to_string(),
            userrefs_obj: ds.userrefs_obj.to_string(),
            creation_time: ds.creation_time.to_string(),
            creation_txg: ds.creation_txg.to_string(),
            deadlist_obj: ds.deadlist_obj.to_string(),
            referenced_bytes: ds.referenced_bytes.to_string(),
            compressed_bytes: ds.compressed_bytes.to_string(),
            uncompressed_bytes: ds.uncompressed_bytes.to_string(),
            unique_bytes: ds.unique_bytes.to_string(),
            fsid_guid: ds.fsid_guid.to_string(),
            guid: ds.guid.to_string(),
            guid_hex: format!("0x{:016x}", ds.guid),
            flags: ds.flags.to_string(),
            next_clones_obj: ds.next_clones_obj.to_string(),
            props_obj: ds.props_obj.to_string(),
            bp: convert_blkptr(&ds.bp),
        }
    });

    let sa_bonus = (raw.has_sa_bonus != 0).then(|| unsafe { convert_sa_bonus(&raw.sa_bonus) });

    let bonus_bytes: &[u8] = if raw.bonus_raw.is_null() || raw.bonus_raw_len == 0 {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(raw.bonus_raw, raw.bonus_raw_len) }
    };
    let bonus_hex =
        (!bonus_bytes.is_empty()).then(|| hex_encode(&bonus_bytes[..bonus_bytes.len().min(512)]));

    let payload = unsafe { build_object_payload(os, obj_id, raw, bonus_bytes) };

    Ok(DnodeDetail {
        summary,
        blkptrs,
        spill_blkptr,
        dsl_dir_bonus,
        dsl_dataset_bonus,
        sa_bonus,
        bonus_hex,
        payload,
    })
}

unsafe fn convert_sa_bonus(sa: &vz_sa_bonus_t) -> SaBonus {
    let has_spill_sa = sa.has_spill_sa != 0;
    let has_mode = sa.has_mode != 0;
    let has_pflags = sa.has_pflags != 0;
    let has_rdev = sa.has_rdev != 0;

    let mut sa_xattrs = Vec::new();
    if !sa.dxattr_nvl.is_null() {
        let nvl = unsafe { NvList::from_raw_ptr(sa.dxattr_nvl) };
        for (name, val) in nvl.0 {
            let NvValue::ByteArray(bytes) = val else {
                continue;
            };
            let printable = is_printable_cstr(&bytes);
            let hex_len = bytes.len().min(256);
            let truncated = bytes.len() > hex_len;
            sa_xattrs.push(SaXattrEntry {
                name,
                size: bytes.len(),
                is_printable: printable,
                string_value: printable.then(|| trim_nul_cstr(&bytes)),
                hex_value: hex_encode(&bytes[..hex_len]),
                truncated,
            });
        }
    }

    let raw_attrs = if sa.attrs.is_null() || sa.attrs_len == 0 {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(sa.attrs, sa.attrs_len) }
    };
    let mut attributes = Vec::with_capacity(raw_attrs.len());
    for a in raw_attrs {
        let name = c_buf_to_string(&a.name);
        let summary = format_sa_attr_summary(a, &name);
        let raw_hex = hex_encode(&a.raw_bytes[..(a.raw_bytes_len as usize)]);
        attributes.push(SaAttrEntry {
            attr_num: a.attr_num,
            name,
            location: if a.is_spill != 0 {
                "spill".to_string()
            } else {
                "bonus".to_string()
            },
            offset: a.offset,
            length: a.length,
            is_variable: a.is_variable != 0,
            byteswap: sa_bswap_name(a.bswap_type).to_string(),
            value_summary: summary,
            raw_hex,
            raw_truncated: a.raw_truncated != 0,
        });
    }

    SaBonus {
        magic: format!("0x{:08x}", sa.magic),
        layout_num: sa.layout_num.to_string(),
        hdr_size: sa.hdr_size,
        sa_master_obj: sa.sa_master_obj.to_string(),
        sa_registry_obj: sa.sa_registry_obj.to_string(),
        sa_layouts_obj: sa.sa_layouts_obj.to_string(),
        has_spill_sa,
        spill_magic: has_spill_sa.then(|| format!("0x{:08x}", sa.spill_magic)),
        spill_layout_num: has_spill_sa.then(|| sa.spill_layout_num.to_string()),
        spill_hdr_size: has_spill_sa.then_some(sa.spill_hdr_size),
        spill_size: has_spill_sa.then(|| sa.spill_size.to_string()),
        path: unsafe { c_ptr_to_opt_string(sa.path) },
        on_delete_queue: sa.on_delete_queue != 0,
        mode: has_mode.then(|| sa.mode.to_string()),
        mode_octal: has_mode.then(|| format!("0{:o}", sa.mode)),
        mode_string: has_mode.then(|| format_posix_mode(sa.mode)),
        file_type: has_mode.then(|| mode_file_type(sa.mode).to_string()),
        size: (sa.has_size != 0).then(|| sa.size.to_string()),
        uid: (sa.has_uid != 0).then(|| sa.uid.to_string()),
        uid_fuid: (sa.has_uid_fuid != 0).then(|| c_buf_to_string(&sa.uid_fuid)),
        gid: (sa.has_gid != 0).then(|| sa.gid.to_string()),
        gid_fuid: (sa.has_gid_fuid != 0).then(|| c_buf_to_string(&sa.gid_fuid)),
        parent: (sa.has_parent != 0).then(|| sa.parent.to_string()),
        links: (sa.has_links != 0).then(|| sa.links.to_string()),
        r#gen: (sa.has_gen != 0).then(|| sa.gen_.to_string()),
        atime: (sa.has_atime != 0).then(|| SaTimestamp {
            sec: sa.atime[0].to_string(),
            nsec: sa.atime[1].to_string(),
        }),
        mtime: (sa.has_mtime != 0).then(|| SaTimestamp {
            sec: sa.mtime[0].to_string(),
            nsec: sa.mtime[1].to_string(),
        }),
        ctime: (sa.has_ctime != 0).then(|| SaTimestamp {
            sec: sa.ctime[0].to_string(),
            nsec: sa.ctime[1].to_string(),
        }),
        crtime: (sa.has_crtime != 0).then(|| SaTimestamp {
            sec: sa.crtime[0].to_string(),
            nsec: sa.crtime[1].to_string(),
        }),
        pflags: has_pflags.then(|| sa.pflags.to_string()),
        pflags_hex: has_pflags.then(|| format!("0x{:x}", sa.pflags)),
        pflag_names: if has_pflags {
            zpl_pflag_names(sa.pflags)
        } else {
            Vec::new()
        },
        projid: (sa.has_projid != 0).then(|| sa.projid.to_string()),
        xattr: (sa.has_xattr != 0).then(|| sa.xattr.to_string()),
        rdev: has_rdev.then(|| sa.rdev.to_string()),
        rdev_hex: has_rdev.then(|| format!("0x{:016x}", sa.rdev)),
        dacl_count: (sa.has_dacl_count != 0).then(|| sa.dacl_count.to_string()),
        symlink_target: unsafe { c_ptr_to_opt_string(sa.symlink_target) },
        scanstamp_hex: (sa.has_scanstamp != 0)
            .then(|| hex_encode(&sa.scanstamp[..(sa.scanstamp_len as usize)])),
        sa_xattr_bytes: sa.sa_xattr_bytes as usize,
        sa_xattrs,
        attributes,
    }
}

unsafe fn read_zap_stats(os: *const vz_objset_t, obj_id: u64) -> (Option<ZapStats>, u64) {
    let mut raw = vz_zap_stats_t::default();
    if unsafe { vz_zap_get_stats(os, obj_id, &mut raw) != 0 } {
        return (None, 0);
    }
    let num = raw.num_entries;
    (
        Some(ZapStats {
            is_microzap: raw.is_microzap != 0,
            block_size: raw.block_size.to_string(),
            num_entries: raw.num_entries.to_string(),
            num_leafs: raw.num_leafs.to_string(),
            num_blocks: raw.num_blocks.to_string(),
            ptrtbl_len: raw.ptrtbl_len.to_string(),
            ptrtbl_zt_blk: raw.ptrtbl_zt_blk.to_string(),
            ptrtbl_zt_numblks: raw.ptrtbl_zt_numblks.to_string(),
            ptrtbl_zt_shift: raw.ptrtbl_zt_shift.to_string(),
            block_type: format!("0x{:x}", raw.block_type),
            magic: format!("0x{:x}", raw.magic),
            salt: format!("0x{:x}", raw.salt),
        }),
        num,
    )
}

unsafe fn build_object_payload(
    os: *const vz_objset_t,
    obj_id: u64,
    detail: &vz_dnode_detail_t,
    bonus_bytes: &[u8],
) -> ObjectPayload {
    match u32::from(detail.payload_kind) {
        VZ_PAYLOAD_ENCRYPTED => ObjectPayload::Encrypted,
        VZ_PAYLOAD_ZPL_DIR => unsafe { read_zpl_dir_payload(os, obj_id) },
        VZ_PAYLOAD_SA_ATTR_REG => unsafe { read_sa_attr_reg_payload(os, obj_id) },
        VZ_PAYLOAD_SA_ATTR_LAYOUTS => unsafe { read_sa_attr_layouts_payload(os, obj_id) },
        VZ_PAYLOAD_ZAP => unsafe { read_zap_payload(os, obj_id, detail.summary.type_id) },
        VZ_PAYLOAD_PACKED_NVLIST => unsafe {
            read_packed_nvlist_payload(os, obj_id, detail.packed_nvlist_size)
        },
        VZ_PAYLOAD_BPOBJ => unsafe { read_bpobj_payload(os, obj_id, &detail.summary, bonus_bytes) },
        VZ_PAYLOAD_BPOBJ_SUBOBJS => {
            let (total_count, truncated, values, values_hex) =
                unsafe { read_u64_array(os, obj_id, detail.summary.lsize, true) };
            ObjectPayload::BpobjSubobjs {
                total_count,
                truncated,
                values,
                values_hex,
            }
        }
        VZ_PAYLOAD_OBJECT_ARRAY => {
            let (total_count, truncated, values, values_hex) =
                unsafe { read_u64_array(os, obj_id, detail.summary.lsize, true) };
            ObjectPayload::ObjectArray {
                total_count,
                truncated,
                values,
                values_hex,
            }
        }
        VZ_PAYLOAD_UINT64_ARRAY => {
            let (total_count, truncated, values, values_hex) =
                unsafe { read_u64_array(os, obj_id, detail.summary.lsize, false) };
            ObjectPayload::Uint64Array {
                total_count,
                truncated,
                values,
                values_hex,
            }
        }
        VZ_PAYLOAD_RAW_PREVIEW => unsafe {
            read_raw_preview_payload(os, obj_id, detail.summary.lsize, detail.summary.fill_count)
        },
        _ => ObjectPayload::None,
    }
}

unsafe fn read_zpl_dir_payload(os: *const vz_objset_t, obj_id: u64) -> ObjectPayload {
    const MAX_ENTRIES: usize = 2000;
    let (stats, mut total_entries) = unsafe { read_zap_stats(os, obj_id) };
    let mut entries = Vec::new();
    let mut truncated = false;

    if let Some(mut cur) = unsafe { ZapCursor::open(os, obj_id) } {
        while let Some(attr) = cur.next_item() {
            if entries.len() >= MAX_ENTRIES {
                truncated = true;
                break;
            }
            let raw = attr.first_integer;
            let child_obj = raw & ((1u64 << 48) - 1);
            let dtype = ((raw >> 60) & 0x0f) as u8;
            entries.push(ZplDirEntry {
                name: attr.name.unwrap_or_default(),
                object_id: child_obj.to_string(),
                dirent_type_id: dtype,
                dirent_type: dirent_type_name(dtype).to_string(),
                raw_hex: format!("0x{raw:016x}"),
            });
        }
    }

    if total_entries < entries.len() as u64 {
        total_entries = entries.len() as u64;
    }

    ObjectPayload::ZplDir {
        stats,
        entries,
        total_entries: total_entries.to_string(),
        truncated,
    }
}

unsafe fn read_sa_attr_reg_payload(os: *const vz_objset_t, obj_id: u64) -> ObjectPayload {
    const MAX_ENTRIES: usize = 1000;
    let (stats, mut total_entries) = unsafe { read_zap_stats(os, obj_id) };
    let mut entries = Vec::new();
    let mut truncated = false;

    if let Some(mut cur) = unsafe { ZapCursor::open(os, obj_id) } {
        while let Some(attr) = cur.next_item() {
            if entries.len() >= MAX_ENTRIES {
                truncated = true;
                break;
            }
            let val = if attr.num_integers > 0 {
                attr.first_integer
            } else {
                0
            };
            entries.push(SaAttrRegEntry {
                name: attr.name.unwrap_or_default(),
                raw_hex: format!("0x{val:x}"),
                attr_num: (val & 0xffff) as u32,
                length: ((val >> 24) & 0xffff) as u32,
                byteswap: ((val >> 16) & 0xff) as u32,
            });
        }
    }

    if total_entries < entries.len() as u64 {
        total_entries = entries.len() as u64;
    }

    ObjectPayload::SaAttrReg {
        stats,
        entries,
        total_entries: total_entries.to_string(),
        truncated,
    }
}

unsafe fn read_sa_attr_layouts_payload(os: *const vz_objset_t, obj_id: u64) -> ObjectPayload {
    const MAX_ENTRIES: usize = 1000;
    let (stats, mut total_entries) = unsafe { read_zap_stats(os, obj_id) };
    let mut entries = Vec::new();
    let mut truncated = false;

    if let Some(mut cur) = unsafe { ZapCursor::open(os, obj_id) } {
        while let Some(attr) = cur.next_item() {
            if entries.len() >= MAX_ENTRIES {
                truncated = true;
                break;
            }
            let layout_id = attr.name.unwrap_or_default();
            let mut attrs = Vec::new();
            if attr.num_integers > 0
                && attr.integer_length == 2
                && attr.num_integers <= 65_536
                && let Ok(c_key) = CString::new(layout_id.as_str())
            {
                let mut buf = vec![0u16; attr.num_integers as usize];
                let rc = unsafe {
                    vz_zap_lookup_bytes(
                        os,
                        obj_id,
                        0,
                        0,
                        c_key.as_ptr(),
                        2,
                        attr.num_integers,
                        buf.as_mut_ptr().cast(),
                    )
                };
                if rc == 0 {
                    attrs = buf;
                }
            }
            entries.push(SaAttrLayoutEntry { layout_id, attrs });
        }
    }

    if total_entries < entries.len() as u64 {
        total_entries = entries.len() as u64;
    }

    ObjectPayload::SaAttrLayouts {
        stats,
        entries,
        total_entries: total_entries.to_string(),
        truncated,
    }
}

unsafe fn read_zap_payload(
    os: *const vz_objset_t,
    obj_id: u64,
    dnode_type_id: u32,
) -> ObjectPayload {
    const MAX_ENTRIES: usize = 2000;
    const MAX_ARRAY_ELEMS: usize = 64;
    const MAX_ZAP_VAL_BYTES: u64 = 4 * 1024 * 1024;

    let objset_id = unsafe { vz_objset_id_val(os) };
    let (stats, mut total_entries) = unsafe { read_zap_stats(os, obj_id) };
    let mut entries = Vec::new();
    let mut truncated = false;

    if let Some(mut cur) = unsafe { ZapCursor::open(os, obj_id) } {
        while let Some(attr) = cur.next_item() {
            if entries.len() >= MAX_ENTRIES {
                truncated = true;
                break;
            }

            let key = if attr.is_uint64_key {
                format!("0x{:016x}", attr.uint64_key)
            } else {
                attr.name.clone().unwrap_or_default()
            };
            let c_name = attr.name.as_deref().and_then(|s| CString::new(s).ok());
            let c_key = CString::new(key.as_str()).ok();

            let n = attr.num_integers;
            let ilen = attr.integer_length;
            let mut link: Option<(u64, u64)> = None;

            let (display_kind, string_value, hex_value, values, values_truncated) =
                if n == 0 || ilen == 0 {
                    ("empty".to_string(), None, None, Vec::new(), false)
                } else {
                    let total_bytes = n.saturating_mul(u64::from(ilen));
                    let mut raw_buf: Option<Vec<u8>> = None;
                    if total_bytes <= MAX_ZAP_VAL_BYTES {
                        let mut buf = vec![0u8; total_bytes as usize];
                        let rc = unsafe {
                            vz_zap_lookup_bytes(
                                os,
                                obj_id,
                                u8::from(attr.is_uint64_key),
                                attr.uint64_key,
                                c_name.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
                                ilen,
                                n,
                                buf.as_mut_ptr().cast(),
                            )
                        };
                        if rc == 0 {
                            raw_buf = Some(buf);
                        }
                    }

                    match raw_buf {
                        None => (
                            "integers".to_string(),
                            None,
                            None,
                            vec![attr.first_integer.to_string()],
                            n > 1,
                        ),
                        Some(bytes) if ilen == 1 && !attr.is_uint64_key => {
                            let is_bin_key = c_name.as_ref().is_some_and(|cs| unsafe {
                                vz_zap_is_binary_key(cs.as_ptr()) != 0
                            });
                            if is_bin_key || !is_printable_cstr(&bytes) {
                                let dump_len = bytes.len().min(256);
                                (
                                    "hex".to_string(),
                                    None,
                                    Some(hex_encode(&bytes[..dump_len])),
                                    Vec::new(),
                                    bytes.len() > dump_len,
                                )
                            } else {
                                (
                                    "string".to_string(),
                                    Some(trim_nul_cstr(&bytes)),
                                    None,
                                    Vec::new(),
                                    false,
                                )
                            }
                        }
                        Some(bytes) => {
                            let count = n as usize;
                            let emit_n = count.min(MAX_ARRAY_ELEMS);
                            let mut vals = Vec::with_capacity(emit_n);
                            for i in 0..emit_n {
                                let v_str = match ilen {
                                    1 => bytes[i].to_string(),
                                    2 => u16::from_ne_bytes(
                                        bytes[i * 2..(i + 1) * 2].try_into().unwrap(),
                                    )
                                    .to_string(),
                                    4 => u32::from_ne_bytes(
                                        bytes[i * 4..(i + 1) * 4].try_into().unwrap(),
                                    )
                                    .to_string(),
                                    8 => u64::from_ne_bytes(
                                        bytes[i * 8..(i + 1) * 8].try_into().unwrap(),
                                    )
                                    .to_string(),
                                    _ => "0".to_string(),
                                };
                                vals.push(v_str);
                            }

                            if ilen == 8 && n == 1 && bytes.len() >= 8 {
                                let first_val = u64::from_ne_bytes(bytes[..8].try_into().unwrap());
                                let mut link_os: u64 = 0;
                                let mut link_obj: u64 = 0;
                                let has_link = unsafe {
                                    vz_zap_resolve_link(
                                        dnode_type_id,
                                        objset_id,
                                        c_key.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
                                        u8::from(attr.is_uint64_key),
                                        ilen,
                                        n,
                                        first_val,
                                        &mut link_os,
                                        &mut link_obj,
                                    )
                                };
                                if has_link != 0 {
                                    link = Some((link_os, link_obj));
                                }
                            }

                            ("integers".to_string(), None, None, vals, count > emit_n)
                        }
                    }
                };

            entries.push(ZapEntry {
                key,
                is_uint64_key: attr.is_uint64_key,
                integer_length: ilen,
                num_integers: n.to_string(),
                display_kind,
                string_value,
                hex_value,
                values,
                values_truncated,
                link_objset_id: link.map(|(os_id, _)| os_id.to_string()),
                link_obj_id: link.map(|(_, oid)| oid.to_string()),
            });
        }
    }

    if total_entries < entries.len() as u64 {
        total_entries = entries.len() as u64;
    }

    ObjectPayload::Zap {
        stats,
        entries,
        total_entries: total_entries.to_string(),
        truncated,
    }
}

unsafe fn read_packed_nvlist_payload(
    os: *const vz_objset_t,
    obj_id: u64,
    nvsize: u64,
) -> ObjectPayload {
    const MAX_NVSIZE: u64 = 4 * 1024 * 1024;
    if nvsize == 0 || nvsize > MAX_NVSIZE {
        return ObjectPayload::PackedNvlist {
            packed_size: nvsize.to_string(),
            error: Some(format!(
                "packed nvlist size {nvsize} is empty or exceeds limit"
            )),
            value: None,
        };
    }

    let mut packed = vec![0u8; nvsize as usize];
    let rc = unsafe { vz_dmu_read_bytes(os, obj_id, 0, nvsize, packed.as_mut_ptr().cast()) };
    if rc != 0 {
        return ObjectPayload::PackedNvlist {
            packed_size: nvsize.to_string(),
            error: Some(format!("dmu_read failed ({rc})")),
            value: None,
        };
    }

    match OwnedNvList::unpack(&packed) {
        Ok(owned) => ObjectPayload::PackedNvlist {
            packed_size: nvsize.to_string(),
            error: None,
            value: Some(owned.to_nvlist()),
        },
        Err(err) => ObjectPayload::PackedNvlist {
            packed_size: nvsize.to_string(),
            error: Some(format!("nvlist_unpack failed ({err})")),
            value: None,
        },
    }
}

unsafe fn read_bpobj_payload(
    os: *const vz_objset_t,
    obj_id: u64,
    sum: &vz_dnode_summary_t,
    bonus_bytes: &[u8],
) -> ObjectPayload {
    const MAX_BPS: usize = 256;
    let mut hdr = vz_bpobj_header_t::default();
    let mut raw_bps = vec![vz_blkptr_t::default(); MAX_BPS];
    let mut bps_len: usize = 0;

    let _ = unsafe {
        vz_read_bpobj(
            os,
            obj_id,
            sum.bonus_type_id,
            sum.fill_count,
            sum.lsize,
            if bonus_bytes.is_empty() {
                ptr::null()
            } else {
                bonus_bytes.as_ptr().cast()
            },
            bonus_bytes.len(),
            &mut hdr,
            raw_bps.as_mut_ptr(),
            raw_bps.len(),
            &mut bps_len,
        )
    };

    let blkptrs = raw_bps[..bps_len].iter().map(convert_blkptr).collect();
    ObjectPayload::Bpobj {
        has_header: hdr.has_header != 0,
        total_blkptrs: hdr.total_blkptrs.to_string(),
        bytes: hdr.bytes.to_string(),
        comp: hdr.comp.to_string(),
        uncomp: hdr.uncomp.to_string(),
        subobjs_obj: hdr.subobjs_obj.to_string(),
        num_subobjs: hdr.num_subobjs.to_string(),
        num_freed: hdr.num_freed.to_string(),
        truncated: hdr.truncated != 0,
        blkptrs,
    }
}

unsafe fn read_u64_array(
    os: *const vz_objset_t,
    obj_id: u64,
    max_offset: u64,
    trim_trailing_zeros: bool,
) -> (String, bool, Vec<String>, Vec<String>) {
    const MAX_ELEMS: u64 = 512;
    let total_count = max_offset / 8;
    let read_count = total_count.min(MAX_ELEMS) as usize;
    let truncated = total_count > MAX_ELEMS;

    let mut arr = vec![0u64; read_count];
    let mut valid_count = 0usize;
    if read_count > 0 {
        let rc = unsafe {
            vz_dmu_read_bytes(
                os,
                obj_id,
                0,
                (read_count * 8) as u64,
                arr.as_mut_ptr().cast(),
            )
        };
        if rc == 0 {
            valid_count = read_count;
            if trim_trailing_zeros {
                while valid_count > 0 && arr[valid_count - 1] == 0 {
                    valid_count -= 1;
                }
            }
        }
    }

    let reported_total = if trim_trailing_zeros && !truncated {
        valid_count as u64
    } else {
        total_count
    };

    let values = arr[..valid_count].iter().map(u64::to_string).collect();
    let values_hex = arr[..valid_count]
        .iter()
        .map(|v| format!("0x{v:016x}"))
        .collect();
    (reported_total.to_string(), truncated, values, values_hex)
}

unsafe fn read_raw_preview_payload(
    os: *const vz_objset_t,
    obj_id: u64,
    total_size: u64,
    fill_count: u64,
) -> ObjectPayload {
    const MAX_PREVIEW: u64 = 4096;
    let read_len = total_size.min(MAX_PREVIEW) as usize;

    let mut actual_bytes = Vec::new();
    if read_len > 0 && fill_count > 0 {
        let mut buf = vec![0u8; read_len];
        let rc =
            unsafe { vz_dmu_read_bytes(os, obj_id, 0, read_len as u64, buf.as_mut_ptr().cast()) };
        if rc == 0 {
            actual_bytes = buf;
        }
    }

    ObjectPayload::RawPreview {
        total_size: total_size.to_string(),
        preview_len: actual_bytes.len(),
        hex: hex_encode(&actual_bytes),
    }
}
