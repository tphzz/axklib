use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use reqwest::blocking::Client;
use serde::{Deserialize, Serialize};
use serde_json::Value;
use tauri::{AppHandle, State, WebviewWindow};
use tauri_plugin_dialog::DialogExt;

use crate::local_packages::candidate_id;
use crate::{remote_settings, server_sidecar};

const CANDIDATE_TTL: Duration = Duration::from_secs(900);
const REVEAL_TTL: Duration = Duration::from_secs(3600);
const MAX_CANDIDATES: usize = 32;

#[derive(Clone)]
pub(crate) enum DeviceImagePayload {
    BackupDestination(PathBuf),
    WriteSource(PathBuf),
    RevealFile(PathBuf),
}

#[derive(Default)]
pub(crate) struct DeviceImageCandidateStore {
    values: HashMap<String, (DeviceImagePayload, Instant)>,
}

impl DeviceImageCandidateStore {
    pub(crate) fn insert(&mut self, id: String, payload: DeviceImagePayload) {
        self.prune();
        while self.values.len() >= MAX_CANDIDATES {
            if let Some(oldest_key) = self
                .values
                .iter()
                .min_by_key(|(_, (_, created))| *created)
                .map(|(k, _)| k.clone())
            {
                self.values.remove(&oldest_key);
            } else {
                break;
            }
        }
        self.values.insert(id, (payload, Instant::now()));
    }

    pub(crate) fn peek_backup_destination(&mut self, id: &str) -> Result<PathBuf, String> {
        self.prune();
        match self.values.get(id) {
            Some((DeviceImagePayload::BackupDestination(path), _)) => Ok(path.clone()),
            _ => Err("backup destination selection expired; choose a destination again".to_owned()),
        }
    }

    pub(crate) fn peek_write_source(&mut self, id: &str) -> Result<PathBuf, String> {
        self.prune();
        match self.values.get(id) {
            Some((DeviceImagePayload::WriteSource(path), _)) => Ok(path.clone()),
            _ => Err("source image selection expired; choose the image file again".to_owned()),
        }
    }

    pub(crate) fn peek_reveal_file(&mut self, id: &str) -> Result<PathBuf, String> {
        self.prune();
        match self.values.get(id) {
            Some((DeviceImagePayload::RevealFile(path), _)) => Ok(path.clone()),
            _ => Err(
                "backup file location is no longer retained; open it in your file manager"
                    .to_owned(),
            ),
        }
    }

