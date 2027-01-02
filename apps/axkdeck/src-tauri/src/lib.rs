mod a_series_preferences;
mod allocation_inspector;
mod desktop_preferences;
mod diagnostic_capture;
mod diagnostic_format;
mod diagnostic_level;
mod diagnostic_logs;
mod directory_tar;
#[cfg(test)]
mod directory_tar_tests;
mod editor_exit;
mod file_manager_reveal;
mod file_publication;
mod local_convert_with_moss;
mod local_device_imaging;
mod local_directory_exports;
mod local_packages;
mod local_workspaces;
mod lower_zone;
mod native_companions;
mod native_directory;
mod native_drag;
mod native_drag_cache;
#[cfg(test)]
mod native_drag_cache_tests;
mod native_drag_platform;
mod private_directory;
mod program_mapping;
mod remote_settings;
mod retained_download;
mod server_sidecar;
mod settings_paths;
mod startup_diagnostics;
mod webview_runtime;
mod window_policy;

use std::sync::Mutex;

use serde::Serialize;
use tauri::webview::PageLoadEvent;
use tauri::{AppHandle, Emitter, Manager, State, WebviewWindow};
use tauri_plugin_log::{RotationStrategy, Target, TargetKind};

use allocation_inspector::{open_allocation_inspector, save_allocation_map_json};
use desktop_preferences::{DesktopPreferencesStore, InterfaceScaleMode};
use file_manager_reveal::{ExportRevealStore, release_local_export_reveal, reveal_local_export};
use local_convert_with_moss::{
    ConvertWithMossCandidateStore, commit_local_convert_with_moss_settings,
    open_convert_with_moss_website, select_local_convert_with_moss_executable,
    select_local_convert_with_moss_import_files, select_local_convert_with_moss_import_folder,
    select_local_convert_with_moss_staging_directory, start_local_convert_with_moss_import,
};
use local_device_imaging::{
    DeviceImageCandidateStore, inspect_local_device_write, reveal_local_device_backup_file,
    select_local_device_backup_destination, select_local_device_write_source,
    start_local_device_backup,
};
use local_directory_exports::{
    DirectorySaveCandidateStore, cancel_retained_directory_export, save_retained_directory_export,
    select_local_directory_export_destination,
};
use local_packages::{
    PackageSaveCandidateStore, save_retained_media, save_retained_package,
    select_local_media_destination, select_local_package, select_local_package_destination,
    select_local_packages,
};
use local_workspaces::{WorkspaceCandidateStore, commit_local_workspace, select_local_workspace};
use settings_paths::SettingsPaths;
use startup_diagnostics::{StartupDiagnostics, StartupMilestone, complete_startup};

const LOG_FILE_SIZE: u128 = 5 * 1024 * 1024;
const RETAINED_LOG_FILES: usize = 3;

#[derive(Clone, Debug, Serialize)]
#[serde(rename_all = "camelCase")]
struct DesktopBuildInfo {
    schema_version: u32,
    semantic_version: &'static str,
    project_version: &'static str,
    source_identity: &'static str,
    release_tag: &'static str,
    is_release: bool,
    webview_engine: &'static str,
    webview_version: Option<String>,
}

fn current_build_info() -> DesktopBuildInfo {
    DesktopBuildInfo {
        schema_version: 1,
        semantic_version: env!("AXKDECK_SEMANTIC_VERSION"),
        project_version: env!("AXKDECK_PROJECT_VERSION"),
        source_identity: env!("AXKDECK_SOURCE_IDENTITY"),
        release_tag: env!("AXKDECK_RELEASE_TAG"),
        is_release: env!("AXKDECK_IS_RELEASE") == "true",
        webview_engine: webview_runtime::ENGINE,
        webview_version: None,
    }
}

#[tauri::command]
fn desktop_interface_scale_mode(
    preferences: State<'_, Mutex<DesktopPreferencesStore>>,
) -> InterfaceScaleMode {
    preferences
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner)
        .interface_scale_mode()
}

