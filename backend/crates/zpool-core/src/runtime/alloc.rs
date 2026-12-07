use std::ffi::{c_char, c_int, c_void};
use std::panic::{AssertUnwindSafe, catch_unwind};

use zpool_sys::{
    vz_log_sm_header_t, vz_log_sm_summary_t, vz_log_spacemap_iterate, vz_metaslab_load_range_tree,
    vz_metaslab_spacemap_iterate, vz_metaslab_summary_t, vz_range_tree_stats_t, vz_raw_sm_entry_t,
    vz_spa_get_metaslab_summary, vz_spa_get_vdev_metaslabs_header, vz_spa_iter_log_spacemaps,
    vz_spa_t, vz_vdev_metaslabs_header_t,
};

use crate::error::ZpoolError;
use crate::format::{build_histogram, c_buf_to_string};
use crate::models::{
    LogSpacemapEntriesResponse, LogSpacemapSummary, MetaslabGroupInfo, MetaslabRangeTreeStats,
    MetaslabSpacemapResponse, MetaslabSummary, PoolLogSpacemapsResponse, SpaceMapEntry,
    SpacemapQueryParams, VdevMetaslabsResponse,
};

use super::{SpaHandle, map_errno};

const DEFAULT_SM_LIMIT: u32 = 200;
const MAX_SM_LIMIT: u32 = 2000;
const MAX_TXG_LIST: usize = 512;

#[derive(Clone, Copy, PartialEq, Eq)]
enum OpFilter {
    All,
    Alloc,
    Free,
}

fn parse_op_filter(op: Option<&str>) -> Result<OpFilter, ZpoolError> {
    match op.map(str::trim).filter(|s| !s.is_empty()) {
        None => Ok(OpFilter::All),
        Some(s) if s.eq_ignore_ascii_case("all") => Ok(OpFilter::All),
        Some(s) if s.eq_ignore_ascii_case("alloc") || s.eq_ignore_ascii_case("a") => {
            Ok(OpFilter::Alloc)
        }
        Some(s) if s.eq_ignore_ascii_case("free") || s.eq_ignore_ascii_case("f") => {
            Ok(OpFilter::Free)
        }
        Some(other) => Err(ZpoolError::InvalidInput(format!(
            "invalid space map op filter '{other}' (expected 'alloc', 'free', or 'all')"
        ))),
    }
}

struct SpacemapCollector<'a> {
    params: &'a SpacemapQueryParams,
    op_filter: OpFilter,
    effective_limit: u32,
    is_log_sm: bool,

    total_entries: u64,
    alloc_entries: u64,
    free_entries: u64,
    total_alloc_bytes: u64,
    total_free_bytes: u64,
    net_alloc_bytes: i64,
    valid_entries: u64,
    obsolete_entries: u64,
    min_txg: Option<u64>,
    max_txg: Option<u64>,

    txgs: Vec<u64>,
    txgs_truncated: bool,

    filtered_total: u64,
    filtered_alloc_entries: u64,
    filtered_free_entries: u64,
    filtered_alloc_bytes: u64,
    filtered_free_bytes: u64,

    entries: Vec<SpaceMapEntry>,
}

impl<'a> SpacemapCollector<'a> {
    fn new(params: &'a SpacemapQueryParams, op_filter: OpFilter, is_log_sm: bool) -> Self {
        let effective_limit = match params.limit {
            0 => DEFAULT_SM_LIMIT,
            n if n > MAX_SM_LIMIT => MAX_SM_LIMIT,
            n => n,
        };
        Self {
            params,
            op_filter,
            effective_limit,
            is_log_sm,
            total_entries: 0,
            alloc_entries: 0,
            free_entries: 0,
            total_alloc_bytes: 0,
            total_free_bytes: 0,
            net_alloc_bytes: 0,
            valid_entries: 0,
            obsolete_entries: 0,
            min_txg: None,
            max_txg: None,
            txgs: Vec::new(),
            txgs_truncated: false,
            filtered_total: 0,
            filtered_alloc_entries: 0,
            filtered_free_entries: 0,
            filtered_alloc_bytes: 0,
            filtered_free_bytes: 0,
            entries: Vec::new(),
        }
    }

