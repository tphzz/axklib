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

const CANDIDATE_TTL: Duration = Duration::from_secs(300);
const MAX_CANDIDATES: usize = 32;
pub(crate) const CONVERT_WITH_MOSS_WEBSITE_URL: &str =
    "https://www.mossgrabers.de/Software/ConvertWithMoss/ConvertWithMoss.html";

#[derive(Clone)]
enum CandidatePayload {
    Executable(PathBuf),
    StagingDirectory(PathBuf),
    ImportPaths(Vec<PathBuf>),
}

#[derive(Default)]
pub(crate) struct ConvertWithMossCandidateStore {
    values: HashMap<String, (CandidatePayload, Instant)>,
}

impl ConvertWithMossCandidateStore {
    fn insert(&mut self, id: String, payload: CandidatePayload) {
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

    fn peek_executable(&mut self, id: &str) -> Result<PathBuf, String> {
        self.prune();
        match self.values.get(id) {
            Some((CandidatePayload::Executable(path), _)) => Ok(path.clone()),
            _ => Err("executable selection expired; choose it again".to_owned()),
        }
    }

    fn peek_staging_directory(&mut self, id: &str) -> Result<PathBuf, String> {
        self.prune();
        match self.values.get(id) {
            Some((CandidatePayload::StagingDirectory(path), _)) => Ok(path.clone()),
            _ => Err("staging folder selection expired; choose it again".to_owned()),
        }
    }

    fn peek_import_paths(&mut self, id: &str) -> Result<Vec<PathBuf>, String> {
        self.prune();
        match self.values.get(id) {
            Some((CandidatePayload::ImportPaths(paths), _)) if !paths.is_empty() => {
                Ok(paths.clone())
            }
            _ => {
                Err("import source selection expired; choose the files or folder again".to_owned())
            }
        }
    }

    fn remove(&mut self, id: &str) {
        self.values.remove(id);
    }

    fn prune(&mut self) {
        self.values
            .retain(|_, (_, created)| created.elapsed() < CANDIDATE_TTL);
    }
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct LocalConvertWithMossPathCandidate {
    candidate_id: String,
    display_path: String,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct LocalConvertWithMossImportCandidate {
    candidate_id: String,
    display_name: String,
    entry_count: usize,
    is_directory: bool,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct CommitLocalConvertWithMossSettingsInput {
    revision: u64,
    mode: String,
    #[serde(default)]
    executable_candidate_id: Option<String>,
    #[serde(default)]
    executable_path: Option<String>,
    #[serde(default)]
    clear_executable: bool,
    #[serde(default)]
    staging_candidate_id: Option<String>,
    #[serde(default)]
    staging_directory: Option<String>,
    #[serde(default)]
    clear_staging: bool,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct StartLocalConvertWithMossImportInput {
    candidate_id: String,
    source_format: String,
    #[serde(default)]
    sample_output: Option<String>,
    #[serde(default)]
    library_name: Option<String>,
}

fn loopback_client() -> Result<Client, String> {
    Client::builder()
        .no_proxy()
        .connect_timeout(Duration::from_secs(5))
        .timeout(Duration::from_secs(60))
        .build()
        .map_err(|error| format!("initialize loopback HTTP client: {error}"))
}

fn is_loopback_host(url: &url::Url) -> bool {
    match url.host() {
        Some(url::Host::Domain(domain)) => domain.eq_ignore_ascii_case("localhost"),
        Some(url::Host::Ipv4(ip)) => ip.is_loopback(),
        Some(url::Host::Ipv6(ip)) => ip.is_loopback(),
        None => false,
    }
}

fn require_local_url(
    connection: &server_sidecar::FrontendConnection,
    path_suffix: &str,
) -> Result<url::Url, String> {
    if connection.mode != "local" {
        return Err(
            "local ConvertWithMoss selection is available only for the local server".to_owned(),
        );
    }
    let mut url = url::Url::parse(&connection.base_url)
        .map_err(|error| format!("parse local axklib-server URL: {error}"))?;
    if !is_loopback_host(&url) {
        return Err(
            "local ConvertWithMoss operations require a loopback axklib-server URL".to_owned(),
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

fn canonical_clean_path(path: PathBuf, label: &str) -> Result<PathBuf, String> {
    let canonical = path
        .canonicalize()
        .map_err(|error| format!("resolve {label}: {error}"))?;
    Ok(server_sidecar::strip_windows_verbatim_prefix(&canonical))
}

fn extract_server_error(status: u16, body: &str, fallback: &str) -> String {
    if let Ok(parsed) = serde_json::from_str::<Value>(body) {
        if let Some(message) = parsed
            .get("error")
            .and_then(|err| err.get("message"))
            .and_then(Value::as_str)
            .filter(|msg| !msg.trim().is_empty())
        {
            return message.to_owned();
        }
    }
    format!("{fallback} (HTTP {status})")
}

#[tauri::command]
pub(crate) async fn select_local_convert_with_moss_executable(
    app: AppHandle,
    window: WebviewWindow,
    initial_path: Option<String>,
    state: State<'_, Mutex<ConvertWithMossCandidateStore>>,
) -> Result<Option<LocalConvertWithMossPathCandidate>, String> {
    let start_dir = initial_dialog_directory(initial_path.as_deref());
    let selected = tauri::async_runtime::spawn_blocking(move || {
        let mut dialog = app
            .dialog()
            .file()
            .set_title("Choose ConvertWithMoss executable")
            .set_parent(&window);
        if let Some(dir) = start_dir {
            dialog = dialog.set_directory(dir);
        }
        #[cfg(target_os = "windows")]
        {
            dialog = dialog.add_filter("Executable", &["exe"]);
        }
        dialog.blocking_pick_file()
    })
    .await
    .map_err(|error| format!("open ConvertWithMoss executable picker: {error}"))?;

    let Some(selected) = selected else {
        return Ok(None);
    };
    let raw_path = selected
        .into_path()
        .map_err(|_| "selected item is not a local filesystem path".to_owned())?;
    let path = canonical_clean_path(raw_path, "ConvertWithMoss executable")?;
    let display_path = path.to_string_lossy().into_owned();
    let id = candidate_id()?;
    state
        .lock()
        .map_err(|_| "ConvertWithMoss selection state is unavailable".to_owned())?
        .insert(id.clone(), CandidatePayload::Executable(path));
    Ok(Some(LocalConvertWithMossPathCandidate {
        candidate_id: id,
        display_path,
    }))
}

#[tauri::command]
pub(crate) async fn select_local_convert_with_moss_staging_directory(
    app: AppHandle,
    window: WebviewWindow,
    initial_path: Option<String>,
    state: State<'_, Mutex<ConvertWithMossCandidateStore>>,
) -> Result<Option<LocalConvertWithMossPathCandidate>, String> {
    let start_dir = initial_dialog_directory(initial_path.as_deref());
    let selected = tauri::async_runtime::spawn_blocking(move || {
        let mut dialog = app
            .dialog()
            .file()
            .set_title("Choose ConvertWithMoss staging folder")
            .set_parent(&window);
        if let Some(dir) = start_dir {
            dialog = dialog.set_directory(dir);
        }
        dialog.blocking_pick_folder()
    })
    .await
    .map_err(|error| format!("open ConvertWithMoss staging folder picker: {error}"))?;

    let Some(selected) = selected else {
        return Ok(None);
    };
    let raw_path = selected
        .into_path()
        .map_err(|_| "selected folder is not a local filesystem path".to_owned())?;
    let path = canonical_clean_path(raw_path, "ConvertWithMoss staging folder")?;
    if !path.is_dir() {
        return Err("selected staging path is not a directory".to_owned());
    }
    let display_path = path.to_string_lossy().into_owned();
    let id = candidate_id()?;
    state
        .lock()
        .map_err(|_| "ConvertWithMoss selection state is unavailable".to_owned())?
        .insert(id.clone(), CandidatePayload::StagingDirectory(path));
    Ok(Some(LocalConvertWithMossPathCandidate {
        candidate_id: id,
        display_path,
    }))
}

#[tauri::command]
pub(crate) async fn commit_local_convert_with_moss_settings(
    input: CommitLocalConvertWithMossSettingsInput,
    candidates: State<'_, Mutex<ConvertWithMossCandidateStore>>,
    connections: State<'_, remote_settings::ServerConnectionState>,
) -> Result<Value, String> {
    let exec_cand_id = if input.clear_executable {
        None
    } else {
        input.executable_candidate_id
    };
    let stage_cand_id = if input.clear_staging {
        None
    } else {
        input.staging_candidate_id
    };

    let resolved_executable = if input.clear_executable {
        None
    } else if let Some(ref cand_id) = exec_cand_id {
        let path = candidates
            .lock()
            .map_err(|_| "ConvertWithMoss selection state is unavailable".to_owned())?
            .peek_executable(cand_id)?;
        Some(
            path.to_str()
                .ok_or_else(|| "selected executable path is not valid UTF-8".to_owned())?
                .to_owned(),
        )
    } else {
        input
            .executable_path
            .filter(|value| !value.trim().is_empty())
    };

    let resolved_staging = if input.clear_staging {
        None
    } else if let Some(ref cand_id) = stage_cand_id {
        let path = candidates
            .lock()
            .map_err(|_| "ConvertWithMoss selection state is unavailable".to_owned())?
            .peek_staging_directory(cand_id)?;
        Some(
            path.to_str()
                .ok_or_else(|| "selected staging folder path is not valid UTF-8".to_owned())?
                .to_owned(),
        )
    } else {
        input
            .staging_directory
            .filter(|value| !value.trim().is_empty())
    };

    let payload = serde_json::json!({
        "revision": input.revision,
        "mode": input.mode,
        "executablePath": resolved_executable,
        "stagingDirectory": resolved_staging,
    });
    let connections = connections.inner().clone();
    let result = tauri::async_runtime::spawn_blocking(move || {
        let connection = connections
            .connection()?
            .ok_or_else(|| "local axklib-server is unavailable".to_owned())?;
        let url = require_local_url(&connection, "/external-tools/convert-with-moss")?;
        let encoded = serde_json::to_vec(&payload)
            .map_err(|error| format!("encode ConvertWithMoss settings request: {error}"))?;
        let response = loopback_client()?
            .put(url)
            .bearer_auth(connection.bearer_token)
            .header("Content-Type", "application/json")
            .body(encoded)
            .send()
            .map_err(|error| format!("update ConvertWithMoss settings: {error}"))?;
        let status = response.status().as_u16();
        let body = response
            .text()
            .map_err(|error| format!("read ConvertWithMoss settings response: {error}"))?;
        if status != 200 {
            return Err(extract_server_error(
                status,
                &body,
                "failed to update ConvertWithMoss settings",
            ));
        }
        let parsed: Value = serde_json::from_str(&body)
            .map_err(|error| format!("parse ConvertWithMoss settings response: {error}"))?;
        parsed
            .get("data")
            .cloned()
            .ok_or_else(|| "ConvertWithMoss settings response is missing data".to_owned())
    })
    .await
    .map_err(|error| format!("update ConvertWithMoss settings worker failed: {error}"))??;

    // Remove candidates only after server accepts the update so retries keep selections intact.
    if let Ok(mut guard) = candidates.lock() {
        if let Some(id) = exec_cand_id {
            guard.remove(&id);
        }
        if let Some(id) = stage_cand_id {
            guard.remove(&id);
        }
    }
    Ok(result)
}

#[tauri::command]
pub(crate) async fn select_local_convert_with_moss_import_files(
    app: AppHandle,
    window: WebviewWindow,
    format_label: Option<String>,
    state: State<'_, Mutex<ConvertWithMossCandidateStore>>,
) -> Result<Option<LocalConvertWithMossImportCandidate>, String> {
    let label = format_label
        .as_deref()
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .unwrap_or("source");
    let title = format!("Choose {label} files to import");
    let selected = tauri::async_runtime::spawn_blocking(move || {
        app.dialog()
            .file()
            .set_title(title)
            .set_parent(&window)
            .blocking_pick_files()
    })
    .await
    .map_err(|error| format!("open import file picker: {error}"))?;

    let Some(selected) = selected else {
        return Ok(None);
    };
    if selected.is_empty() {
        return Ok(None);
    }

    let mut paths = Vec::with_capacity(selected.len());
    for item in selected {
        let raw = item
            .into_path()
            .map_err(|_| "selected item is not a local filesystem path".to_owned())?;
        let canonical = canonical_clean_path(raw, "selected import file")?;
        if !canonical.is_file() {
            return Err("selected import item is not a regular file".to_owned());
        }
        paths.push(canonical);
    }
    let entry_count = paths.len();
    let first_name = paths
        .first()
        .and_then(|p| p.file_name())
        .and_then(|n| n.to_str())
        .unwrap_or("Selected files")
        .to_owned();
    let display_name = if entry_count == 1 {
        first_name
    } else {
        format!("{first_name} (+{} more)", entry_count - 1)
    };
    let id = candidate_id()?;
    state
        .lock()
        .map_err(|_| "ConvertWithMoss selection state is unavailable".to_owned())?
        .insert(id.clone(), CandidatePayload::ImportPaths(paths));
    Ok(Some(LocalConvertWithMossImportCandidate {
        candidate_id: id,
        display_name,
        entry_count,
        is_directory: false,
    }))
}

#[tauri::command]
pub(crate) async fn select_local_convert_with_moss_import_folder(
    app: AppHandle,
    window: WebviewWindow,
    format_label: Option<String>,
    state: State<'_, Mutex<ConvertWithMossCandidateStore>>,
) -> Result<Option<LocalConvertWithMossImportCandidate>, String> {
    let label = format_label
        .as_deref()
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .unwrap_or("source");
    let title = format!("Choose {label} folder to import");
    let selected = tauri::async_runtime::spawn_blocking(move || {
        app.dialog()
            .file()
            .set_title(title)
            .set_parent(&window)
            .blocking_pick_folder()
    })
    .await
    .map_err(|error| format!("open import folder picker: {error}"))?;

    let Some(selected) = selected else {
        return Ok(None);
    };
    let raw = selected
        .into_path()
        .map_err(|_| "selected folder is not a local filesystem path".to_owned())?;
    let canonical = canonical_clean_path(raw, "selected import folder")?;
    if !canonical.is_dir() {
        return Err("selected import item is not a directory".to_owned());
    }
    let display_name = canonical
        .file_name()
        .and_then(|n| n.to_str())
        .filter(|n| !n.is_empty())
        .unwrap_or("Selected folder")
        .to_owned();
    let id = candidate_id()?;
    state
        .lock()
        .map_err(|_| "ConvertWithMoss selection state is unavailable".to_owned())?
        .insert(id.clone(), CandidatePayload::ImportPaths(vec![canonical]));
    Ok(Some(LocalConvertWithMossImportCandidate {
        candidate_id: id,
        display_name,
        entry_count: 1,
        is_directory: true,
    }))
}

#[tauri::command]
pub(crate) async fn start_local_convert_with_moss_import(
    input: StartLocalConvertWithMossImportInput,
    candidates: State<'_, Mutex<ConvertWithMossCandidateStore>>,
    connections: State<'_, remote_settings::ServerConnectionState>,
) -> Result<Value, String> {
    // Peek rather than remove so retries after a failed async job keep the retained source selection usable until TTL.
    let paths = candidates
        .lock()
        .map_err(|_| "ConvertWithMoss selection state is unavailable".to_owned())?
        .peek_import_paths(&input.candidate_id)?;
    let mut local_paths = Vec::with_capacity(paths.len());
    for path in paths {
        local_paths.push(
            path.to_str()
                .ok_or_else(|| "selected path is not valid UTF-8".to_owned())?
                .to_owned(),
        );
    }

    let mut payload = serde_json::json!({
        "sourceFormat": input.source_format,
        "source": {
            "kind": "LOCAL_HOST_PATHS",
            "localPaths": local_paths,
        },
    });
    if let Some(output) = input.sample_output.filter(|v| !v.trim().is_empty()) {
        payload["sampleOutput"] = Value::String(output);
    }
    if let Some(name) = input.library_name.filter(|v| !v.trim().is_empty()) {
        payload["libraryName"] = Value::String(name);
    }

    let connections = connections.inner().clone();
    tauri::async_runtime::spawn_blocking(move || {
        let connection = connections
            .connection()?
            .ok_or_else(|| "local axklib-server is unavailable".to_owned())?;
        let url = require_local_url(&connection, "/convert-with-moss/imports")?;
        let encoded = serde_json::to_vec(&payload)
            .map_err(|error| format!("encode ConvertWithMoss import request: {error}"))?;
        let response = loopback_client()?
            .post(url)
            .bearer_auth(connection.bearer_token)
            .header("Content-Type", "application/json")
            .body(encoded)
            .send()
            .map_err(|error| format!("start ConvertWithMoss import: {error}"))?;
        let status = response.status().as_u16();
        let body = response
            .text()
            .map_err(|error| format!("read ConvertWithMoss import response: {error}"))?;
        if status != 202 {
            return Err(extract_server_error(
                status,
                &body,
                "failed to start ConvertWithMoss import",
            ));
        }
        let parsed: Value = serde_json::from_str(&body)
            .map_err(|error| format!("parse ConvertWithMoss import response: {error}"))?;
        parsed
            .get("data")
            .cloned()
            .ok_or_else(|| "ConvertWithMoss import response is missing job data".to_owned())
    })
    .await
    .map_err(|error| format!("start ConvertWithMoss import worker failed: {error}"))?
}

#[tauri::command]
pub(crate) fn open_convert_with_moss_website() -> Result<(), String> {
    let mut command = {
        #[cfg(target_os = "windows")]
        {
            let rundll = std::env::var_os("SystemRoot")
                .map(|root| PathBuf::from(root).join("System32").join("rundll32.exe"))
                .filter(|path| path.is_file())
                .unwrap_or_else(|| PathBuf::from("rundll32.exe"));
            let mut cmd = Command::new(rundll);
            cmd.args(["url.dll,FileProtocolHandler", CONVERT_WITH_MOSS_WEBSITE_URL]);
            cmd
        }
        #[cfg(target_os = "macos")]
        {
            let mut cmd = Command::new("/usr/bin/open");
            cmd.arg(CONVERT_WITH_MOSS_WEBSITE_URL);
            cmd
        }
        #[cfg(not(any(target_os = "windows", target_os = "macos")))]
        {
            let mut cmd = Command::new("xdg-open");
            cmd.arg(CONVERT_WITH_MOSS_WEBSITE_URL);
            cmd
        }
    };
    let mut child = command
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|error| format!("open ConvertWithMoss website in browser: {error}"))?;
    let _ = std::thread::Builder::new()
        .name("cwm-url-reaper".to_owned())
        .spawn(move || {
            let _ = child.wait();
        });
    Ok(())
}

#[cfg(test)]
#[path = "local_convert_with_moss_tests.rs"]
mod tests;