#[tauri::command]
fn set_desktop_interface_scale_mode(
    app: AppHandle,
    mode: InterfaceScaleMode,
    preferences: State<'_, Mutex<DesktopPreferencesStore>>,
) -> Result<(), String> {
    preferences
        .lock()
        .map_err(|_| "axkdeck settings state is unavailable".to_owned())?
        .set_interface_scale_mode(mode)?;
    let _ = app.emit("interface-scale-changed", mode);
    Ok(())
}

fn parse_log_level(value: Option<&str>) -> log::LevelFilter {
    match value.map(str::trim).map(str::to_ascii_lowercase).as_deref() {
        Some("trace") => log::LevelFilter::Trace,
        Some("debug") => log::LevelFilter::Debug,
        Some("info") => log::LevelFilter::Info,
        Some("warn") => log::LevelFilter::Warn,
        Some("error") => log::LevelFilter::Error,
        Some("off") => log::LevelFilter::Off,
        None | Some(_) => log::LevelFilter::Warn,
    }
}

fn configured_log_level() -> log::LevelFilter {
    let value = std::env::var("AXKDECK_LOG_LEVEL").ok();
    let level = parse_log_level(value.as_deref());
    if value.as_deref().is_some_and(|value| {
        !matches!(
            value.trim().to_ascii_lowercase().as_str(),
            "trace" | "debug" | "info" | "warn" | "error" | "off"
        )
    }) {
        let message = r#"{"event":"invalid_console_level","source":"application","level":"warning","message":"invalid AXKDECK_LOG_LEVEL; using warn"}"#;
        eprintln!("{message}");
    }
    level
}

fn log_level_name(level: log::LevelFilter) -> &'static str {
    match level {
        log::LevelFilter::Off => "off",
        log::LevelFilter::Error => "error",
        log::LevelFilter::Warn => "warn",
        log::LevelFilter::Info => "info",
        log::LevelFilter::Debug => "debug",
        log::LevelFilter::Trace => "trace",
    }
}

#[cfg(test)]
mod tests {
    use std::path::{Path, PathBuf};

    use super::{current_build_info, parse_log_level};
    use crate::directory_tar::{ExportControl, checked_tar_path, extract_directory_tar};
    use crate::local_directory_exports::normalize_directory_destination;
    use crate::local_packages::{
        normalize_package_destination, package_picker_hint, supported_media_extension,
        supported_package_extension, valid_retained_content_path,
    };

    #[test]
    fn log_level_parser_accepts_supported_values_and_defaults_to_warn() {
        assert_eq!(parse_log_level(None), log::LevelFilter::Warn);
        assert_eq!(parse_log_level(Some(" INFO ")), log::LevelFilter::Info);
        assert_eq!(parse_log_level(Some(" DEBUG ")), log::LevelFilter::Debug);
        assert_eq!(parse_log_level(Some("trace")), log::LevelFilter::Trace);
        assert_eq!(parse_log_level(Some("warn")), log::LevelFilter::Warn);
        assert_eq!(parse_log_level(Some("error")), log::LevelFilter::Error);
        assert_eq!(parse_log_level(Some("off")), log::LevelFilter::Off);
        assert_eq!(parse_log_level(Some("verbose")), log::LevelFilter::Warn);
    }

    #[test]
    fn build_info_exposes_the_native_build_identity() {
        let build = current_build_info();
        assert_eq!(build.schema_version, 1);
        assert!(!build.semantic_version.is_empty());
        assert!(!build.project_version.is_empty());
        assert!(!build.source_identity.is_empty());
        assert_eq!(build.is_release, !build.release_tag.is_empty());
        assert!(!build.webview_engine.is_empty());
        assert!(build.webview_version.is_none());
    }

    #[test]
    fn package_destination_requires_the_requested_package_extension() {
        assert_eq!(
            normalize_package_destination(PathBuf::from("Volume"), "axkvol").unwrap(),
            Path::new("Volume.axkvol")
        );
        assert_eq!(
            normalize_package_destination(PathBuf::from("Sample"), "axksbnk").unwrap(),
            Path::new("Sample.axksbnk")
        );
        assert_eq!(
            normalize_package_destination(PathBuf::from("Selection.axkpkg"), "axkpkg").unwrap(),
            Path::new("Selection.axkpkg")
        );
        assert!(normalize_package_destination(PathBuf::from("Volume.axkvol"), "axkpkg").is_err());
    }

