pub mod error;
pub mod manager;
pub mod models;
mod runtime;

pub use error::ZpoolError;
pub use manager::{PoolManager, PoolManagerConfig};
pub use models::{
    BlkptrInfo, DiscoveredPool, DvaInfo, LabelInspection, PoolListResponse, PoolSummary,
    UberblockInfo, VdevLabelInfo, VdevNode, VdevTreeResponse,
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
    fn phase1_pool_vdev_and_label_inspection() {
        let dir = test_data_dir();
        let img = dir.join("simple-pool.zfs");
        assert!(img.is_file(), "expected {}", img.display());

        let manager = PoolManager::start(PoolManagerConfig {
            image_dirs: vec![dir.clone()],
            ..Default::default()
        })
        .expect("PoolManager should start");

        // 1. Discovery
        let list = manager.list_pools(None, None).expect("list_pools should succeed");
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

        // 6. Close session
        let closed = manager
            .close_pool("test-pool".to_string())
            .expect("close_pool should succeed");
        assert!(closed);
    }
}