    pub(crate) fn prune(&mut self) {
        self.values.retain(|_, (payload, created)| {
            let ttl = match payload {
                DeviceImagePayload::RevealFile(_) => REVEAL_TTL,
                DeviceImagePayload::BackupDestination(_) | DeviceImagePayload::WriteSource(_) => {
                    CANDIDATE_TTL
                }
            };
            created.elapsed() < ttl
        });
    }
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct LocalDeviceBackupDestinationCandidate {
    candidate_id: String,
    display_path: String,
    file_name: String,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct LocalDeviceWriteSourceCandidate {
    candidate_id: String,
    display_path: String,
    display_name: String,
    size_bytes: u64,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct StartLocalDeviceBackupInput {
    candidate_id: String,
    session_id: String,
    target_id: String,
    scope: String,
    #[serde(default = "default_true")]
    compute_sha256: bool,
    #[serde(default = "default_true")]
    overwrite: bool,
    idempotency_key: String,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct StartLocalDeviceBackupOutput {
    job: Value,
    reveal_token: String,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct InspectLocalDeviceWriteInput {
    candidate_id: String,
    session_id: String,
    target_id: String,
}

fn default_true() -> bool {
    true
}

fn loopback_client() -> Result<Client, String> {
    Client::builder()
        .no_proxy()
        .redirect(reqwest::redirect::Policy::none())
        .connect_timeout(Duration::from_secs(5))
        .timeout(Duration::from_secs(60))
        .build()
        .map_err(|error| format!("initialize loopback HTTP client: {error}"))
}

pub(crate) fn is_loopback_host(url: &url::Url) -> bool {
    match url.host() {
        Some(url::Host::Domain(domain)) => domain.eq_ignore_ascii_case("localhost"),
        Some(url::Host::Ipv4(ip)) => ip.is_loopback(),
        Some(url::Host::Ipv6(ip)) => ip.is_loopback(),
        None => false,
    }
}

pub(crate) fn require_local_url(
    connection: &server_sidecar::FrontendConnection,
    path_suffix: &str,
) -> Result<url::Url, String> {
    if connection.mode != "local" {
        return Err(
            "local physical device imaging is available only for the local server".to_owned(),
        );
    }
    let mut url = url::Url::parse(&connection.base_url)
        .map_err(|error| format!("parse local axklib-server URL: {error}"))?;
    if !is_loopback_host(&url) {
        return Err(
            "local physical device imaging requires a loopback axklib-server URL".to_owned(),
        );
    }
    url.set_path(&format!("/api/v1{path_suffix}"));
    url.set_query(None);
    url.set_fragment(None);
    Ok(url)
}

fn initial_dialog_directory(initial_path: Option<&str>) -> Option<PathBuf> {
    let raw = initial_path?.trim();
    if raw.is_empty() {
        return None;
    }
    let candidate = Path::new(raw);
    if candidate.is_dir() {
        return Some(candidate.to_path_buf());
    }
    let parent = candidate.parent()?;
    if parent.is_dir() {
        return Some(parent.to_path_buf());
    }
    None
}

pub(crate) fn canonical_destination_path(raw: PathBuf) -> Result<PathBuf, String> {
    let file_name = raw
        .file_name()
        .ok_or_else(|| "selected backup destination requires a file name".to_owned())?
        .to_os_string();
    let parent = raw
        .parent()
        .ok_or_else(|| "selected backup destination requires a parent directory".to_owned())?;
    let canonical_parent = parent
        .canonicalize()
        .map_err(|error| format!("resolve backup destination folder: {error}"))?;
    if !canonical_parent.is_dir() {
        return Err("selected backup destination folder is not a directory".to_owned());
    }
    let clean_parent = server_sidecar::strip_windows_verbatim_prefix(&canonical_parent);
    let target = clean_parent.join(file_name);
    if let Ok(meta) = std::fs::symlink_metadata(&target) {
        if meta.file_type().is_symlink() {
            return Err("selected backup destination must not be a symbolic link".to_owned());
        }
        if !meta.file_type().is_file() {
            return Err("selected backup destination must be a regular file path".to_owned());
        }
    }
    Ok(target)
}

fn canonical_existing_file(raw: PathBuf) -> Result<PathBuf, String> {
    let canonical = raw
        .canonicalize()
        .map_err(|error| format!("resolve source image file: {error}"))?;
    if !canonical.is_file() {
        return Err("selected source image is not a regular file".to_owned());
    }
    Ok(server_sidecar::strip_windows_verbatim_prefix(&canonical))
}

fn extract_server_error(status: u16, body: &str, fallback: &str) -> String {
    if let Ok(parsed) = serde_json::from_str::<Value>(body)
        && let Some(message) = parsed
            .get("error")
            .and_then(|err| err.get("message"))
            .and_then(Value::as_str)
            .filter(|msg| !msg.trim().is_empty())
    {
        return message.to_owned();
    }
    format!("{fallback} (HTTP {status})")
}

#[tauri::command]
pub(crate) async fn select_local_device_backup_destination(
    app: AppHandle,
    window: WebviewWindow,
    suggested_name: Option<String>,
    scope: Option<String>,
    initial_path: Option<String>,
    state: State<'_, Mutex<DeviceImageCandidateStore>>,
) -> Result<Option<LocalDeviceBackupDestinationCandidate>, String> {
    let start_dir = initial_dialog_directory(initial_path.as_deref());
    let is_raw = scope.as_deref() == Some("FULL_RAW");
    let default_name = suggested_name
        .as_deref()
        .map(str::trim)
        .filter(|name| !name.is_empty())
        .unwrap_or(if is_raw {
            "device-backup.img"
        } else {
            "device-backup.hds"
        })
        .to_owned();

    let selected = tauri::async_runtime::spawn_blocking(move || {
        let mut dialog = app
            .dialog()
            .file()
            .set_title("Save physical media image")
            .set_file_name(default_name)
            .set_parent(&window);
        if let Some(dir) = start_dir {
            dialog = dialog.set_directory(dir);
        }
        if is_raw {
            dialog = dialog
                .add_filter("Raw disk image", &["img", "hds", "hda", "bin"])
                .add_filter("Yamaha A-Series disk image", &["hds", "hda"]);
        } else {
            dialog = dialog
                .add_filter("Yamaha A-Series disk image", &["hds", "hda"])
                .add_filter("Raw disk image", &["img", "bin"]);
        }
        dialog.blocking_save_file()
    })
    .await
    .map_err(|error| format!("open backup destination picker: {error}"))?;

    let Some(selected) = selected else {
        return Ok(None);
    };
    let raw_path = selected
        .into_path()
        .map_err(|_| "selected destination is not a local filesystem path".to_owned())?;
    let path = canonical_destination_path(raw_path)?;
    let display_path = path.to_string_lossy().into_owned();
    let file_name = path
        .file_name()
        .and_then(|n| n.to_str())
        .unwrap_or("backup.hds")
        .to_owned();
    let id = candidate_id()?;
    state
        .lock()
        .map_err(|_| "device imaging selection state is unavailable".to_owned())?
        .insert(id.clone(), DeviceImagePayload::BackupDestination(path));
    Ok(Some(LocalDeviceBackupDestinationCandidate {
        candidate_id: id,
        display_path,
        file_name,
    }))
}

#[tauri::command]
pub(crate) async fn select_local_device_write_source(
    app: AppHandle,
    window: WebviewWindow,
    initial_path: Option<String>,
    state: State<'_, Mutex<DeviceImageCandidateStore>>,
) -> Result<Option<LocalDeviceWriteSourceCandidate>, String> {
    let start_dir = initial_dialog_directory(initial_path.as_deref());
    let selected = tauri::async_runtime::spawn_blocking(move || {
        let mut dialog = app
            .dialog()
            .file()
            .set_title("Choose disk image to write")
            .set_parent(&window)
            .add_filter("Disk images", &["hds", "hda", "img", "bin"]);
        if let Some(dir) = start_dir {
            dialog = dialog.set_directory(dir);
        }
        dialog.blocking_pick_file()
    })
    .await
    .map_err(|error| format!("open source image picker: {error}"))?;

    let Some(selected) = selected else {
        return Ok(None);
    };
    let raw_path = selected
        .into_path()
        .map_err(|_| "selected item is not a local filesystem path".to_owned())?;
    let path = canonical_existing_file(raw_path)?;
    let size_bytes = std::fs::metadata(&path)
        .map_err(|error| format!("inspect source image metadata: {error}"))?
        .len();
    let display_path = path.to_string_lossy().into_owned();
    let display_name = path
        .file_name()
        .and_then(|n| n.to_str())
        .unwrap_or("image.hds")
        .to_owned();
    let id = candidate_id()?;
    state
        .lock()
        .map_err(|_| "device imaging selection state is unavailable".to_owned())?
        .insert(id.clone(), DeviceImagePayload::WriteSource(path));
    Ok(Some(LocalDeviceWriteSourceCandidate {
        candidate_id: id,
        display_path,
        display_name,
        size_bytes,
    }))
}

#[tauri::command]
pub(crate) async fn start_local_device_backup(
    input: StartLocalDeviceBackupInput,
    candidates: State<'_, Mutex<DeviceImageCandidateStore>>,
    connections: State<'_, remote_settings::ServerConnectionState>,
) -> Result<StartLocalDeviceBackupOutput, String> {
    let dest_path = candidates
        .lock()
        .map_err(|_| "device imaging selection state is unavailable".to_owned())?
        .peek_backup_destination(&input.candidate_id)?;
    let path_str = dest_path
        .to_str()
        .ok_or_else(|| "selected backup path is not valid UTF-8".to_owned())?
        .to_owned();

    let payload = serde_json::json!({
        "sessionId": input.session_id,
        "targetId": input.target_id,
        "scope": input.scope,
        "overwrite": input.overwrite,
        "computeSha256": input.compute_sha256,
        "destination": {
            "kind": "LOCAL_HOST_PATH",
            "path": path_str,
        },
    });
    let idempotency_key = input.idempotency_key;
    let connections = connections.inner().clone();
    let job = tauri::async_runtime::spawn_blocking(move || {
        let connection = connections
            .connection()?
            .ok_or_else(|| "local axklib-server is unavailable".to_owned())?;
        let url = require_local_url(&connection, "/device-backups")?;
        let encoded = serde_json::to_vec(&payload)
            .map_err(|error| format!("encode device backup request: {error}"))?;
        let response = loopback_client()?
            .post(url)
            .bearer_auth(connection.bearer_token)
            .header("Content-Type", "application/json")
            .header("Idempotency-Key", idempotency_key)
            .body(encoded)
            .send()
            .map_err(|error| format!("start device backup: {error}"))?;
        let status = response.status().as_u16();
        let body = response
            .text()
            .map_err(|error| format!("read device backup response: {error}"))?;
        if status != 202 {
            return Err(extract_server_error(
                status,
                &body,
                "failed to start device backup",
            ));
        }
        let parsed: Value = serde_json::from_str(&body)
            .map_err(|error| format!("parse device backup response: {error}"))?;
        parsed
            .get("data")
            .cloned()
            .ok_or_else(|| "device backup response is missing job data".to_owned())
    })
    .await
    .map_err(|error| format!("start device backup worker failed: {error}"))??;

    let reveal_token = candidate_id()?;
    candidates
        .lock()
        .map_err(|_| "device imaging selection state is unavailable".to_owned())?
        .insert(
            reveal_token.clone(),
            DeviceImagePayload::RevealFile(dest_path),
        );

    Ok(StartLocalDeviceBackupOutput { job, reveal_token })
}

#[tauri::command]
pub(crate) async fn inspect_local_device_write(
    input: InspectLocalDeviceWriteInput,
    candidates: State<'_, Mutex<DeviceImageCandidateStore>>,
    connections: State<'_, remote_settings::ServerConnectionState>,
) -> Result<Value, String> {
    let src_path = candidates
        .lock()
        .map_err(|_| "device imaging selection state is unavailable".to_owned())?
        .peek_write_source(&input.candidate_id)?;
    let path_str = src_path
        .to_str()
        .ok_or_else(|| "selected source image path is not valid UTF-8".to_owned())?
        .to_owned();

    let payload = serde_json::json!({
        "sessionId": input.session_id,
        "targetId": input.target_id,
        "source": {
            "kind": "LOCAL_HOST_PATH",
            "path": path_str,
        },
    });
    let connections = connections.inner().clone();
    tauri::async_runtime::spawn_blocking(move || {
        let connection = connections
            .connection()?
            .ok_or_else(|| "local axklib-server is unavailable".to_owned())?;
        let url = require_local_url(&connection, "/device-image-write-inspections")?;
        let encoded = serde_json::to_vec(&payload)
            .map_err(|error| format!("encode device write inspection request: {error}"))?;
        let response = loopback_client()?
            .post(url)
            .bearer_auth(connection.bearer_token)
            .header("Content-Type", "application/json")
            .body(encoded)
            .send()
            .map_err(|error| format!("start device write inspection: {error}"))?;
        let status = response.status().as_u16();
        let body = response
            .text()
            .map_err(|error| format!("read device write inspection response: {error}"))?;
        if status != 202 {
            return Err(extract_server_error(
                status,
                &body,
                "failed to start device write inspection",
            ));
        }
        let parsed: Value = serde_json::from_str(&body)
            .map_err(|error| format!("parse device write inspection response: {error}"))?;
        parsed
            .get("data")
            .cloned()
            .ok_or_else(|| "device write inspection response is missing job data".to_owned())
    })
    .await
    .map_err(|error| format!("device write inspection worker failed: {error}"))?
}

#[tauri::command]
pub(crate) fn reveal_local_device_backup_file(
    reveal_token: String,
    candidates: State<'_, Mutex<DeviceImageCandidateStore>>,
) -> Result<(), String> {
    let target = candidates
        .lock()
        .map_err(|_| "device imaging selection state is unavailable".to_owned())?
        .peek_reveal_file(&reveal_token)?;
    if !target.exists() {
        return Err("backup file no longer exists at its saved location".to_owned());
    }
    let mut command = {
        #[cfg(target_os = "windows")]
        {
            use std::os::windows::process::CommandExt;
            let raw = target
                .to_str()
                .ok_or_else(|| "backup path is not valid UTF-8".to_owned())?;
            if raw.contains('"') {
                return Err("backup path cannot be passed safely to Explorer".to_owned());
            }
            let mut cmd = Command::new("explorer.exe");
            cmd.raw_arg(format!("/select,\"{raw}\""));
            cmd
        }
        #[cfg(target_os = "macos")]
        {
            let mut cmd = Command::new("/usr/bin/open");
            cmd.arg("-R").arg(&target);
            cmd
        }
        #[cfg(not(any(target_os = "windows", target_os = "macos")))]
        {
            let parent = target.parent().unwrap_or(target.as_path());
            let mut cmd = Command::new("xdg-open");
            cmd.arg(parent);
            cmd
        }
    };
    let mut child = command
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|error| format!("reveal backup file in file manager: {error}"))?;
    let _ = std::thread::Builder::new()
        .name("device-backup-reveal-reaper".to_owned())
        .spawn(move || {
            let _ = child.wait();
        });
    Ok(())
}

#[cfg(test)]
#[path = "local_device_imaging_tests.rs"]
mod tests;