    #[test]
    fn media_destination_accepts_iso_ima_and_multi_floppy_zip_artifacts() {
        assert_eq!(supported_media_extension("Partition.iso"), Some("iso"));
        assert_eq!(supported_media_extension("Volume.IMA"), Some("ima"));
        assert_eq!(supported_media_extension("Wave disk.IMG"), Some("img"));
        assert_eq!(supported_media_extension("Wave disk.img.exe"), None);
        assert_eq!(
            supported_media_extension("Volume floppies.zip"),
            Some("zip")
        );
        assert_eq!(supported_media_extension("Package.axkvol"), None);
        assert_eq!(supported_media_extension("No extension"), None);
    }

    #[test]
    fn package_picker_accepts_every_current_package_extension() {
        for extension in [
            "a3k", "axkvol", "axkprg", "axksbac", "axksbnk", "axksmpl", "axkseq", "axkpkg",
        ] {
            assert_eq!(
                supported_package_extension(&format!("Package.{extension}")),
                Some(extension)
            );
        }
        assert_eq!(
            supported_package_extension("Sequence.AXKSEQ"),
            Some("axkseq")
        );
        assert_eq!(supported_package_extension("Sequence.zip"), None);
        assert_eq!(supported_package_extension("Sequence"), None);
    }

    #[test]
    fn package_picker_hint_uses_only_an_existing_supported_file() {
        let root = std::env::temp_dir().join(format!(
            "axkdeck-package-picker-hint-{}",
            std::process::id()
        ));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir(&root).expect("create package picker test directory");
        let package = root.join("Imported.axkvol");
        std::fs::write(&package, b"package").expect("create package picker test file");
        let canonical_root = root.canonicalize().expect("canonical test directory");

        assert_eq!(
            package_picker_hint(package.to_str()),
            (
                Some(canonical_root.clone()),
                Some("Imported.axkvol".to_owned())
            )
        );
        assert_eq!(
            package_picker_hint(root.join("Removed.axkvol").to_str()),
            (Some(canonical_root.clone()), None)
        );

        let unsupported = root.join("Imported.zip");
        std::fs::write(&unsupported, b"archive").expect("create unsupported test file");
        assert_eq!(
            package_picker_hint(unsupported.to_str()),
            (Some(canonical_root), None)
        );
        assert_eq!(package_picker_hint(None), (None, None));

        std::fs::remove_dir_all(root).expect("remove package picker test directory");
    }

    #[test]
    fn retained_package_path_accepts_only_one_archive_identifier() {
        assert!(valid_retained_content_path(
            "/api/v1/download-archives/0123456789abcdef/content"
        ));
        assert!(!valid_retained_content_path(
            "/api/v1/download-archives/../system/version/content"
        ));
        assert!(!valid_retained_content_path(
            "/api/v1/download-archives/id/extra/content"
        ));
        assert!(!valid_retained_content_path(
            "/api/v1/download-archives/id/content?range=all"
        ));
    }

    fn tar_header(path: &str, size: usize) -> [u8; 512] {
        let mut header = [0_u8; 512];
        header[..path.len()].copy_from_slice(path.as_bytes());
        header[100..108].copy_from_slice(b"0000755\0");
        header[108..116].copy_from_slice(b"0000000\0");
        header[116..124].copy_from_slice(b"0000000\0");
        let size_field = format!("{size:011o}\0");
        header[124..136].copy_from_slice(size_field.as_bytes());
        header[136..148].copy_from_slice(b"00000000000\0");
        header[148..156].fill(b' ');
        header[156] = b'0';
        header[257..263].copy_from_slice(b"ustar\0");
        header[263..265].copy_from_slice(b"00");
        let checksum = header.iter().map(|byte| u64::from(*byte)).sum::<u64>();
        let checksum_field = format!("{checksum:06o}\0 ");
        header[148..156].copy_from_slice(checksum_field.as_bytes());
        header
    }

