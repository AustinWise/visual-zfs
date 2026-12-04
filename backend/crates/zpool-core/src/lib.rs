pub mod error;
pub mod manager;
pub mod models;
mod runtime;

pub use error::ZpoolError;
pub use manager::{PoolManager, PoolManagerConfig};
pub use models::{
    BlkptrInfo, BlockChecksumStatus, BlockReadResponse, BlockTreeEntry, BlockTreeParent,
    BlockVdevRef, BookmarkInfo, CloneRef, ComputedChecksum, DatasetInfo, DiscoveredPool,
    DnodeDetail, DnodeSummary, DslDatasetBonus, DslDirBonus, DslDirNode, DvaInfo, HistogramBucket,
    IndirectBlkptrEntry, LabelInspection, LogSpacemapEntriesResponse, LogSpacemapSummary,
    MetaslabGroupInfo, MetaslabRangeTreeStats, MetaslabSpacemapResponse, MetaslabSummary,
    MosSummary, ObjectBlocksResponse, ObjectDetailResponse, ObjectListResponse, ObjectPayload,
    ObjsetSummary, PathResolveResponse, PathStep, PoolDatasetsResponse, PoolFeatureInfo,
    PoolListResponse, PoolLogSpacemapsResponse, PoolSummary, ReadDvaBlockParams,
    ReadObjectBlockParams, SaAttrEntry, SaAttrLayoutEntry, SaAttrRegEntry, SaBonus, SaTimestamp,
    SaXattrEntry, SpaceMapEntry, SpacemapQueryParams, UberblockInfo, UsedBreakdown, VdevLabelInfo,
    VdevMetaslabsResponse, VdevNode, VdevTreeResponse, ZapEntry, ZapStats, ZplDirEntry,
    parse_checksum_str, parse_object_id, parse_u64_flexible, parse_zdb_block_spec,
};
pub use runtime::DEFAULT_ARC_MAX_BYTES;

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn test_data_dir() -> PathBuf {
        PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../../test-data")
            .canonicalize()
            .expect("test-data directory should exist")
    }

    #[test]
    fn parse_object_id_supports_special_and_u64() {
        assert_eq!(parse_object_id("0").unwrap(), 0);
        assert_eq!(parse_object_id("34").unwrap(), 34);
        assert_eq!(parse_object_id("-1").unwrap(), u64::MAX);
        assert_eq!(parse_object_id("-2").unwrap(), u64::MAX - 1);
        assert_eq!(parse_object_id("-3").unwrap(), u64::MAX - 2);
        assert!(parse_object_id("-4").is_err());
        assert!(parse_object_id("abc").is_err());
    }

    #[test]
    fn parse_block_helpers_work() {
        assert_eq!(parse_u64_flexible("0x4000", false).unwrap(), 0x4000);
        assert_eq!(parse_u64_flexible("16384", false).unwrap(), 16384);
        assert_eq!(parse_u64_flexible("4f400", true).unwrap(), 0x4f400);

        let ck = parse_checksum_str(
            "000000837fed9e5c:0001033fbded56d3:0141060d4656d14f:27beee824e9aae62",
        )
        .unwrap();
        assert_eq!(ck[0], 0x000000837fed9e5c);
        assert_eq!(ck[3], 0x27beee824e9aae62);
        assert!(parse_checksum_str("1234:5678").is_err());

        let spec = parse_zdb_block_spec("0:4f400:4000/e00:dci").unwrap();
        assert_eq!(spec.vdev_spec.as_deref(), Some("0"));
        assert_eq!(spec.offset, 0x4f400);
        assert_eq!(spec.lsize, 0x4000);
        assert_eq!(spec.psize, 0xe00);
        assert!(spec.decompress);
        assert!(spec.verify_checksum);
        assert!(spec.parse_indirect);
    }

    #[test]
    fn phase1_and_phase2_pool_dsl_dmu_and_path_inspection() {
        let dir = test_data_dir();
        let img = dir.join("simple-pool/vdev.zfs");
        assert!(img.is_file(), "expected {}", img.display());

        let manager = PoolManager::start(PoolManagerConfig {
            image_dirs: vec![dir.clone()],
            ..Default::default()
        })
        .expect("PoolManager should start");

        // 1. Discovery (scans immediate subdirectories like test-data/simple-pool/)
        let list = manager
            .list_pools(None, None)
            .expect("list_pools should succeed");
        let discovered = list
            .pools
            .iter()
            .find(|p| p.name == "test-pool")
            .expect("test-pool should be discovered");
        assert_eq!(discovered.guid, "8641574198018969262");
        assert_eq!(discovered.guid_hex, "0x77ed09f2b51a0eae");
        assert!(!discovered.is_open);

        // 2. Open & Summary (verify against `zdb -C` and `zdb -u`)
        let summary = manager
            .open_pool("test-pool".to_string(), None, None)
            .expect("open_pool should succeed");
        assert_eq!(summary.name, "test-pool");
        assert_eq!(summary.guid, "8641574198018969262");
        assert_eq!(summary.guid_hex, "0x77ed09f2b51a0eae");
        assert_eq!(summary.version, "5000");
        assert_eq!(summary.min_ashift, 9);
        assert_eq!(summary.max_ashift, 9);
        assert_eq!(summary.uberblock.txg, "201");
        assert_eq!(summary.uberblock.timestamp, "1795735601");
        assert_eq!(summary.uberblock.guid_sum, "16108559729969385394");
        assert_eq!(summary.uberblock.magic, "0x0000000000bab10c");
        assert_eq!(summary.uberblock.rootbp.type_name, "DMU objset");
        assert_eq!(summary.uberblock.rootbp.dvas.len(), 3);
        assert_eq!(summary.uberblock.rootbp.dvas[0].vdev, "0");
        assert_eq!(summary.uberblock.rootbp.dvas[0].offset_hex, "0x5a200");
        assert_eq!(summary.uberblock.rootbp.dvas[0].asize_hex, "0x200");
        assert_eq!(summary.uberblock.rootbp.fill, "57");
        assert!(
            summary
                .features_for_read
                .contains(&"com.delphix:embedded_data".to_string())
        );
        assert_eq!(
            summary.config.get("pool_guid").and_then(|v| v.as_str()),
            Some("8641574198018969262")
        );

        // 3. Vdev tree
        let vdevs = manager
            .get_vdevs("test-pool".to_string(), None, None)
            .expect("get_vdevs should succeed");
        assert_eq!(vdevs.pool, "test-pool");
        let root = vdevs.root.expect("root vdev should exist");
        assert_eq!(root.vdev_type, "root");
        assert_eq!(root.children.len(), 1);
        let leaf = &root.children[0];
        assert_eq!(leaf.vdev_type, "file");
        assert_eq!(leaf.guid, "7466985531950416132");
        assert_eq!(leaf.ashift, 9);
        assert_eq!(leaf.asize, "62390272");
        assert_eq!(leaf.metaslab_array, "132");
        assert_eq!(leaf.metaslab_shift, 24);
        assert!(leaf.is_leaf);

        // 4. Standalone vdev label & uberblock ring reading (`zdb -lu`)
        let labels = manager
            .read_labels(img.to_string_lossy().into_owned())
            .expect("read_labels should succeed");
        assert_eq!(labels.labels.len(), 4);
        assert_eq!(labels.active_txg, "201");
        assert_eq!(labels.uberblock_slots, 128);
        for (idx, lbl) in labels.labels.iter().enumerate() {
            assert_eq!(lbl.index as usize, idx);
            assert!(lbl.readable, "label {idx} should be readable");
            assert!(
                lbl.nvlist_checksum_valid,
                "label {idx} nvlist checksum should be valid"
            );
            assert_eq!(
                lbl.nvlist.get("pool_guid").and_then(|v| v.as_str()),
                Some("8641574198018969262")
            );
            assert!(
                lbl.uberblocks
                    .iter()
                    .any(|u| u.txg == "201" && u.checksum_valid),
                "label {idx} should contain valid active uberblock TXG 201"
            );
        }

        // 5. Path allowlist enforcement
        let denied = manager.read_labels("/etc/passwd".to_string());
        assert!(matches!(denied, Err(ZpoolError::PathNotAllowed(_))));

        // --- Phase 2: DSL Hierarchy, Feature Flags, Objsets, Dnodes & POSIX Path Resolution ---

        // 6. DSL Hierarchy & Feature Flags (`zdb -d`, `zdb -dd`)
        let datasets = manager
            .get_datasets("test-pool".to_string(), None, None)
            .expect("get_datasets should succeed");
        assert_eq!(datasets.pool, "test-pool");
        assert_eq!(datasets.mos.id, "0");
        assert_eq!(datasets.mos.objset_type, "META");
        assert_eq!(datasets.mos.creation_txg, "4");
        assert_eq!(datasets.mos.used_objects, "57");
        assert_eq!(datasets.mos.root_dir_obj, "32");
        assert_eq!(datasets.mos.mos_dir_obj, "35");
        assert_eq!(datasets.mos.free_dir_obj, "38");
        assert_eq!(datasets.mos.origin_snap_obj, "48");

        let root_dir = datasets.root_dir.expect("root_dir should exist");
        assert_eq!(root_dir.id, "32");
        assert_eq!(root_dir.full_name, "test-pool");
        assert_eq!(root_dir.head_dataset_obj, "54");
        let root_ds = root_dir.head_dataset.as_ref().expect("root head dataset");
        assert_eq!(root_ds.id, "54");
        assert_eq!(root_ds.objset_type, "ZPL");
        assert_eq!(root_ds.creation_txg, "1");
        assert_eq!(root_ds.used_objects, "8");

        let sub_fs = root_dir
            .children
            .iter()
            .find(|c| c.name == "sub-fs")
            .expect("sub-fs dir should exist");
        assert_eq!(sub_fs.id, "385");
        let sub_fs_ds = sub_fs.head_dataset.as_ref().expect("sub-fs head dataset");
        assert_eq!(sub_fs_ds.id, "388");
        assert_eq!(sub_fs_ds.objset_type, "ZPL");
        assert_eq!(sub_fs_ds.creation_txg, "23");
        assert_eq!(sub_fs_ds.used_objects, "13");

        let sub_zvol = root_dir
            .children
            .iter()
            .find(|c| c.name == "sub-zvol")
            .expect("sub-zvol dir should exist");
        assert_eq!(sub_zvol.id, "512");
        let sub_zvol_ds = sub_zvol
            .head_dataset
            .as_ref()
            .expect("sub-zvol head dataset");
        assert_eq!(sub_zvol_ds.id, "515");
        assert_eq!(sub_zvol_ds.objset_type, "ZVOL");
        assert!(sub_zvol_ds.has_objset);
        assert_eq!(sub_zvol_ds.creation_txg, "29");
        assert_eq!(sub_zvol_ds.used_objects, "2");

        // Internal $ORIGIN dir/dataset has no on-disk objset
        let origin_dir = root_dir
            .children
            .iter()
            .find(|c| c.name == "$ORIGIN")
            .expect("$ORIGIN dir should exist");
        assert!(origin_dir.is_internal);
        let origin_head = origin_dir
            .head_dataset
            .as_ref()
            .expect("$ORIGIN head dataset should exist");
        assert!(!origin_head.has_objset);
        assert_eq!(origin_head.objset_type, "NONE");
        assert!(origin_dir.snapshots.iter().all(|s| !s.has_objset));

        let origin_mos_ds = manager
            .get_object(
                "test-pool".to_string(),
                0,
                origin_head.id.parse().unwrap(),
                None,
                None,
            )
            .expect("MOS $ORIGIN dataset dnode should load");
        assert!(
            !origin_mos_ds
                .object
                .dsl_dataset_bonus
                .as_ref()
                .unwrap()
                .has_objset
        );
        let origin_mos_dir = manager
            .get_object(
                "test-pool".to_string(),
                0,
                origin_dir.id.parse().unwrap(),
                None,
                None,
            )
            .expect("MOS $ORIGIN dir dnode should load");
        assert!(
            !origin_mos_dir
                .object
                .dsl_dir_bonus
                .as_ref()
                .unwrap()
                .head_has_objset
        );

        // Verify feature flags & refcounts against `zdb -dd`
        let userobj_feat = datasets
            .features
            .iter()
            .find(|f| f.name == "userobj_accounting")
            .expect("userobj_accounting feature should be listed");
        assert_eq!(userobj_feat.state, "active");
        assert_eq!(userobj_feat.refcount.as_deref(), Some("2"));

        let proj_feat = datasets
            .features
            .iter()
            .find(|f| f.name == "project_quota")
            .expect("project_quota feature should be listed");
        assert_eq!(proj_feat.state, "active");
        assert_eq!(proj_feat.refcount.as_deref(), Some("2"));

        // 7. MOS Object Cursor Pagination (`objset 0`) & Type Filtering
        let mut all_mos_ids = Vec::new();
        let mut cursor: Option<u64> = None;
        let mut pages = 0;
        loop {
            let page = manager
                .list_objects("test-pool".to_string(), 0, cursor, 15, None, None, None)
                .expect("MOS list_objects should succeed");
            if pages == 0 {
                assert_eq!(page.objset.id, "0");
                assert_eq!(page.objset.mos_root_dir_obj.as_deref(), Some("32"));
                assert_eq!(page.special_objects.len(), 1);
                assert_eq!(page.special_objects[0].display_id, "0");
                assert_eq!(page.special_objects[0].type_name, "DMU dnode");
            } else {
                assert!(page.special_objects.is_empty());
            }
            for obj in &page.objects {
                all_mos_ids.push(obj.id.clone());
            }
            pages += 1;
            if !page.has_more {
                assert!(page.next_cursor.is_none());
                break;
            }
            cursor = page
                .next_cursor
                .as_deref()
                .map(|s| s.parse::<u64>().unwrap());
        }
        assert!(pages >= 4, "expected multiple pages for 57 MOS objects");
        assert_eq!(all_mos_ids.len(), 57);
        assert_eq!(all_mos_ids.first().map(String::as_str), Some("1"));
        assert_eq!(all_mos_ids.last().map(String::as_str), Some("1152"));

        let dsl_dirs = manager
            .list_objects(
                "test-pool".to_string(),
                0,
                None,
                50,
                Some("DSL directory".to_string()),
                None,
                None,
            )
            .expect("filtered MOS list should succeed");
        let dir_ids: Vec<&str> = dsl_dirs
            .objects
            .iter()
            .filter(|o| o.type_name == "DSL directory")
            .map(|o| o.id.as_str())
            .collect();
        assert_eq!(dir_ids, vec!["32", "35", "38", "42", "385", "512"]);

        // 8. MOS Root DSL Dir (obj 32) & Dataset (obj 388) Dnode Inspection (`zdb -dddd`)
        let mos_root_dir = manager
            .get_object("test-pool".to_string(), 0, 32, None, None)
            .expect("MOS obj 32 should load");
        assert_eq!(mos_root_dir.object.summary.type_name, "DSL directory");
        assert_eq!(mos_root_dir.object.summary.bonus_type_name, "DSL directory");
        assert_eq!(mos_root_dir.object.summary.bonus_size, "256");
        let dir_bonus = mos_root_dir
            .object
            .dsl_dir_bonus
            .expect("dsl_dir_bonus should be decoded");
        assert_eq!(dir_bonus.head_dataset_obj, "54");
        assert_eq!(dir_bonus.child_dir_zapobj, "34");
        assert_eq!(dir_bonus.props_zapobj, "33");
        assert_eq!(dir_bonus.origin_obj, "48");

        let mos_subfs_ds = manager
            .get_object("test-pool".to_string(), 0, 388, None, None)
            .expect("MOS obj 388 should load");
        assert_eq!(mos_subfs_ds.object.summary.bonus_type_name, "DSL dataset");
        let ds_bonus = mos_subfs_ds
            .object
            .dsl_dataset_bonus
            .expect("dsl_dataset_bonus should be decoded");
        assert_eq!(ds_bonus.dir_obj, "385");
        assert_eq!(ds_bonus.creation_txg, "23");
        assert_eq!(ds_bonus.deadlist_obj, "390");
        assert_eq!(ds_bonus.bp.fill, "13");

        // 9. Dataset Objset Listing & Dnode Details (`test-pool/sub-fs`, ID 388)
        let subfs_objs = manager
            .list_objects("test-pool".to_string(), 388, None, 100, None, None, None)
            .expect("sub-fs list_objects should succeed");
        assert_eq!(subfs_objs.objset.name, "test-pool/sub-fs");
        assert_eq!(subfs_objs.objset.objset_type, "ZPL");
        assert_eq!(subfs_objs.objset.root_znode_obj.as_deref(), Some("34"));
        assert_eq!(subfs_objs.special_objects.len(), 4);
        assert_eq!(
            subfs_objs
                .special_objects
                .iter()
                .map(|o| o.display_id.as_str())
                .collect::<Vec<_>>(),
            vec!["-3", "-2", "-1", "0"]
        );
        assert_eq!(subfs_objs.objects.len(), 13);

        // Special object -1 lookup
        let userused = manager
            .get_object("test-pool".to_string(), 388, u64::MAX, None, None)
            .expect("special object -1 should load");
        assert_eq!(userused.object.summary.display_id, "-1");
        assert!(userused.object.summary.is_special);
        assert_eq!(
            userused.object.summary.type_name,
            "ZFS user/group/project used"
        );

        // Fat ZAP directory object 385 metadata (`zdb -dddd`)
        let fat_dir = manager
            .get_object("test-pool".to_string(), 388, 385, None, None)
            .expect("obj 385 should load");
        assert_eq!(fat_dir.object.summary.type_name, "ZFS directory");
        assert_eq!(fat_dir.object.summary.bonus_type_name, "System attributes");
        assert_eq!(fat_dir.object.summary.bonus_size, "176");
        assert_eq!(fat_dir.object.summary.indirection, 2);
        assert_eq!(fat_dir.object.summary.metadata_block_size, "131072");
        assert_eq!(fat_dir.object.summary.data_block_size, "16384");
        assert_eq!(fat_dir.object.summary.lsize, "32768");
        assert_eq!(fat_dir.object.summary.dnode_size, "512");
        assert_eq!(fat_dir.object.summary.max_blkid, "1");
        assert!(
            fat_dir
                .object
                .summary
                .flag_names
                .contains(&"USED_BYTES".to_string())
        );
        assert!(!fat_dir.object.blkptrs.is_empty());

        // 10. POSIX Path Resolution (`zdb -O`)
        let resolved_root = manager
            .resolve_path("test-pool".to_string(), 388, "/".to_string(), None, None)
            .expect("resolve '/' should succeed");
        assert_eq!(resolved_root.object_id, "34");
        assert_eq!(resolved_root.normalized_path, "/");
        assert_eq!(resolved_root.steps.len(), 1);

        let resolved_sub = manager
            .resolve_path(
                "test-pool".to_string(),
                388,
                "/sub.txt".to_string(),
                None,
                None,
            )
            .expect("resolve '/sub.txt' should succeed");
        assert_eq!(resolved_sub.object_id, "2");
        assert_eq!(resolved_sub.object.summary.type_name, "ZFS plain file");

        let resolved_nested = manager
            .resolve_path(
                "test-pool".to_string(),
                388,
                "test-dir/1.txt".to_string(),
                None,
                None,
            )
            .expect("resolve 'test-dir/1.txt' should succeed");
        assert_eq!(resolved_nested.object_id, "3");
        assert_eq!(resolved_nested.normalized_path, "/test-dir/1.txt");
        assert_eq!(resolved_nested.steps.len(), 3);
        assert_eq!(resolved_nested.steps[0].object_id, "34");
        assert_eq!(resolved_nested.steps[1].object_id, "128");
        assert_eq!(resolved_nested.steps[2].object_id, "3");

        let resolved_2 = manager
            .resolve_path(
                "test-pool".to_string(),
                388,
                "/test-dir/2.txt".to_string(),
                None,
                None,
            )
            .expect("resolve '/test-dir/2.txt' should succeed");
        assert_eq!(resolved_2.object_id, "256");

        let resolved_fat = manager
            .resolve_path(
                "test-pool".to_string(),
                388,
                "/fat-zap-dir".to_string(),
                None,
                None,
            )
            .expect("resolve '/fat-zap-dir' should succeed");
        assert_eq!(resolved_fat.object_id, "385");

        let missing = manager.resolve_path(
            "test-pool".to_string(),
            388,
            "/no/such/file.txt".to_string(),
            None,
            None,
        );
        assert!(matches!(missing, Err(ZpoolError::NotFound { .. })));

        let invalid_mos_resolve =
            manager.resolve_path("test-pool".to_string(), 0, "/".to_string(), None, None);
        assert!(matches!(
            invalid_mos_resolve,
            Err(ZpoolError::InvalidInput(_))
        ));

        // --- Phase 3: Primary Dnode Payload Decoders, Block Trees & Block Reader ---

        // 11. MOS Object Directory (obj 1, Fat ZAP)
        let mos_objdir = manager
            .get_object("test-pool".to_string(), 0, 1, None, None)
            .expect("MOS obj 1 should load");
        match &mos_objdir.object.payload {
            ObjectPayload::Zap {
                stats,
                entries,
                total_entries,
                truncated,
            } => {
                assert!(!truncated);
                assert_eq!(total_entries, "18");
                let st = stats.as_ref().expect("Fat ZAP stats should be present");
                assert!(!st.is_microzap);
                assert_eq!(st.num_entries, "18");
                assert_eq!(st.num_leafs, "2");
                let root_ds = entries
                    .iter()
                    .find(|e| e.key == "root_dataset")
                    .expect("root_dataset entry should exist");
                assert_eq!(root_ds.values, vec!["32"]);
                assert_eq!(root_ds.link_objset_id.as_deref(), Some("0"));
                assert_eq!(root_ds.link_obj_id.as_deref(), Some("32"));
                let salt = entries
                    .iter()
                    .find(|e| e.key == "org.illumos:checksum_salt")
                    .expect("checksum_salt entry should exist");
                assert_eq!(salt.display_kind, "hex");
                assert!(
                    salt.hex_value
                        .as_deref()
                        .unwrap_or("")
                        .starts_with("f814ccb4")
                );
            }
            other => panic!("expected Zap payload for MOS obj 1, got {other:?}"),
        }

        // 12. MOS Packed NVList (obj 61)
        let mos_config = manager
            .get_object("test-pool".to_string(), 0, 61, None, None)
            .expect("MOS obj 61 should load");
        match &mos_config.object.payload {
            ObjectPayload::PackedNvlist {
                packed_size,
                error,
                value,
            } => {
                assert!(error.is_none());
                assert!(packed_size.parse::<u64>().unwrap() > 0);
                let nvl = value.as_ref().expect("nvlist value should unpack");
                assert_eq!(nvl.get("name").and_then(|v| v.as_str()), Some("test-pool"));
                assert_eq!(
                    nvl.get("pool_guid").and_then(|v| v.as_str()),
                    Some("8641574198018969262")
                );
            }
            other => panic!("expected PackedNvlist for MOS obj 61, got {other:?}"),
        }

        // 13. MOS BPOBJ (obj 62), Object Array (obj 132), Uint64 Array (obj 136)
        let mos_bpobj = manager
            .get_object("test-pool".to_string(), 0, 62, None, None)
            .expect("MOS obj 62 should load");
        match &mos_bpobj.object.payload {
            ObjectPayload::Bpobj {
                has_header,
                total_blkptrs,
                blkptrs,
                ..
            } => {
                assert!(has_header);
                assert_eq!(total_blkptrs, "0");
                assert!(blkptrs.is_empty());
            }
            other => panic!("expected Bpobj for MOS obj 62, got {other:?}"),
        }

        let mos_objarr = manager
            .get_object("test-pool".to_string(), 0, 132, None, None)
            .expect("MOS obj 132 should load");
        match &mos_objarr.object.payload {
            ObjectPayload::ObjectArray { values, .. } => {
                assert_eq!(
                    values,
                    &vec!["138".to_string(), "137".to_string(), "135".to_string()]
                );
            }
            other => panic!("expected ObjectArray for MOS obj 132, got {other:?}"),
        }

        let mos_u64 = manager
            .get_object("test-pool".to_string(), 0, 136, None, None)
            .expect("MOS obj 136 should load");
        assert!(matches!(
            mos_u64.object.payload,
            ObjectPayload::Uint64Array { .. }
        ));

        // 14. ZPL Directory (MicroZAP obj 34 & Fat ZAP obj 385), SA Registration (35), SA Layouts (36), Master Node (1), Plain File (2)
        let subfs_root_dir = manager
            .get_object("test-pool".to_string(), 388, 34, None, None)
            .expect("sub-fs root dir 34 should load");
        match &subfs_root_dir.object.payload {
            ObjectPayload::ZplDir { stats, entries, .. } => {
                assert!(stats.as_ref().unwrap().is_microzap);
                assert_eq!(entries.len(), 3);
                let sub_txt = entries.iter().find(|e| e.name == "sub.txt").unwrap();
                assert_eq!(sub_txt.object_id, "2");
                assert_eq!(sub_txt.dirent_type, "Regular File");
                let fat_entry = entries.iter().find(|e| e.name == "fat-zap-dir").unwrap();
                assert_eq!(fat_entry.object_id, "385");
                assert_eq!(fat_entry.dirent_type, "Directory");
            }
            other => panic!("expected ZplDir for sub-fs obj 34, got {other:?}"),
        }

        match &fat_dir.object.payload {
            ObjectPayload::ZplDir { stats, entries, .. } => {
                assert!(!stats.as_ref().unwrap().is_microzap);
                assert_eq!(entries.len(), 1);
                assert_eq!(entries[0].object_id, "512");
                assert_eq!(entries[0].dirent_type, "Regular File");
            }
            other => panic!("expected ZplDir for sub-fs obj 385, got {other:?}"),
        }

        let sa_reg = manager
            .get_object("test-pool".to_string(), 388, 35, None, None)
            .expect("SA attr registration obj 35 should load");
        match &sa_reg.object.payload {
            ObjectPayload::SaAttrReg { entries, .. } => {
                assert_eq!(entries.len(), 22);
                let mode_attr = entries.iter().find(|e| e.name == "ZPL_MODE").unwrap();
                assert_eq!(mode_attr.length, 8);
                assert_eq!(mode_attr.byteswap, 0);
                assert_eq!(mode_attr.attr_num, 5);
            }
            other => panic!("expected SaAttrReg for obj 35, got {other:?}"),
        }

        let sa_layouts = manager
            .get_object("test-pool".to_string(), 388, 36, None, None)
            .expect("SA attr layouts obj 36 should load");
        match &sa_layouts.object.payload {
            ObjectPayload::SaAttrLayouts { entries, .. } => {
                assert_eq!(entries.len(), 1);
                assert_eq!(entries[0].layout_id, "2");
                assert_eq!(
                    entries[0].attrs,
                    vec![5, 6, 4, 12, 13, 7, 11, 0, 1, 2, 3, 8, 21, 16, 19]
                );
            }
            other => panic!("expected SaAttrLayouts for obj 36, got {other:?}"),
        }

        let master_node = manager
            .get_object("test-pool".to_string(), 388, 1, None, None)
            .expect("ZFS master node obj 1 should load");
        match &master_node.object.payload {
            ObjectPayload::Zap { entries, .. } => {
                let root_entry = entries.iter().find(|e| e.key == "ROOT").unwrap();
                assert_eq!(root_entry.values, vec!["34"]);
                assert_eq!(root_entry.link_objset_id.as_deref(), Some("388"));
                assert_eq!(root_entry.link_obj_id.as_deref(), Some("34"));
            }
            other => panic!("expected Zap for master node obj 1, got {other:?}"),
        }

        let plain_file = manager
            .get_object("test-pool".to_string(), 388, 2, None, None)
            .expect("plain file obj 2 should load");
        match &plain_file.object.payload {
            ObjectPayload::RawPreview {
                total_size,
                preview_len,
                hex,
            } => {
                assert_eq!(total_size, "512");
                assert_eq!(*preview_len, 512);
                assert_eq!(hex.len(), 1024);
            }
            other => panic!("expected RawPreview for obj 2, got {other:?}"),
        }

        // 14b. Decoded DMU_OT_SA bonus buffers (cross-checked against `zdb -dddd`)
        assert!(master_node.object.sa_bonus.is_none());
        assert!(mos_root_dir.object.sa_bonus.is_none());

        let root_sa = subfs_root_dir
            .object
            .sa_bonus
            .as_ref()
            .expect("sub-fs root dir obj 34 should decode DMU_OT_SA bonus");
        assert_eq!(root_sa.magic, "0x002f505a");
        assert_eq!(root_sa.layout_num, "2");
        assert_eq!(root_sa.hdr_size, 8);
        assert_eq!(root_sa.sa_master_obj, "32");
        assert_eq!(root_sa.sa_registry_obj, "35");
        assert_eq!(root_sa.sa_layouts_obj, "36");
        assert!(!root_sa.has_spill_sa);
        assert_eq!(root_sa.path.as_deref(), Some("/"));
        assert!(!root_sa.on_delete_queue);
        assert_eq!(root_sa.mode_octal.as_deref(), Some("040755"));
        assert_eq!(root_sa.mode_string.as_deref(), Some("drwxr-xr-x"));
        assert_eq!(root_sa.file_type.as_deref(), Some("Directory"));
        assert_eq!(root_sa.size.as_deref(), Some("5"));
        assert_eq!(root_sa.uid.as_deref(), Some("0"));
        assert_eq!(root_sa.gid.as_deref(), Some("0"));
        assert_eq!(root_sa.parent.as_deref(), Some("34"));
        assert_eq!(root_sa.links.as_deref(), Some("4"));
        assert_eq!(root_sa.r#gen.as_deref(), Some("23"));
        assert_eq!(root_sa.pflags_hex.as_deref(), Some("0x840800000144"));
        assert!(root_sa.pflag_names.contains(&"ZFS_ACL_TRIVIAL".to_string()));
        assert!(root_sa.pflag_names.contains(&"ZFS_PROJID".to_string()));
        assert!(
            root_sa
                .pflag_names
                .contains(&"ZFS_NO_EXECS_DENIED".to_string())
        );
        assert_eq!(root_sa.projid.as_deref(), Some("0"));
        assert!(root_sa.atime.is_some());
        assert!(root_sa.mtime.is_some());
        assert!(root_sa.ctime.is_some());
        assert!(root_sa.crtime.is_some());
        assert_eq!(root_sa.attributes.len(), 15);
        assert!(root_sa.attributes.iter().all(|a| a.location == "bonus"));
        let mode_slot = root_sa
            .attributes
            .iter()
            .find(|a| a.name == "ZPL_MODE")
            .expect("ZPL_MODE attribute should be present in layout");
        assert_eq!(mode_slot.attr_num, 5);
        assert_eq!(mode_slot.offset, 8);
        assert_eq!(mode_slot.length, 8);
        assert!(!mode_slot.is_variable);

        let file_sa = plain_file
            .object
            .sa_bonus
            .as_ref()
            .expect("sub-fs plain file obj 2 should decode DMU_OT_SA bonus");
        assert_eq!(file_sa.path.as_deref(), Some("/sub.txt"));
        assert_eq!(file_sa.mode_octal.as_deref(), Some("0100644"));
        assert_eq!(file_sa.mode_string.as_deref(), Some("-rw-r--r--"));
        assert_eq!(file_sa.file_type.as_deref(), Some("Regular File"));
        assert_eq!(file_sa.size.as_deref(), Some("33"));
        assert_eq!(file_sa.parent.as_deref(), Some("34"));
        assert_eq!(file_sa.links.as_deref(), Some("1"));
        assert_eq!(file_sa.r#gen.as_deref(), Some("43"));
        assert_eq!(file_sa.pflags_hex.as_deref(), Some("0x840800000004"));
        assert_eq!(file_sa.projid.as_deref(), Some("0"));

        let fat_sa = fat_dir
            .object
            .sa_bonus
            .as_ref()
            .expect("sub-fs fat-zap-dir obj 385 should decode DMU_OT_SA bonus");
        assert_eq!(fat_sa.path.as_deref(), Some("/fat-zap-dir"));
        assert_eq!(fat_sa.parent.as_deref(), Some("34"));
        assert_eq!(fat_sa.links.as_deref(), Some("2"));
        assert_eq!(fat_sa.r#gen.as_deref(), Some("51"));
        assert_eq!(fat_sa.size.as_deref(), Some("3"));

        let nested_sa = resolved_nested
            .object
            .sa_bonus
            .as_ref()
            .expect("resolved nested file obj 3 should decode DMU_OT_SA bonus");
        assert_eq!(nested_sa.path.as_deref(), Some("/test-dir/1.txt"));
        assert_eq!(nested_sa.parent.as_deref(), Some("128"));
        assert_eq!(nested_sa.size.as_deref(), Some("2"));
        assert_eq!(nested_sa.r#gen.as_deref(), Some("46"));

        // Special object -1 ZAP payload
        match &userused.object.payload {
            ObjectPayload::Zap { entries, .. } => {
                assert_eq!(entries.len(), 2);
            }
            other => panic!("expected Zap for special obj -1, got {other:?}"),
        }

        // 15. Lazy Indirect Block Tree Traversal (`zdb -ddddd`)
        // 15a. sub-fs obj 385 (L1 -> 2 L0 blocks)
        let fat_root_blocks = manager
            .get_object_blocks(
                "test-pool".to_string(),
                388,
                385,
                None,
                0,
                128,
                false,
                None,
                None,
            )
            .expect("obj 385 root blocks should load");
        assert_eq!(fat_root_blocks.nlevels, 2);
        assert_eq!(fat_root_blocks.level, 1);
        assert_eq!(fat_root_blocks.entries.len(), 1);
        assert!(fat_root_blocks.entries[0].has_children);
        assert_eq!(fat_root_blocks.entries[0].bp.dvas[0].offset_hex, "0x50400");

        let fat_l0_blocks = manager
            .get_object_blocks(
                "test-pool".to_string(),
                388,
                385,
                Some((1, 0)),
                0,
                128,
                false,
                None,
                None,
            )
            .expect("obj 385 L1 children should load");
        assert_eq!(fat_l0_blocks.level, 0);
        assert!(!fat_l0_blocks.fill_mismatch);
        assert_eq!(fat_l0_blocks.entries.len(), 2);
        assert_eq!(fat_l0_blocks.entries[0].logical_offset_hex, "0x0");
        assert_eq!(fat_l0_blocks.entries[0].bp.dvas[0].offset_hex, "0x4f200");
        assert_eq!(fat_l0_blocks.entries[1].logical_offset_hex, "0x4000");
        assert_eq!(fat_l0_blocks.entries[1].bp.dvas[0].offset_hex, "0x4f400");

        // 15b. Multi-level (6-level) meta dnode in test-pool (objset 54, obj 0): L5 -> ... -> L0
        let ds54_l0 = manager
            .get_object_blocks(
                "test-pool".to_string(),
                54,
                0,
                Some((1, 0)),
                0,
                128,
                false,
                None,
                None,
            )
            .expect("objset 54 meta dnode L1->L0 should load");
        assert_eq!(ds54_l0.level, 0);
        assert!(!ds54_l0.fill_mismatch);
        assert_eq!(ds54_l0.entries.len(), 3);
        assert_eq!(ds54_l0.entries[0].bp.dvas[0].offset_hex, "0x1c800");
        assert_eq!(ds54_l0.entries[1].logical_offset_hex, "0x4000");
        assert_eq!(ds54_l0.entries[2].logical_offset_hex, "0x10000");

        // 16. Object Block Reading (Compressed + Embedded + Indirect) with Checksum Verification
        let read_fat_l0 = manager
            .read_object_block(
                "test-pool".to_string(),
                ReadObjectBlockParams {
                    objset_id: 388,
                    obj_id: 385,
                    is_spill: false,
                    level: 0,
                    blkid: 1,
                    parse_indirect: false,
                    view_offset: 0,
                    view_len: 65536,
                },
                None,
                None,
            )
            .expect("read obj 385 L0 blkid 1 should succeed");
        assert_eq!(read_fat_l0.raw_size, "3584");
        assert_eq!(read_fat_l0.decompressed_size, "16384");
        assert!(read_fat_l0.decompressed);
        assert_eq!(read_fat_l0.compress_used, "lz4");
        assert_eq!(read_fat_l0.checksum.verified, Some(true));
        assert_eq!(
            read_fat_l0.checksum.computed.as_deref(),
            Some("000000837fed9e5c:0001033fbded56d3:0141060d4656d14f:27beee824e9aae62")
        );
        assert_eq!(read_fat_l0.raw_hex_len, 3584);
        assert_eq!(read_fat_l0.decompressed_hex_len, 16384);

        // Indirect block read auto-parses child blkptrs
        let read_fat_l1 = manager
            .read_object_block(
                "test-pool".to_string(),
                ReadObjectBlockParams {
                    objset_id: 388,
                    obj_id: 385,
                    is_spill: false,
                    level: 1,
                    blkid: 0,
                    parse_indirect: true,
                    view_offset: 0,
                    view_len: 4096,
                },
                None,
                None,
            )
            .expect("read obj 385 L1 blkid 0 should succeed");
        assert_eq!(read_fat_l1.checksum.verified, Some(true));
        assert_eq!(read_fat_l1.indirect_blkptrs.len(), 2);

        // Embedded block read (sub-fs obj 2 = /sub.txt)
        let read_embedded = manager
            .read_object_block(
                "test-pool".to_string(),
                ReadObjectBlockParams {
                    objset_id: 388,
                    obj_id: 2,
                    is_spill: false,
                    level: 0,
                    blkid: 0,
                    parse_indirect: false,
                    view_offset: 0,
                    view_len: 4096,
                },
                None,
                None,
            )
            .expect("read embedded block obj 2 should succeed");
        assert!(read_embedded.is_embedded);
        assert!(read_embedded.decompressed);
        assert_eq!(read_embedded.decompressed_size, "512");
        assert_eq!(read_embedded.decompressed_hex_len, 512);

        // 17. Standalone `zdb -R` DVA Block Read (auto-decompress + multi-checksum + indirect)
        let dva_params = parse_zdb_block_spec("0:4f400:4000/e00:dc").unwrap();
        let read_dva = manager
            .read_dva_block("test-pool".to_string(), dva_params, None, None)
            .expect("zdb -R DVA read should succeed");
        assert_eq!(read_dva.raw_size, "3584");
        assert_eq!(read_dva.decompressed_size, "16384");
        assert!(read_dva.decompressed);
        assert_eq!(read_dva.compress_used, "lz4");
        let f4 = read_dva
            .checksum
            .computed_all
            .iter()
            .find(|c| c.algorithm == "fletcher4")
            .expect("fletcher4 should be computed");
        assert_eq!(
            f4.value,
            "000000837fed9e5c:0001033fbded56d3:0141060d4656d14f:27beee824e9aae62"
        );

        let dva_indirect_params = parse_zdb_block_spec("0:50400:20000/400:di").unwrap();
        let read_dva_ind = manager
            .read_dva_block("test-pool".to_string(), dva_indirect_params, None, None)
            .expect("zdb -R indirect DVA read should succeed");
        assert!(read_dva_ind.decompressed);
        assert_eq!(read_dva_ind.indirect_blkptrs.len(), 2);

        // --- Phase 4: Allocation Internals (Metaslabs, Histograms, Space Maps & Log Space Maps) ---

        // 18. Vdev Metaslabs, Group & Pool Histograms (`zdb -m`, `zdb -mm`, `zdb -M`)
        let vdev_ms = manager
            .get_vdev_metaslabs("test-pool".to_string(), 0, None, None)
            .expect("get_vdev_metaslabs(0) should succeed");
        assert_eq!(vdev_ms.pool, "test-pool");
        assert_eq!(vdev_ms.vdev_id, "0");
        assert_eq!(vdev_ms.vdev_type, "file");
        assert_eq!(vdev_ms.alloc_bias, "normal");
        assert_eq!(vdev_ms.metaslab_array, "132");
        assert_eq!(vdev_ms.metaslab_shift, 24);
        assert_eq!(vdev_ms.metaslab_count, "3");
        assert_eq!(vdev_ms.ms_unflushed_phys_obj, "136");
        assert!(vdev_ms.histogram_feature_active);
        assert!(vdev_ms.log_spacemap_active);

        let mg = vdev_ms
            .metaslab_group
            .as_ref()
            .expect("metaslab_group should be present");
        assert_eq!(mg.class_name, "normal");
        assert_eq!(mg.fragmentation, Some(24));
        assert_eq!(mg.class_fragmentation, Some(24));
        let mg_bucket = |shift: u8| -> &str {
            mg.histogram
                .iter()
                .find(|b| b.shift == shift)
                .map(|b| b.count.as_str())
                .unwrap_or("0")
        };
        assert_eq!(mg_bucket(9), "14");
        assert_eq!(mg_bucket(10), "38");
        assert_eq!(mg_bucket(11), "17");
        assert_eq!(mg_bucket(12), "17");
        assert_eq!(mg_bucket(13), "10");
        assert_eq!(mg_bucket(14), "10");
        assert_eq!(mg_bucket(15), "8");
        assert_eq!(mg_bucket(23), "3");

        assert_eq!(vdev_ms.metaslabs.len(), 3);
        let ms0 = &vdev_ms.metaslabs[0];
        assert_eq!(ms0.id, "0");
        assert_eq!(ms0.offset_hex, "0x0");
        assert_eq!(ms0.size, "16777216");
        assert_eq!(ms0.sm_object, "138");
        assert_eq!(ms0.sm_length_hex, "0x398");
        assert_eq!(ms0.sm_alloc_hex, "0x12e00");
        assert_eq!(ms0.fragmentation, Some(24));
        assert_eq!(ms0.unflushed_txg, "201");
        assert_eq!(
            ms0.on_disk_histogram
                .iter()
                .find(|b| b.shift == 9)
                .map(|b| b.count.as_str()),
            Some("5")
        );
        assert_eq!(
            ms0.on_disk_histogram
                .iter()
                .find(|b| b.shift == 10)
                .map(|b| b.count.as_str()),
            Some("14")
        );
        assert_eq!(
            ms0.on_disk_histogram
                .iter()
                .find(|b| b.shift == 23)
                .map(|b| b.count.as_str()),
            Some("1")
        );

        let ms1 = &vdev_ms.metaslabs[1];
        assert_eq!(ms1.id, "1");
        assert_eq!(ms1.offset_hex, "0x1000000");
        assert_eq!(ms1.sm_object, "137");
        assert_eq!(ms1.sm_length_hex, "0x2f0");
        assert_eq!(ms1.sm_alloc_hex, "0x12e00");
        assert_eq!(ms1.unflushed_txg, "201");

        let ms2 = &vdev_ms.metaslabs[2];
        assert_eq!(ms2.id, "2");
        assert_eq!(ms2.offset_hex, "0x2000000");
        assert_eq!(ms2.sm_object, "135");
        assert_eq!(ms2.sm_length_hex, "0x248");
        assert_eq!(ms2.sm_alloc_hex, "0x9800");
        assert_eq!(ms2.unflushed_txg, "201");

        // 19. Metaslab Space Map Entries, In-Memory Range Tree & Filtering (`zdb -mmm` / `-mmmm`)
        let sm0 = manager
            .get_metaslab_spacemap(
                "test-pool".to_string(),
                0,
                0,
                SpacemapQueryParams {
                    offset: 0,
                    limit: 20,
                    load_range_tree: true,
                    ..Default::default()
                },
                None,
                None,
            )
            .expect("metaslab 0 spacemap should load");
        assert!(sm0.consistent_with_summary);
        assert_eq!(sm0.net_alloc_bytes, "77312");
        assert_eq!(sm0.entries.len(), 20);
        assert!(sm0.has_more);
        assert_eq!(sm0.next_offset, Some(20));
        assert_eq!(sm0.entries[0].op, "alloc");
        assert_eq!(sm0.entries[0].offset_hex, "0x0");
        assert_eq!(sm0.entries[0].end_offset_hex, "0x2dff");
        assert_eq!(sm0.entries[0].length_hex, "0x2e00");
        assert_eq!(sm0.entries[0].txg, "5");
        assert_eq!(sm0.entries[0].sync_pass, "1");

        let rt0 = sm0
            .range_tree
            .as_ref()
            .expect("in-memory range tree stats should load");
        assert_eq!(rt0.segments, "8");
        assert_eq!(
            rt0.in_memory_histogram
                .iter()
                .find(|b| b.shift == 9)
                .map(|b| b.count.as_str()),
            Some("2")
        );
        assert_eq!(
            rt0.in_memory_histogram
                .iter()
                .find(|b| b.shift == 10)
                .map(|b| b.count.as_str()),
            Some("8")
        );
        assert_eq!(
            rt0.in_memory_histogram
                .iter()
                .find(|b| b.shift == 23)
                .map(|b| b.count.as_str()),
            Some("1")
        );

        // Filter metaslab 0 space map to TXG 23 + FREE entries (6 entries in `zdb -mmmm`)
        let sm0_txg23_free = manager
            .get_metaslab_spacemap(
                "test-pool".to_string(),
                0,
                0,
                SpacemapQueryParams {
                    offset: 0,
                    limit: 50,
                    op: Some("free".to_string()),
                    txg: Some(23),
                    load_range_tree: false,
                    ..Default::default()
                },
                None,
                None,
            )
            .expect("filtered metaslab 0 spacemap should load");
        assert_eq!(sm0_txg23_free.filtered_total, "6");
        assert_eq!(sm0_txg23_free.entries.len(), 6);
        assert!(!sm0_txg23_free.has_more);
        assert!(
            sm0_txg23_free
                .entries
                .iter()
                .all(|e| e.op == "free" && e.txg == "23")
        );
        assert_eq!(sm0_txg23_free.entries[0].offset_hex, "0x1400");
        assert_eq!(sm0_txg23_free.entries[0].length_hex, "0x1a00");

        // 20. Pool Log Space Maps & Paginated Log Entries (`zdb -m` / `zdb -mmmm`)
        let log_sms = manager
            .get_log_spacemaps("test-pool".to_string(), None, None)
            .expect("get_log_spacemaps should succeed");
        assert!(log_sms.feature_active);
        assert_eq!(log_sms.log_spacemaps.len(), 1);
        assert_eq!(log_sms.total_entries, "51");
        assert_eq!(log_sms.valid_entries, "51");
        assert_eq!(log_sms.obsolete_entries, "0");
        assert_eq!(log_sms.log_spacemaps[0].sm_object, "1152");
        assert_eq!(log_sms.log_spacemaps[0].txg, "201");
        assert_eq!(log_sms.log_spacemaps[0].sm_length_hex, "0x390");
        assert_eq!(log_sms.log_spacemaps[0].sm_alloc_hex, "0xffffffffffffdc00");

        let log_entries = manager
            .get_log_spacemap_entries(
                "test-pool".to_string(),
                1152,
                SpacemapQueryParams {
                    offset: 0,
                    limit: 100,
                    ..Default::default()
                },
                None,
                None,
            )
            .expect("log spacemap 1152 entries should load");
        assert!(log_entries.consistent_with_summary);
        assert_eq!(log_entries.total_entries, "51");
        assert_eq!(log_entries.valid_entries.as_deref(), Some("51"));
        assert_eq!(log_entries.obsolete_entries.as_deref(), Some("0"));
        assert_eq!(log_entries.net_alloc_bytes, "-9216");
        assert_eq!(log_entries.entries.len(), 51);
        assert_eq!(log_entries.entries[0].op, "alloc");
        assert_eq!(log_entries.entries[0].offset_hex, "0x200ce00");
        assert_eq!(log_entries.entries[0].length_hex, "0x1000");
        assert_eq!(log_entries.entries[0].vdev_id.as_deref(), Some("0"));
        assert_eq!(log_entries.entries[0].metaslab_id.as_deref(), Some("2"));
        assert_eq!(log_entries.entries[0].is_obsolete, Some(false));

        // Filter log space map entries to metaslab 0 only
        let log_ms0 = manager
            .get_log_spacemap_entries(
                "test-pool".to_string(),
                1152,
                SpacemapQueryParams {
                    offset: 0,
                    limit: 100,
                    vdev_filter: Some(0),
                    ms_filter: Some(0),
                    only_valid: true,
                    ..Default::default()
                },
                None,
                None,
            )
            .expect("filtered log spacemap entries should load");
        assert!(!log_ms0.entries.is_empty());
        assert!(
            log_ms0
                .entries
                .iter()
                .all(|e| e.metaslab_id.as_deref() == Some("0") && e.is_obsolete == Some(false))
        );

        // Out-of-range vdev / metaslab return NotFound
        let bad_vdev = manager.get_vdev_metaslabs("test-pool".to_string(), 99, None, None);
        assert!(matches!(bad_vdev, Err(ZpoolError::NotFound { .. })));
        let bad_ms = manager.get_metaslab_spacemap(
            "test-pool".to_string(),
            0,
            999,
            SpacemapQueryParams::default(),
            None,
            None,
        );
        assert!(matches!(bad_ms, Err(ZpoolError::NotFound { .. })));

        // 21. Close session
        let closed = manager
            .close_pool("test-pool".to_string())
            .expect("close_pool should succeed");
        assert!(closed);
    }
}
