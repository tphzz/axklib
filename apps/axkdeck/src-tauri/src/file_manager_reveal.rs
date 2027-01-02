use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::Mutex;
use std::time::{Duration, Instant};

use serde::Serialize;
use tauri::State;

use crate::local_packages::candidate_id;

const REVEAL_TTL: Duration = Duration::from_secs(1800);
const MAX_REVEAL_ENTRIES: usize = 64;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub(crate) enum RevealKind {
    File,
    Directory,
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct SavedLocalExport {
    pub(crate) reveal_token: String,
}

struct RevealEntry {
    path: PathBuf,
    kind: RevealKind,
    created: Instant,
}

#[derive(Default)]
pub(crate) struct ExportRevealStore {
    values: HashMap<String, RevealEntry>,
}

impl ExportRevealStore {
    pub(crate) fn register(&mut self, path: PathBuf, kind: RevealKind) -> Result<String, String> {
        let token = candidate_id()?;
        self.insert_with_token(token.clone(), path, kind, Instant::now());
        Ok(token)
    }

    fn insert_with_token(&mut self, token: String, path: PathBuf, kind: RevealKind, now: Instant) {
        self.values
            .retain(|_, entry| now.saturating_duration_since(entry.created) < REVEAL_TTL);
        while self.values.len() >= MAX_REVEAL_ENTRIES {
            let Some(oldest_key) = self
                .values
                .iter()
                .min_by_key(|(_, entry)| entry.created)
                .map(|(key, _)| key.clone())
            else {
                break;
            };
            self.values.remove(&oldest_key);
        }
        self.values.insert(
            token,
            RevealEntry {
                path,
                kind,
                created: now,
            },
        );
    }

    pub(crate) fn peek(&mut self, token: &str) -> Result<(PathBuf, RevealKind), String> {
        self.peek_at(token, Instant::now())
    }

    fn peek_at(&mut self, token: &str, now: Instant) -> Result<(PathBuf, RevealKind), String> {
        self.values
            .retain(|_, entry| now.saturating_duration_since(entry.created) < REVEAL_TTL);
        let entry = self
            .values
            .get(token)
            .ok_or_else(|| "export location is no longer available to open".to_owned())?;
        Ok((entry.path.clone(), entry.kind))
    }

    pub(crate) fn remove(&mut self, token: &str) {
        self.values.remove(token);
    }
}

pub(crate) fn normalize_reveal_target(target: &Path) -> PathBuf {
    crate::server_sidecar::strip_windows_verbatim_prefix(target)
}

pub(crate) fn open_in_file_manager(target: &Path, kind: RevealKind) -> Result<(), String> {
    let normalized = normalize_reveal_target(target);
    let target = normalized.as_path();
    match kind {
        RevealKind::Directory => {
            if !target.is_dir() {
                return Err("exported folder no longer exists at its saved location".to_owned());
            }
        }
        RevealKind::File => {
            if !target.exists() {
                return Err("exported file no longer exists at its saved location".to_owned());
            }
        }
    }
    let mut command = {
        #[cfg(target_os = "windows")]
        {
            use std::os::windows::process::CommandExt;
            let raw = target
                .to_str()
                .ok_or_else(|| "export path is not valid UTF-8".to_owned())?;
            if raw.contains('"') {
                return Err("export path cannot be passed safely to Explorer".to_owned());
            }
            let mut cmd = Command::new("explorer.exe");
            match kind {
                RevealKind::Directory => {
                    cmd.raw_arg(format!("\"{raw}\""));
                }
                RevealKind::File => {
                    cmd.raw_arg(format!("/select,\"{raw}\""));
                }
            }
            cmd
        }
        #[cfg(target_os = "macos")]
        {
            let mut cmd = Command::new("/usr/bin/open");
            match kind {
                RevealKind::Directory => {
                    cmd.arg(target);
                }
                RevealKind::File => {
                    cmd.arg("-R").arg(target);
                }
            }
            cmd
        }
        #[cfg(not(any(target_os = "windows", target_os = "macos")))]
        {
            let destination = match kind {
                RevealKind::Directory => target,
                RevealKind::File => target.parent().unwrap_or(target),
            };
            let mut cmd = Command::new("xdg-open");
            cmd.arg(destination);
            cmd
        }
    };
    let mut child = command
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|error| format!("open exported location in file manager: {error}"))?;
    let _ = std::thread::Builder::new()
        .name("export-reveal-reaper".to_owned())
        .spawn(move || {
            let _ = child.wait();
        });
    Ok(())
}