    #[test]
    fn directory_destination_must_be_new_but_uses_an_existing_parent() {
        let root = std::env::temp_dir().join(format!(
            "axkdeck-directory-destination-{}",
            std::process::id()
        ));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir(&root).expect("create test root");
        assert_eq!(
            normalize_directory_destination(root.join("Instrument"))
                .expect("normalize destination"),
            root.canonicalize()
                .expect("canonical root")
                .join("Instrument")
        );
        std::fs::create_dir(root.join("Existing")).expect("create existing destination");
        assert!(normalize_directory_destination(root.join("Existing")).is_err());
        std::fs::remove_dir_all(root).expect("remove test root");
    }

    #[test]
    fn directory_tar_extraction_rejects_traversal_and_publishes_a_new_folder() {
        let root = std::env::temp_dir().join(format!(
            "axkdeck-directory-extraction-{}",
            std::process::id()
        ));
        let _ = std::fs::remove_dir_all(&root);
        std::fs::create_dir(&root).expect("create test root");
        let archive_path = root.join("export.tar");
        let mut archive = std::fs::OpenOptions::new()
            .create_new(true)
            .read(true)
            .write(true)
            .open(&archive_path)
            .expect("create test archive");
        let header = tar_header("Instrument.sfz", 9);
        std::io::Write::write_all(&mut archive, &header).expect("write header");
        std::io::Write::write_all(&mut archive, b"<region>\n").expect("write payload");
        std::io::Write::write_all(&mut archive, &[0_u8; 503]).expect("write padding");
        std::io::Write::write_all(&mut archive, &[0_u8; 1024]).expect("write end blocks");
        extract_directory_tar(
            &mut archive,
            &root.join("Instrument"),
            &ExportControl::default(),
        )
        .expect("extract directory archive");
        assert_eq!(
            std::fs::read_to_string(root.join("Instrument/Instrument.sfz"))
                .expect("read extracted SFZ"),
            "<region>\n"
        );

        let unsafe_header = tar_header("../escape.sfz", 0);
        assert!(checked_tar_path(&unsafe_header).is_err());
        assert!(!root.join("escape.sfz").exists());
        std::fs::remove_dir_all(root).expect("remove test root");
    }
}

#[tauri::command]
fn open_developer_tools(window: WebviewWindow) -> Result<(), String> {
    #[cfg(debug_assertions)]
    {
        window.open_devtools();
        Ok(())
    }
    #[cfg(not(debug_assertions))]
    {
        let _ = window;
        Err("developer tools are available only in development builds".to_owned())
    }
}

#[tauri::command]
async fn desktop_build_info(window: WebviewWindow) -> DesktopBuildInfo {
    let mut build = current_build_info();
    build.webview_version = webview_runtime::version(&window).await;
    build
}

#[tauri::command]
async fn server_connection(
    state: State<'_, remote_settings::ServerConnectionState>,
) -> Result<Option<server_sidecar::FrontendConnection>, String> {
    let state = state.inner().clone();
    tauri::async_runtime::spawn_blocking(move || state.connection())
        .await
        .map_err(|error| format!("wait for server connection: {error}"))?
}

#[tauri::command]
async fn remote_server_settings(
    state: State<'_, remote_settings::ServerConnectionState>,
) -> Result<remote_settings::RemoteServerSettingsView, String> {
    let state = state.inner().clone();
    tauri::async_runtime::spawn_blocking(move || state.settings())
        .await
        .map_err(|error| format!("wait for server settings: {error}"))
}

#[tauri::command]
fn validate_remote_server_settings(
    settings: remote_settings::RemoteServerSettingsInput,
) -> Result<server_sidecar::FrontendConnection, String> {
    remote_settings::validate_remote_connection(settings)
}

#[tauri::command]
async fn configure_remote_server(
    settings: remote_settings::RemoteServerSettingsInput,
    state: State<'_, remote_settings::ServerConnectionState>,
) -> Result<remote_settings::RemoteServerSettingsView, String> {
    let state = state.inner().clone();
    tauri::async_runtime::spawn_blocking(move || state.configure_remote(settings))
        .await
        .map_err(|error| format!("configure remote server worker failed: {error}"))?
}

#[tauri::command]
async fn use_local_server(
    state: State<'_, remote_settings::ServerConnectionState>,
) -> Result<remote_settings::RemoteServerSettingsView, String> {
    let state = state.inner().clone();
    tauri::async_runtime::spawn_blocking(move || state.use_local())
        .await
        .map_err(|error| format!("start local server worker failed: {error}"))?
}

