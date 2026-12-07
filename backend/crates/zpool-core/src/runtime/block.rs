use std::ffi::c_char;
use std::ptr;

use zpool_sys::{
    vz_block_read_dva, vz_block_read_dva_opts_t, vz_block_read_object, vz_block_read_result_free,
    vz_block_read_result_t, vz_block_tree_entry_t, vz_block_tree_header_t, vz_objset_get_blocks,
};

use crate::error::ZpoolError;
use crate::format::{
    c_buf_to_string, c_ptr_to_opt_string, convert_blkptr, format_cksum, hex_encode,
};
use crate::models::{
    BlockChecksumStatus, BlockReadResponse, BlockTreeEntry, BlockTreeParent, BlockVdevRef,
    ComputedChecksum, IndirectBlkptrEntry, ObjectBlocksResponse, ReadDvaBlockParams,
    ReadObjectBlockParams,
};

use super::{SpaHandle, map_errno, opt_cstring};

struct BlockReadResultGuard(vz_block_read_result_t);

impl Drop for BlockReadResultGuard {
    fn drop(&mut self) {
        unsafe { vz_block_read_result_free(&mut self.0) };
    }
}

impl SpaHandle {
    #[allow(clippy::too_many_arguments)]
    pub fn get_object_blocks(
        &self,
        objset_id: u64,
        obj_id: u64,
        parent: Option<(u8, u64)>,
        offset: u32,
        limit: u32,
        include_holes: bool,
    ) -> Result<ObjectBlocksResponse, ZpoolError> {
        let effective_limit = match limit {
            0 => 256,
            n if n > 1024 => 1024,
            n => n,
        };
        let cap = if parent.is_some() {
            effective_limit as usize
        } else {
            3
        };

        let (has_parent, parent_level, parent_blkid) = match parent {
            Some((lvl, bid)) => (1u8, lvl, bid),
            None => (0u8, 0u8, 0u64),
        };

        let mut hdr = vz_block_tree_header_t::default();
        let mut raw_entries = vec![vz_block_tree_entry_t::default(); cap];
        let mut entries_len: usize = 0;
        let mut err_buf = [0 as c_char; 512];

        let rc = unsafe {
            vz_objset_get_blocks(
                self.ptr,
                objset_id,
                obj_id,
                has_parent,
                parent_level,
                parent_blkid,
                offset,
                effective_limit,
                u8::from(include_holes),
                &mut hdr,
                raw_entries.as_mut_ptr(),
                raw_entries.len(),
                &mut entries_len,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            return Err(map_errno(
                rc,
                &format!("objset {objset_id} object {obj_id} blocks"),
                &err_buf,
                false,
            ));
        }

        let entries = raw_entries[..entries_len]
            .iter()
            .map(|e| BlockTreeEntry {
                index: e.index,
                level: e.level,
                blkid: e.blkid.to_string(),
                logical_offset: e.logical_offset.to_string(),
                logical_offset_hex: format!("0x{:x}", e.logical_offset),
                has_children: e.has_children != 0,
                bp: convert_blkptr(&e.bp),
            })
            .collect();

        let parent_info = (hdr.has_parent != 0).then(|| BlockTreeParent {
            level: hdr.parent_level,
            blkid: hdr.parent_blkid.to_string(),
            logical_offset: hdr.parent_logical_offset.to_string(),
            logical_offset_hex: format!("0x{:x}", hdr.parent_logical_offset),
            bp: convert_blkptr(&hdr.parent_bp),
        });

        let spill_blkptr = (hdr.has_spill != 0).then(|| convert_blkptr(&hdr.spill_blkptr));
        let has_more = hdr.has_more != 0;

        Ok(ObjectBlocksResponse {
            objset_id: hdr.objset_id.to_string(),
            object_id: hdr.object_id.to_string(),
            nlevels: hdr.nlevels,
            indblkshift: hdr.indblkshift,
            data_block_size: hdr.data_block_size.to_string(),
            metadata_block_size: hdr.metadata_block_size.to_string(),
            nblkptr: hdr.nblkptr,
            max_blkid: hdr.max_blkid.to_string(),
            epb: hdr.epb.to_string(),
            parent: parent_info,
            level: hdr.level,
            total_slots: hdr.total_slots,
            non_empty_slots: hdr.non_empty_slots,
            fill_sum: hdr.fill_sum.to_string(),
            fill_mismatch: hdr.fill_mismatch != 0,
            entries,
            spill_blkptr,
            has_more,
            next_offset: has_more.then_some(hdr.next_offset),
        })
    }

    pub fn read_object_block(
        &self,
        params: &ReadObjectBlockParams,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let mut guard = BlockReadResultGuard(vz_block_read_result_t::default());
        let mut err_buf = [0 as c_char; 512];

        let rc = unsafe {
            vz_block_read_object(
                self.ptr,
                params.objset_id,
                params.obj_id,
                u8::from(params.is_spill),
                params.level,
                params.blkid,
                u8::from(params.parse_indirect),
                params.view_offset,
                params.view_len,
                &mut guard.0,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            return Err(map_errno(
                rc,
                &format!(
                    "objset {} object {} L{} blkid {}",
                    params.objset_id, params.obj_id, params.level, params.blkid
                ),
                &err_buf,
                false,
            ));
        }

        Ok(unsafe { convert_block_read_result(&guard.0) })
    }

    pub fn read_dva_block(
        &self,
        params: &ReadDvaBlockParams,
    ) -> Result<BlockReadResponse, ZpoolError> {
        let c_vdev = opt_cstring(params.vdev_spec.as_deref())?;
        let raw_opts = vz_block_read_dva_opts_t {
            vdev_id: params.vdev_id,
            offset: params.offset,
            psize: params.psize,
            lsize: params.lsize,
            decompress: u8::from(params.decompress),
            verify_checksum: u8::from(params.verify_checksum),
            parse_indirect: u8::from(params.parse_indirect),
            has_compress_id: u8::from(params.compress_id.is_some()),
            compress_id: params.compress_id.unwrap_or(0),
            has_checksum_id: u8::from(params.checksum_id.is_some()),
            checksum_id: params.checksum_id.unwrap_or(0),
            has_expected_cksum: u8::from(params.expected_cksum.is_some()),
            byteorder: u8::from(params.byteorder_le),
            is_gang: u8::from(params.is_gang),
            expected_cksum: params.expected_cksum.unwrap_or([0; 4]),
            view_offset: params.view_offset,
            view_len: params.view_len,
            ..Default::default()
        };

        let mut guard = BlockReadResultGuard(vz_block_read_result_t::default());
        let mut err_buf = [0 as c_char; 512];

        let rc = unsafe {
            vz_block_read_dva(
                self.ptr,
                c_vdev.as_ref().map_or(ptr::null(), |s| s.as_ptr()),
                &raw_opts,
                &mut guard.0,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };

        if rc != 0 {
            return Err(map_errno(
                rc,
                &format!(
                    "dva {}:0x{:x}:0x{:x}",
                    params.vdev_id, params.offset, params.psize
                ),
                &err_buf,
                false,
            ));
        }

        Ok(unsafe { convert_block_read_result(&guard.0) })
    }
}

unsafe fn convert_block_read_result(res: &vz_block_read_result_t) -> BlockReadResponse {
    let source = if res.is_dva_source != 0 {
        "dva"
    } else {
        "object_block"
    };

    let vdev_info = (res.has_vdev != 0).then(|| BlockVdevRef {
        id: res.vdev_id.to_string(),
        vdev_type: c_buf_to_string(&res.vdev_type),
        path: unsafe { c_ptr_to_opt_string(res.vdev_path) },
    });

    let decompressed = res.decompressed != 0;
    let decompress_err_str = c_buf_to_string(&res.decompress_error);
    let decompress_error = (!decompress_err_str.is_empty()).then_some(decompress_err_str);

    let ck_err_str = c_buf_to_string(&res.ck_error);
    let ck_error = (!ck_err_str.is_empty()).then_some(ck_err_str);

    let verified = match res.ck_verified {
        1 => Some(true),
        0 => Some(false),
        _ => None,
    };

    let comp_all_cnt = (res.computed_all_count as usize).min(res.computed_all.len());
    let computed_all = res.computed_all[..comp_all_cnt]
        .iter()
        .map(|c| ComputedChecksum {
            algorithm: c_buf_to_string(&c.algorithm),
            value: format_cksum(&c.words),
        })
        .collect();

    let checksum = BlockChecksumStatus {
        algorithm: c_buf_to_string(&res.ck_algo),
        expected: (res.has_expected_cksum != 0).then(|| format_cksum(&res.expected_cksum)),
        computed: (res.has_computed_cksum != 0).then(|| format_cksum(&res.computed_cksum)),
        verified,
        error: ck_error,
        computed_all,
    };

    let raw_bytes: &[u8] = if res.raw_slice.is_null() || res.raw_slice_len == 0 {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(res.raw_slice, res.raw_slice_len) }
    };

    let (decompressed_hex, decompressed_hex_len) = if decompressed {
        let dec_bytes: &[u8] = if res.dec_slice.is_null() || res.dec_slice_len == 0 {
            &[]
        } else {
            unsafe { std::slice::from_raw_parts(res.dec_slice, res.dec_slice_len) }
        };
        (Some(hex_encode(dec_bytes)), dec_bytes.len())
    } else {
        (None, 0)
    };

    let ind_slice = if res.indirect_bps.is_null() || res.indirect_len == 0 {
        &[]
    } else {
        unsafe { std::slice::from_raw_parts(res.indirect_bps, res.indirect_len) }
    };
    let indirect_blkptrs = ind_slice
        .iter()
        .map(|entry| IndirectBlkptrEntry {
            index: entry.index,
            bp: convert_blkptr(&entry.bp),
        })
        .collect();

    BlockReadResponse {
        source: source.to_string(),
        spec: c_buf_to_string(&res.spec),
        vdev_info,
        blkptr: Some(convert_blkptr(&res.blkptr)),
        is_hole: res.is_hole != 0,
        is_embedded: res.is_embedded != 0,
        is_encrypted: res.is_encrypted != 0,
        raw_size: res.raw_size.to_string(),
        decompressed_size: res.decompressed_size.to_string(),
        decompressed,
        compress_used: c_buf_to_string(&res.compress_used),
        decompress_error,
        checksum,
        view_offset: res.view_offset.to_string(),
        view_len: res.view_len,
        raw_hex: hex_encode(raw_bytes),
        raw_hex_len: raw_bytes.len(),
        decompressed_hex,
        decompressed_hex_len,
        indirect_blkptrs,
    }
}