#[tauri::command]
pub(crate) fn reveal_local_export(
    reveal_token: String,
    store: State<'_, Mutex<ExportRevealStore>>,
) -> Result<(), String> {
    let (target, kind) = store
        .lock()
        .map_err(|_| "export location state is unavailable".to_owned())?
        .peek(&reveal_token)?;
    open_in_file_manager(&target, kind)
}

#[tauri::command]
pub(crate) fn release_local_export_reveal(
    reveal_token: String,
    store: State<'_, Mutex<ExportRevealStore>>,
) -> Result<(), String> {
    store
        .lock()
        .map_err(|_| "export location state is unavailable".to_owned())?
        .remove(&reveal_token);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reveal_store_tracks_kind_expires_stale_entries_and_releases_tokens() {
        let mut store = ExportRevealStore::default();
        let start = Instant::now();
        store.insert_with_token(
            "dir-1".to_owned(),
            PathBuf::from("/tmp/export-dir"),
            RevealKind::Directory,
            start,
        );
        store.insert_with_token(
            "file-1".to_owned(),
            PathBuf::from("/tmp/export.axkpkg"),
            RevealKind::File,
            start + Duration::from_secs(60),
        );

        assert_eq!(
            store.peek_at("dir-1", start + Duration::from_secs(120)),
            Ok((PathBuf::from("/tmp/export-dir"), RevealKind::Directory))
        );
        assert_eq!(
            store.peek_at("file-1", start + Duration::from_secs(120)),
            Ok((PathBuf::from("/tmp/export.axkpkg"), RevealKind::File))
        );
        assert!(store.peek_at("dir-1", start + REVEAL_TTL).is_err());
        assert!(store.peek_at("file-1", start + REVEAL_TTL).is_ok());

        store.remove("file-1");
        assert!(store.peek_at("file-1", start + REVEAL_TTL).is_err());
    }

    #[test]
    fn reveal_store_evicts_oldest_entry_when_capacity_is_reached() {
        let mut store = ExportRevealStore::default();
        let start = Instant::now();
        for index in 0..=MAX_REVEAL_ENTRIES {
            store.insert_with_token(
                format!("token-{index}"),
                PathBuf::from(format!("/tmp/export-{index}")),
                RevealKind::Directory,
                start + Duration::from_secs(index as u64),
            );
        }
        assert_eq!(store.values.len(), MAX_REVEAL_ENTRIES);
        assert!(
            store
                .peek_at("token-0", start + Duration::from_secs(100))
                .is_err()
        );
        assert!(
            store
                .peek_at(
                    &format!("token-{MAX_REVEAL_ENTRIES}"),
                    start + Duration::from_secs(100)
                )
                .is_ok()
        );
    }

    #[test]
    fn open_in_file_manager_rejects_missing_targets() {
        let missing = std::env::temp_dir().join("axkdeck-missing-reveal-target-does-not-exist");
        assert!(open_in_file_manager(&missing, RevealKind::Directory).is_err());
        assert!(open_in_file_manager(&missing, RevealKind::File).is_err());
    }

    #[test]
    fn normalize_reveal_target_strips_windows_verbatim_prefixes() {
        assert_eq!(
            normalize_reveal_target(Path::new(r"\\?\C:\Users\demo\Exports\Piano")),
            PathBuf::from(r"C:\Users\demo\Exports\Piano")
        );
        assert_eq!(
            normalize_reveal_target(Path::new(r"\\?\UNC\nas\samples\Piano")),
            PathBuf::from(r"\\nas\samples\Piano")
        );
        assert_eq!(
            normalize_reveal_target(Path::new("/home/demo/Exports/Piano")),
            PathBuf::from("/home/demo/Exports/Piano")
        );
    }
}