    fn track_txg(&mut self, txg: u64) {
        if txg == 0 {
            return;
        }
        self.min_txg = Some(self.min_txg.map_or(txg, |cur| cur.min(txg)));
        self.max_txg = Some(self.max_txg.map_or(txg, |cur| cur.max(txg)));

        if self.txgs.last() == Some(&txg) || self.txgs.contains(&txg) {
            return;
        }
        if self.txgs.len() < MAX_TXG_LIST {
            self.txgs.push(txg);
        } else {
            self.txgs_truncated = true;
        }
    }

    fn on_entry(&mut self, e: &vz_raw_sm_entry_t) {
        let idx = self.total_entries;
        self.total_entries += 1;

        let is_alloc = e.is_alloc != 0;
        if is_alloc {
            self.alloc_entries += 1;
            self.total_alloc_bytes += e.run;
            self.net_alloc_bytes += e.run as i64;
        } else {
            self.free_entries += 1;
            self.total_free_bytes += e.run;
            self.net_alloc_bytes -= e.run as i64;
        }

        self.track_txg(e.txg);

        let has_vdev = e.has_vdev != 0;
        let has_ms = e.has_ms != 0;
        let has_obsolete = e.has_obsolete != 0;
        let is_obsolete = e.is_obsolete != 0;

        if self.is_log_sm && has_obsolete {
            if is_obsolete {
                self.obsolete_entries += 1;
            } else {
                self.valid_entries += 1;
            }
        }

        if self.op_filter == OpFilter::Alloc && !is_alloc {
            return;
        }
        if self.op_filter == OpFilter::Free && is_alloc {
            return;
        }
        if let Some(target_txg) = self.params.txg
            && e.txg != target_txg
        {
            return;
        }
        if let Some(min_txg) = self.params.min_txg
            && e.txg < min_txg
        {
            return;
        }
        if let Some(max_txg) = self.params.max_txg
            && e.txg > max_txg
        {
            return;
        }
        if let Some(vf) = self.params.vdev_filter
            && (!has_vdev || u64::from(e.vdev_id) != vf)
        {
            return;
        }
        if let Some(mf) = self.params.ms_filter
            && (!has_ms || e.ms_id != mf)
        {
            return;
        }
        if self.params.only_valid && has_obsolete && is_obsolete {
            return;
        }

        let matched_idx = self.filtered_total;
        self.filtered_total += 1;
        if is_alloc {
            self.filtered_alloc_entries += 1;
            self.filtered_alloc_bytes += e.run;
        } else {
            self.filtered_free_entries += 1;
            self.filtered_free_bytes += e.run;
        }

        if matched_idx < u64::from(self.params.offset) {
            return;
        }
        if self.entries.len() >= self.effective_limit as usize {
            return;
        }

        let end_inc = if e.run > 0 {
            e.offset + e.run - 1
        } else {
            e.offset
        };

        self.entries.push(SpaceMapEntry {
            index: idx.to_string(),
            op: if is_alloc {
                "alloc".to_string()
            } else {
                "free".to_string()
            },
            offset: e.offset.to_string(),
            offset_hex: format!("0x{:x}", e.offset),
            end_offset: end_inc.to_string(),
            end_offset_hex: format!("0x{:x}", end_inc),
            length: e.run.to_string(),
            length_hex: format!("0x{:x}", e.run),
            txg: e.txg.to_string(),
            sync_pass: e.sync_pass.to_string(),
            vdev_id: has_vdev.then(|| e.vdev_id.to_string()),
            metaslab_id: has_ms.then(|| e.ms_id.to_string()),
            is_obsolete: has_obsolete.then_some(is_obsolete),
        });
    }

