use std::path::PathBuf;

use super::{
    DeviceImageCandidateStore, DeviceImagePayload, canonical_destination_path, is_loopback_host,
    require_local_url,
};
use crate::server_sidecar::FrontendConnection;

fn test_connection(mode: &str, base_url: &str) -> FrontendConnection {
    FrontendConnection {
        mode: mode.to_owned(),
        base_url: base_url.to_owned(),
        bearer_token: "test-token".to_owned(),
    }
}

#[test]
fn loopback_guard_rejects_remote_and_non_loopback_urls() {
    assert!(is_loopback_host(
        &url::Url::parse("http://127.0.0.1:41234").unwrap()
    ));
    assert!(is_loopback_host(
        &url::Url::parse("http://localhost:41234").unwrap()
    ));
    assert!(is_loopback_host(
        &url::Url::parse("http://[::1]:41234").unwrap()
    ));
    assert!(!is_loopback_host(
        &url::Url::parse("https://example.com:41234").unwrap()
    ));

    assert!(
        require_local_url(
            &test_connection("local", "http://127.0.0.1:41234"),
            "/device-backups"
        )
        .is_ok()
    );
    assert!(
        require_local_url(
            &test_connection("remote", "http://127.0.0.1:41234"),
            "/device-backups"
        )
        .is_err()
    );
    assert!(
        require_local_url(
            &test_connection("local", "http://192.168.1.50:41234"),
            "/device-backups"
        )
        .is_err()
    );
}

#[test]
fn candidate_store_separates_backup_write_and_reveal_kinds() {
    let mut store = DeviceImageCandidateStore::default();
    store.insert(
        "dst".to_owned(),
        DeviceImagePayload::BackupDestination(PathBuf::from("/tmp/out.hds")),
    );
    store.insert(
        "src".to_owned(),
        DeviceImagePayload::WriteSource(PathBuf::from("/tmp/in.hds")),
    );
    store.insert(
        "rev".to_owned(),
        DeviceImagePayload::RevealFile(PathBuf::from("/tmp/out.hds")),
    );

    assert_eq!(
        store.peek_backup_destination("dst").unwrap(),
        PathBuf::from("/tmp/out.hds")
    );
    assert!(store.peek_write_source("dst").is_err());
    assert_eq!(
        store.peek_write_source("src").unwrap(),
        PathBuf::from("/tmp/in.hds")
    );
    assert!(store.peek_backup_destination("src").is_err());
    assert_eq!(
        store.peek_reveal_file("rev").unwrap(),
        PathBuf::from("/tmp/out.hds")
    );
    assert!(store.peek_reveal_file("dst").is_err());
}

#[test]
fn canonical_destination_resolves_parent_for_new_file() {
    let root = std::env::temp_dir().join(format!("axkdeck-device-img-test-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&root);
    std::fs::create_dir_all(&root).unwrap();
    let target = root.join("backup.hds");
    let resolved = canonical_destination_path(target).unwrap();
    assert_eq!(resolved.file_name().unwrap(), "backup.hds");
    assert!(resolved.parent().unwrap().is_dir());

    let subdir = root.join("existing-dir");
    std::fs::create_dir_all(&subdir).unwrap();
    assert!(canonical_destination_path(subdir).is_err());

    #[cfg(unix)]
    {
        let link = root.join("dangling.hds");
        std::os::unix::fs::symlink(root.join("nonexistent.hds"), &link).unwrap();
        assert!(canonical_destination_path(link).is_err());
    }
    let _ = std::fs::remove_dir_all(&root);
}
