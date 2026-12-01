pub mod error;
pub mod manager;
pub mod models;
mod runtime;

pub use error::ZpoolError;
pub use manager::{PoolManager, PoolManagerConfig};
pub use models::{
    parse_object_id, BlkptrInfo, BookmarkInfo, CloneRef, DatasetInfo, DiscoveredPool, DnodeDetail,
    DnodeSummary, DslDatasetBonus, DslDirBonus, DslDirNode, DvaInfo, LabelInspection, MosSummary,
    ObjectDetailResponse, ObjectListResponse, ObjsetSummary, PathResolveResponse, PathStep,
    PoolDatasetsResponse, PoolFeatureInfo, PoolListResponse, PoolSummary, UberblockInfo,
    UsedBreakdown, VdevLabelInfo, VdevNode, VdevTreeResponse,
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
        assert!(summary
            .features_for_read
            .contains(&"com.delphix:embedded_data".to_string()));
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
            cursor = page.next_cursor.as_deref().map(|s| s.parse::<u64>().unwrap());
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
        assert!(fat_dir
            .object
            .summary
            .flag_names
            .contains(&"USED_BYTES".to_string()));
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

        let invalid_mos_resolve = manager.resolve_path(
            "test-pool".to_string(),
            0,
            "/".to_string(),
            None,
            None,
        );
        assert!(matches!(
            invalid_mos_resolve,
            Err(ZpoolError::InvalidInput(_))
        ));

        // 11. Close session
        let closed = manager
            .close_pool("test-pool".to_string())
            .expect("close_pool should succeed");
        assert!(closed);
    }
}