    fn sorted_txg_strings(&self) -> Vec<String> {
        let mut sorted = self.txgs.clone();
        sorted.sort_unstable();
        sorted.into_iter().map(|t| t.to_string()).collect()
    }

    fn pagination_more(&self) -> (bool, Option<u64>) {
        let next = u64::from(self.params.offset) + (self.entries.len() as u64);
        if next < self.filtered_total {
            (true, Some(next))
        } else {
            (false, None)
        }
    }
}

unsafe extern "C" fn spacemap_entry_trampoline(
    entry: *const vz_raw_sm_entry_t,
    ctx: *mut c_void,
) -> c_int {
    if entry.is_null() || ctx.is_null() {
        return 0;
    }
    let res = catch_unwind(AssertUnwindSafe(|| {
        let collector = unsafe { &mut *ctx.cast::<SpacemapCollector<'_>>() };
        let raw = unsafe { &*entry };
        collector.on_entry(raw);
    }));
    if res.is_ok() { 0 } else { 5 }
}

unsafe extern "C" fn log_sm_summary_trampoline(
    summary: *const vz_log_sm_summary_t,
    ctx: *mut c_void,
) -> c_int {
    if summary.is_null() || ctx.is_null() {
        return 0;
    }
    let res = catch_unwind(AssertUnwindSafe(|| {
        let out = unsafe { &mut *ctx.cast::<Vec<LogSpacemapSummary>>() };
        let s = unsafe { &*summary };
        out.push(LogSpacemapSummary {
            sm_object: s.sm_object.to_string(),
            txg: s.txg.to_string(),
            nblocks: s.nblocks.to_string(),
            mscount: s.mscount.to_string(),
            sm_length: s.sm_length.to_string(),
            sm_length_hex: format!("0x{:x}", s.sm_length),
            sm_alloc: s.sm_alloc.to_string(),
            sm_alloc_hex: format!("0x{:x}", s.sm_alloc as u64),
            sm_blksz: s.sm_blksz,
            total_entries: s.total_entries.to_string(),
            valid_entries: s.valid_entries.to_string(),
            obsolete_entries: s.obsolete_entries.to_string(),
            alloc_entries: s.alloc_entries.to_string(),
            free_entries: s.free_entries.to_string(),
        });
    }));
    if res.is_ok() { 0 } else { 5 }
}

fn convert_metaslab_summary(raw: &vz_metaslab_summary_t) -> MetaslabSummary {
    let on_disk_histogram = if raw.has_on_disk_histogram != 0 {
        build_histogram(&raw.on_disk_histogram, raw.sm_shift)
    } else {
        Vec::new()
    };

    MetaslabSummary {
        id: raw.id.to_string(),
        offset: raw.offset.to_string(),
        offset_hex: format!("0x{:x}", raw.offset),
        size: raw.size.to_string(),
        allocated: raw.allocated.to_string(),
        free: raw.free.to_string(),
        utilization_pct: (raw.utilization_pct * 10_000.0).round() / 10_000.0,
        free_pct: (raw.free_pct * 10_000.0).round() / 10_000.0,
        fragmentation: (raw.has_fragmentation != 0).then_some(raw.fragmentation),
        sm_object: raw.sm_object.to_string(),
        sm_length: raw.sm_length.to_string(),
        sm_length_hex: format!("0x{:x}", raw.sm_length),
        sm_alloc: raw.sm_alloc.to_string(),
        sm_alloc_hex: format!("0x{:x}", raw.sm_alloc as u64),
        sm_shift: raw.sm_shift,
        sm_blksz: raw.sm_blksz,
        unflushed_txg: raw.unflushed_txg.to_string(),
        unflushed_allocs: raw.unflushed_allocs.to_string(),
        unflushed_frees: raw.unflushed_frees.to_string(),
        on_disk_histogram,
    }
}

unsafe fn collect_pool_log_spacemaps(
    spa: *mut vz_spa_t,
) -> (String, bool, Vec<LogSpacemapSummary>, u64, u64) {
    let mut pool_buf = [0 as c_char; 256];
    let mut active: u8 = 0;
    let mut list: Vec<LogSpacemapSummary> = Vec::new();
    let ctx_ptr: *mut c_void = (&mut list as *mut Vec<LogSpacemapSummary>).cast();

    let _ = unsafe {
        vz_spa_iter_log_spacemaps(
            spa,
            pool_buf.as_mut_ptr(),
            pool_buf.len(),
            &mut active,
            Some(log_sm_summary_trampoline),
            ctx_ptr,
        )
    };

    let mut total_entries = 0u64;
    let mut valid_entries = 0u64;
    for item in &list {
        total_entries += item.total_entries.parse::<u64>().unwrap_or(0);
        valid_entries += item.valid_entries.parse::<u64>().unwrap_or(0);
    }

    (
        c_buf_to_string(&pool_buf),
        active != 0,
        list,
        total_entries,
        valid_entries,
    )
}

impl SpaHandle {
    pub fn vdev_metaslabs(&self, vdev_id: u64) -> Result<VdevMetaslabsResponse, ZpoolError> {
        let mut hdr = vz_vdev_metaslabs_header_t::default();
        let mut err_buf = [0 as c_char; 512];

        let rc = unsafe {
            vz_spa_get_vdev_metaslabs_header(
                self.ptr,
                vdev_id,
                &mut hdr,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };
        if rc != 0 {
            return Err(map_errno(rc, &format!("vdev {vdev_id}"), &err_buf, false));
        }

        let metaslab_group = (hdr.has_metaslab_group != 0).then(|| {
            let mg = &hdr.metaslab_group;
            MetaslabGroupInfo {
                class_name: c_buf_to_string(&mg.class_name),
                aliquot: mg.aliquot.to_string(),
                allocatable: mg.allocatable != 0,
                initialized: mg.initialized != 0,
                no_free_space: mg.no_free_space != 0,
                ms_ready: mg.ms_ready.to_string(),
                fragmentation: (mg.has_fragmentation != 0).then_some(mg.fragmentation),
                histogram: build_histogram(&mg.histogram, 0),
                class_fragmentation: (mg.has_class_fragmentation != 0)
                    .then_some(mg.class_fragmentation),
                class_alloc: mg.class_alloc.to_string(),
                class_space: mg.class_space.to_string(),
                class_histogram: build_histogram(&mg.class_histogram, 0),
            }
        });

        let mut metaslabs = Vec::with_capacity(hdr.metaslab_count as usize);
        for m in 0..hdr.metaslab_count {
            let mut present: u8 = 0;
            let mut raw_ms = vz_metaslab_summary_t::default();
            if unsafe {
                vz_spa_get_metaslab_summary(
                    self.ptr,
                    vdev_id,
                    m,
                    &mut present,
                    &mut raw_ms,
                    err_buf.as_mut_ptr(),
                    err_buf.len(),
                )
            } == 0
                && present != 0
            {
                metaslabs.push(convert_metaslab_summary(&raw_ms));
            }
        }

        let (_, _, log_spacemaps, log_total, log_valid) =
            unsafe { collect_pool_log_spacemaps(self.ptr) };

        Ok(VdevMetaslabsResponse {
            pool: c_buf_to_string(&hdr.pool_name),
            vdev_id: hdr.vdev_id.to_string(),
            vdev_type: c_buf_to_string(&hdr.vdev_type),
            vdev_guid: hdr.vdev_guid.to_string(),
            vdev_guid_hex: format!("0x{:016x}", hdr.vdev_guid),
            vdev_path: (hdr.has_vdev_path != 0).then(|| c_buf_to_string(&hdr.vdev_path)),
            alloc_bias: c_buf_to_string(&hdr.alloc_bias),
            is_concrete: hdr.is_concrete != 0,
            ashift: hdr.ashift,
            asize: hdr.asize.to_string(),
            alloc: hdr.alloc.to_string(),
            space: hdr.space.to_string(),
            metaslab_array: hdr.metaslab_array.to_string(),
            metaslab_shift: hdr.metaslab_shift,
            metaslab_count: hdr.metaslab_count.to_string(),
            ms_unflushed_phys_obj: hdr.ms_unflushed_phys_obj.to_string(),
            histogram_feature_active: hdr.histogram_feature_active != 0,
            log_spacemap_active: hdr.log_spacemap_active != 0,
            metaslab_group,
            metaslabs,
            log_spacemaps,
            log_spacemap_total_entries: log_total.to_string(),
            log_spacemap_valid_entries: log_valid.to_string(),
        })
    }

    pub fn metaslab_spacemap(
        &self,
        vdev_id: u64,
        ms_id: u64,
        params: &SpacemapQueryParams,
    ) -> Result<MetaslabSpacemapResponse, ZpoolError> {
        let op_filter = parse_op_filter(params.op.as_deref())?;
        let mut collector = SpacemapCollector::new(params, op_filter, false);

        let mut pool_buf = [0 as c_char; 256];
        let mut raw_ms = vz_metaslab_summary_t::default();
        let mut sm_alloc: i64 = 0;
        let mut err_buf = [0 as c_char; 512];
        let ctx_ptr: *mut c_void = (&mut collector as *mut SpacemapCollector<'_>).cast();

        let rc = unsafe {
            vz_metaslab_spacemap_iterate(
                self.ptr,
                vdev_id,
                ms_id,
                pool_buf.as_mut_ptr(),
                pool_buf.len(),
                &mut raw_ms,
                &mut sm_alloc,
                Some(spacemap_entry_trampoline),
                ctx_ptr,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };
        if rc != 0 {
            return Err(map_errno(
                rc,
                &format!("vdev {vdev_id} metaslab {ms_id}"),
                &err_buf,
                false,
            ));
        }

        let range_tree = if params.load_range_tree {
            let mut loaded: u8 = 0;
            let mut raw_rt = vz_range_tree_stats_t::default();
            let _ = unsafe {
                vz_metaslab_load_range_tree(self.ptr, vdev_id, ms_id, &mut loaded, &mut raw_rt)
            };
            (loaded != 0).then(|| MetaslabRangeTreeStats {
                segments: raw_rt.segments.to_string(),
                largest_allocatable: raw_rt.largest_allocatable.to_string(),
                free_space: raw_rt.free_space.to_string(),
                free_pct: (raw_rt.free_pct * 10_000.0).round() / 10_000.0,
                in_memory_histogram: build_histogram(&raw_rt.in_memory_histogram, 0),
            })
        } else {
            None
        };

        let (has_more, next_offset) = collector.pagination_more();
        let txgs = collector.sorted_txg_strings();

        Ok(MetaslabSpacemapResponse {
            pool: c_buf_to_string(&pool_buf),
            vdev_id: vdev_id.to_string(),
            metaslab: convert_metaslab_summary(&raw_ms),
            range_tree,
            offset: params.offset,
            limit: collector.effective_limit,
            total_entries: collector.total_entries.to_string(),
            alloc_entries: collector.alloc_entries.to_string(),
            free_entries: collector.free_entries.to_string(),
            total_alloc_bytes: collector.total_alloc_bytes.to_string(),
            total_free_bytes: collector.total_free_bytes.to_string(),
            net_alloc_bytes: collector.net_alloc_bytes.to_string(),
            consistent_with_summary: collector.net_alloc_bytes == sm_alloc,
            filtered_total: collector.filtered_total.to_string(),
            filtered_alloc_entries: collector.filtered_alloc_entries.to_string(),
            filtered_free_entries: collector.filtered_free_entries.to_string(),
            filtered_alloc_bytes: collector.filtered_alloc_bytes.to_string(),
            filtered_free_bytes: collector.filtered_free_bytes.to_string(),
            has_more,
            next_offset,
            min_txg: collector.min_txg.map(|t| t.to_string()),
            max_txg: collector.max_txg.map(|t| t.to_string()),
            valid_entries: None,
            obsolete_entries: None,
            txgs,
            txgs_truncated: collector.txgs_truncated,
            entries: collector.entries,
        })
    }

    pub fn log_spacemaps(&self) -> Result<PoolLogSpacemapsResponse, ZpoolError> {
        let (pool, feature_active, log_spacemaps, total_entries, valid_entries) =
            unsafe { collect_pool_log_spacemaps(self.ptr) };
        let obsolete_entries = total_entries.saturating_sub(valid_entries);

        Ok(PoolLogSpacemapsResponse {
            pool,
            feature_active,
            log_spacemaps,
            total_entries: total_entries.to_string(),
            valid_entries: valid_entries.to_string(),
            obsolete_entries: obsolete_entries.to_string(),
        })
    }

    pub fn log_spacemap_entries(
        &self,
        sm_obj: u64,
        params: &SpacemapQueryParams,
    ) -> Result<LogSpacemapEntriesResponse, ZpoolError> {
        let op_filter = parse_op_filter(params.op.as_deref())?;
        let mut collector = SpacemapCollector::new(params, op_filter, true);

        let mut hdr = vz_log_sm_header_t::default();
        let mut err_buf = [0 as c_char; 512];
        let ctx_ptr: *mut c_void = (&mut collector as *mut SpacemapCollector<'_>).cast();

        let rc = unsafe {
            vz_log_spacemap_iterate(
                self.ptr,
                sm_obj,
                &mut hdr,
                Some(spacemap_entry_trampoline),
                ctx_ptr,
                err_buf.as_mut_ptr(),
                err_buf.len(),
            )
        };
        if rc != 0 {
            return Err(map_errno(
                rc,
                &format!("log spacemap {sm_obj}"),
                &err_buf,
                false,
            ));
        }

        let (has_more, next_offset) = collector.pagination_more();
        let txgs = collector.sorted_txg_strings();

        Ok(LogSpacemapEntriesResponse {
            pool: c_buf_to_string(&hdr.pool_name),
            sm_object: hdr.sm_object.to_string(),
            log_txg: hdr.log_txg.to_string(),
            nblocks: hdr.nblocks.to_string(),
            mscount: hdr.mscount.to_string(),
            sm_length: hdr.sm_length.to_string(),
            sm_length_hex: format!("0x{:x}", hdr.sm_length),
            sm_alloc: hdr.sm_alloc.to_string(),
            sm_alloc_hex: format!("0x{:x}", hdr.sm_alloc as u64),
            sm_blksz: hdr.sm_blksz,
            offset: params.offset,
            limit: collector.effective_limit,
            total_entries: collector.total_entries.to_string(),
            alloc_entries: collector.alloc_entries.to_string(),
            free_entries: collector.free_entries.to_string(),
            total_alloc_bytes: collector.total_alloc_bytes.to_string(),
            total_free_bytes: collector.total_free_bytes.to_string(),
            net_alloc_bytes: collector.net_alloc_bytes.to_string(),
            consistent_with_summary: collector.net_alloc_bytes == hdr.sm_alloc,
            filtered_total: collector.filtered_total.to_string(),
            filtered_alloc_entries: collector.filtered_alloc_entries.to_string(),
            filtered_free_entries: collector.filtered_free_entries.to_string(),
            filtered_alloc_bytes: collector.filtered_alloc_bytes.to_string(),
            filtered_free_bytes: collector.filtered_free_bytes.to_string(),
            has_more,
            next_offset,
            min_txg: collector.min_txg.map(|t| t.to_string()),
            max_txg: collector.max_txg.map(|t| t.to_string()),
            valid_entries: Some(collector.valid_entries.to_string()),
            obsolete_entries: Some(collector.obsolete_entries.to_string()),
            txgs,
            txgs_truncated: collector.txgs_truncated,
            entries: collector.entries,
        })
    }
}
