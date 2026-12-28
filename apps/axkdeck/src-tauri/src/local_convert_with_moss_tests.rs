use super::*;

#[test]
fn candidate_store_separates_kinds_and_preserves_candidates_for_retries() {
    let mut store = ConvertWithMossCandidateStore::default();
    store.insert(
        "exec-1".to_owned(),
        CandidatePayload::Executable(PathBuf::from("/opt/convertwithmoss/bin/ConvertWithMoss")),
    );
    store.insert(
        "stage-1".to_owned(),
        CandidatePayload::StagingDirectory(PathBuf::from("/tmp/cwm-stage")),
    );
    store.insert(
        "imp-1".to_owned(),
        CandidatePayload::ImportPaths(vec![PathBuf::from("/tmp/test.sfz")]),
    );

    assert!(store.peek_staging_directory("exec-1").is_err());

    assert_eq!(
        store.peek_staging_directory("stage-1").unwrap(),
        PathBuf::from("/tmp/cwm-stage")
    );
    // Second peek succeeds until explicit remove after server confirmation.
    assert_eq!(
        store.peek_staging_directory("stage-1").unwrap(),
        PathBuf::from("/tmp/cwm-stage")
    );
    store.remove("stage-1");
    assert!(store.peek_staging_directory("stage-1").is_err());

    assert_eq!(
        store.peek_import_paths("imp-1").unwrap(),
        vec![PathBuf::from("/tmp/test.sfz")]
    );
    assert_eq!(
        store.peek_import_paths("imp-1").unwrap(),
        vec![PathBuf::from("/tmp/test.sfz")]
    );
}

#[test]
fn serde_contracts_match_frontend_native_convert_with_moss_payloads() {
    let settings_json = r#"{
        "mode": "CUSTOM",
        "revision": 4,
        "executableCandidateId": "cand-exec",
        "executablePath": null,
        "clearExecutable": false,
        "stagingCandidateId": null,
        "stagingDirectory": "/var/tmp/stage",
        "clearStaging": false
    }"#;
    let settings: CommitLocalConvertWithMossSettingsInput =
        serde_json::from_str(settings_json).unwrap();
    assert_eq!(settings.revision, 4);
    assert_eq!(settings.mode, "CUSTOM");
    assert_eq!(
        settings.executable_candidate_id.as_deref(),
        Some("cand-exec")
    );
    assert_eq!(
        settings.staging_directory.as_deref(),
        Some("/var/tmp/stage")
    );
    assert!(!settings.clear_executable);
    assert!(!settings.clear_staging);

    let import_json = r#"{
        "candidateId": "cand-imp",
        "sourceFormat": "sf2",
        "sampleOutput": "EFFECT1",
        "libraryName": "Grand Piano"
    }"#;
    let import_input: StartLocalConvertWithMossImportInput =
        serde_json::from_str(import_json).unwrap();
    assert_eq!(import_input.candidate_id, "cand-imp");
    assert_eq!(import_input.source_format, "sf2");
    assert_eq!(import_input.sample_output.as_deref(), Some("EFFECT1"));
    assert_eq!(import_input.library_name.as_deref(), Some("Grand Piano"));

    let candidate = LocalConvertWithMossImportCandidate {
        candidate_id: "c1".to_owned(),
        display_name: "Pads".to_owned(),
        entry_count: 1,
        is_directory: true,
    };
    let encoded = serde_json::to_value(candidate).unwrap();
    assert_eq!(encoded["isDirectory"], Value::Bool(true));
    assert_eq!(encoded["entryCount"], Value::from(1));
}

#[test]
fn extract_server_error_reads_structured_message_and_falls_back() {
    let body =
        r#"{"error":{"code":"external_tool_unavailable","message":"ConvertWithMoss missing"}}"#;
    assert_eq!(
        extract_server_error(503, body, "fallback"),
        "ConvertWithMoss missing"
    );
    assert_eq!(
        extract_server_error(500, "not-json", "fallback"),
        "fallback (HTTP 500)"
    );
}

#[test]
fn require_local_url_rejects_remote_and_non_loopback_connections() {
    let remote = server_sidecar::FrontendConnection {
        base_url: "https://sampler.lan/api/v1".to_owned(),
        bearer_token: "token".to_owned(),
        mode: "remote".to_owned(),
    };
    assert!(require_local_url(&remote, "/external-tools/convert-with-moss").is_err());

    let spoofed = server_sidecar::FrontendConnection {
        base_url: "http://192.168.1.50:7331/api/v1".to_owned(),
        bearer_token: "token".to_owned(),
        mode: "local".to_owned(),
    };
    assert!(require_local_url(&spoofed, "/external-tools/convert-with-moss").is_err());

    let local = server_sidecar::FrontendConnection {
        base_url: "http://127.0.0.1:7331/api/v1".to_owned(),
        bearer_token: "token".to_owned(),
        mode: "local".to_owned(),
    };
    let url = require_local_url(&local, "/convert-with-moss/imports").unwrap();
    assert_eq!(
        url.as_str(),
        "http://127.0.0.1:7331/api/v1/convert-with-moss/imports"
    );
}