#[cfg(target_os = "linux")]
fn configure_linux_webkit() {
    let dmabuf_requested = std::env::var("AXKDECK_ENABLE_DMABUF").is_ok_and(|value| {
        matches!(
            value.trim().to_ascii_lowercase().as_str(),
            "1" | "true" | "yes"
        )
    });

    if !dmabuf_requested {
        // SAFETY: This runs before Tauri, WebKitGTK, or application workers.
        unsafe {
            std::env::set_var("WEBKIT_DISABLE_DMABUF_RENDERER", "1");
        }
    }
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    let startup = StartupDiagnostics::new();
    startup.record(StartupMilestone::NativeEntry);
    #[cfg(target_os = "linux")]
    configure_linux_webkit();
    startup.record(StartupMilestone::PlatformConfigurationCompleted);
    let log_level = configured_log_level();
    let log_targets = vec![
        Target::new(TargetKind::LogDir {
            file_name: Some("axkdeck".to_owned()),
        })
        .filter(|metadata| diagnostic_capture::retained_enabled(metadata.level())),
        Target::new(TargetKind::Stdout).filter(move |metadata| metadata.level() <= log_level),
    ];
    startup.record(StartupMilestone::LogPluginBuildStarted);
    let log_plugin = tauri_plugin_log::Builder::new()
        .targets(log_targets)
        .level(log::LevelFilter::Trace)
        .filter(move |metadata| {
            metadata.level() <= std::cmp::max(log_level, diagnostic_capture::retained_filter())
        })
        .max_file_size(LOG_FILE_SIZE)
        .rotation_strategy(RotationStrategy::KeepSome(RETAINED_LOG_FILES))
        .build();
    startup.record(StartupMilestone::LogPluginBuildCompleted);

    let setup_startup = startup.clone();
    let page_load_startup = startup.clone();
    let builder = tauri::Builder::default()
        .plugin(log_plugin)
        .plugin(tauri_plugin_dialog::init())
        .plugin(tauri_plugin_fs::init())
        .manage(Mutex::new(WorkspaceCandidateStore::default()))
        .manage(Mutex::new(ConvertWithMossCandidateStore::default()))
        .manage(Mutex::new(DeviceImageCandidateStore::default()))
        .manage(Mutex::new(PackageSaveCandidateStore::default()))
        .manage(Mutex::new(DirectorySaveCandidateStore::default()))
        .manage(Mutex::new(ExportRevealStore::default()))
        .manage(native_drag::state())
        .manage(native_companions::CompanionScan::default())
        .manage(editor_exit::EditorExitGuard::default())
        .manage(lower_zone::LowerZoneState::default())
        .manage(startup.clone())
        .manage(diagnostic_capture::CaptureRuntime::default())
        .setup(move |app| {
            setup_startup.enable_logging();
            setup_startup.record(StartupMilestone::TauriSetupStarted);
            let log_directory = app
                .path()
                .app_log_dir()
                .map_err(|error| format!("resolve application log directory: {error}"))?;
            app.manage(diagnostic_logs::LogState::new(log_directory.clone()));
            let application_data_directory = app
                .path()
                .app_local_data_dir()
                .map_err(|error| format!("resolve application state directory: {error}"))?;
            let app_config_directory = app
                .path()
                .app_config_dir()
                .map_err(|error| format!("resolve application config directory: {error}"))?;
            let settings_paths = SettingsPaths::from_app_config_directory(&app_config_directory);
            setup_startup.record(StartupMilestone::PathsResolved);
            let settings_path = settings_paths.axkdeck_settings;
            setup_startup.record(StartupMilestone::PreferencesLoadStarted);
            let preferences = DesktopPreferencesStore::load(settings_path.clone()).unwrap_or_else(|error| {
                log::warn!("axkdeck settings are unavailable; the settings file will remain unchanged: {error}");
                DesktopPreferencesStore::unavailable(settings_path, error)
            });
            setup_startup.record(StartupMilestone::PreferencesLoadCompleted);
            app.manage(Mutex::new(preferences));
            let state_directory = application_data_directory.join("server-state");
            let connections = remote_settings::ServerConnectionState::pending();
            connections.initialize_in_background(
                log_directory,
                state_directory,
                settings_paths.sidecar_workspace_store,
                setup_startup.clone(),
            );
            app.manage(connections);
            app.state::<diagnostic_capture::CaptureRuntime>().start(app.handle().clone())?;
            let build = current_build_info();
            log::info!(
                "axkdeck desktop shell initialized: version={} source={}",
                build.semantic_version,
                build.source_identity
            );
            setup_startup.record(StartupMilestone::TauriSetupCompleted);
            Ok(())
        })
        .on_window_event(|window, event| {
            diagnostic_logs::window_event(window, event);
            lower_zone::window_event(window, event);
        })
        .on_page_load(move |webview, payload| {
            if webview.label() != "main" {
                return;
            }
            match payload.event() {
                PageLoadEvent::Started => {
                    page_load_startup.record(StartupMilestone::PageLoadStarted);
                }
                PageLoadEvent::Finished => {
                    page_load_startup.record(StartupMilestone::PageLoadFinished);
                }
            }
        })
        .invoke_handler(window_policy::restricted_handler(tauri::generate_handler![
            diagnostic_logs::open_diagnostic_logs,
            diagnostic_logs::read_diagnostic_logs,
            diagnostic_logs::clear_diagnostic_log_view,
            diagnostic_logs::save_diagnostic_logs,
            editor_exit::set_editor_exit_guard,
            editor_exit::approve_editor_exit,
            complete_startup,
            server_connection,
            remote_server_settings,
            validate_remote_server_settings,
            configure_remote_server,
            use_local_server,
            select_local_workspace,
            commit_local_workspace,
            select_local_convert_with_moss_executable,
            select_local_convert_with_moss_staging_directory,
            commit_local_convert_with_moss_settings,
            select_local_convert_with_moss_import_files,
            select_local_convert_with_moss_import_folder,
            start_local_convert_with_moss_import,
            open_convert_with_moss_website,
            select_local_device_backup_destination,
            select_local_device_write_source,
            start_local_device_backup,
            inspect_local_device_write,
            reveal_local_device_backup_file,
            select_local_package,
            select_local_packages,
            select_local_package_destination,
            save_retained_package,
            select_local_media_destination,
            save_retained_media,
            select_local_directory_export_destination,
            save_retained_directory_export,
            cancel_retained_directory_export,
            reveal_local_export,
            release_local_export_reveal,
            native_directory::read_native_drop_directory,
            native_companions::inspect_native_disk_source,
            native_companions::resolve_native_disk_companions,
            native_companions::cancel_native_companion_scan,
            native_companions::select_native_disk_sources,
            native_drag::reserve_native_files_drag,
            native_drag::prepare_native_files_drag,
            native_drag::cancel_native_files_drag,
            native_drag::start_native_files_drag,
            native_directory::native_drop_coordinates_are_logical,
            open_developer_tools,
            diagnostic_capture::diagnostic_log_level,
            diagnostic_capture::diagnostic_capture_state,
            diagnostic_capture::set_diagnostic_capture,
            desktop_build_info,
            desktop_interface_scale_mode,
            set_desktop_interface_scale_mode,
            a_series_preferences::desktop_preferred_a_series_generation,
            a_series_preferences::set_desktop_preferred_a_series_generation,
            open_allocation_inspector,
            program_mapping::open_mapping_editor,
            program_mapping::command_mapping_editor,
            program_mapping::publish_mapping_editor,
            lower_zone::open_lower_zone,
            lower_zone::close_lower_zone,
            lower_zone::focus_lower_zone,
            lower_zone::focus_main_window,
            lower_zone::publish_lower_zone,
            lower_zone::command_lower_zone,
            lower_zone::authorize_lower_zone_audition,
            lower_zone::read_lower_zone_audition_bytes,
            save_allocation_map_json
        ]));
    startup.record(StartupMilestone::TauriBuilderConfigured);
    builder
        .build(tauri::generate_context!())
        .expect("failed to build axkdeck")
        .run(|app, event| {
            if matches!(event, tauri::RunEvent::Exit) {
                app.state::<diagnostic_capture::CaptureRuntime>().stop();
            }
            editor_exit::handle_exit(app, event);
        });
}
