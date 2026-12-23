use std::fs::{File, OpenOptions};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::Child;
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::{SystemTime, UNIX_EPOCH};

const LOG_FILE_SIZE: u64 = 5 * 1024 * 1024;
const RETAINED_LOG_FILES: usize = 3;

pub(super) struct RotatingLogWriter {
    path: PathBuf,
    file: File,
    size: u64,
    maximum_size: u64,
    retained_files: usize,
}

impl RotatingLogWriter {
    pub(super) fn open(
        directory: &Path,
        maximum_size: u64,
        retained_files: usize,
    ) -> Result<Self, String> {
        std::fs::create_dir_all(directory)
            .map_err(|error| format!("create sidecar log directory: {error}"))?;
        let path = directory.join("axklib-server.log");
        let file = OpenOptions::new()
            .create(true)
            .append(true)
            .open(&path)
            .map_err(|error| format!("open sidecar log: {error}"))?;
        let size = file
            .metadata()
            .map_err(|error| format!("inspect sidecar log: {error}"))?
            .len();
        Ok(Self {
            path,
            file,
            size,
            maximum_size,
            retained_files: retained_files.max(1),
        })
    }

    pub(super) fn write_line(&mut self, stream: &str, line: &str) -> Result<(), String> {
        let timestamp = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_millis();
        let entry = format!("{timestamp} [{stream}] {line}\n");
        let entry_size = u64::try_from(entry.len()).unwrap_or(u64::MAX);
        if self.size > 0 && self.size.saturating_add(entry_size) > self.maximum_size {
            self.rotate()?;
        }
        self.file
            .write_all(entry.as_bytes())
            .and_then(|()| self.file.flush())
            .map_err(|error| format!("write sidecar log: {error}"))?;
        self.size = self.size.saturating_add(entry_size);
        Ok(())
    }

    fn rotate(&mut self) -> Result<(), String> {
        self.file
            .flush()
            .map_err(|error| format!("flush sidecar log before rotation: {error}"))?;
        if self.retained_files > 1 {
            let _ = std::fs::remove_file(numbered_log_path(&self.path, self.retained_files - 1));
        }
        for index in (1..self.retained_files.saturating_sub(1)).rev() {
            let source = numbered_log_path(&self.path, index);
            let destination = numbered_log_path(&self.path, index + 1);
            if !source.exists() {
                continue;
            }
            let _ = std::fs::remove_file(&destination);
            std::fs::rename(&source, &destination)
                .map_err(|error| format!("rotate sidecar log archive: {error}"))?;
        }
        if self.retained_files > 1 {
            let destination = numbered_log_path(&self.path, 1);
            let _ = std::fs::remove_file(&destination);
            std::fs::rename(&self.path, destination)
                .map_err(|error| format!("rotate active sidecar log: {error}"))?;
        } else {
            std::fs::remove_file(&self.path)
                .map_err(|error| format!("replace active sidecar log: {error}"))?;
        }
        self.file = OpenOptions::new()
            .create(true)
            .append(true)
            .open(&self.path)
            .map_err(|error| format!("reopen sidecar log: {error}"))?;
        self.size = 0;
        Ok(())
    }
}

fn numbered_log_path(path: &Path, index: usize) -> PathBuf {
    let mut filename = path.as_os_str().to_os_string();
    filename.push(format!(".{index}"));
    PathBuf::from(filename)
}

pub(super) fn capture_child_logs(
    child: &mut Child,
    log_directory: &Path,
) -> Result<Vec<JoinHandle<()>>, String> {
    let writer = Arc::new(Mutex::new(RotatingLogWriter::open(
        log_directory,
        LOG_FILE_SIZE,
        RETAINED_LOG_FILES,
    )?));
    let stdout = child
        .stdout
        .take()
        .ok_or_else(|| "axklib-server stdout pipe is unavailable".to_owned())?;
    let stderr = child
        .stderr
        .take()
        .ok_or_else(|| "axklib-server stderr pipe is unavailable".to_owned())?;
    Ok(vec![
        spawn_log_reader("stdout", stdout, Arc::clone(&writer)),
        spawn_log_reader("stderr", stderr, writer),
    ])
}

fn spawn_log_reader<R>(
    stream: &'static str,
    reader: R,
    writer: Arc<Mutex<RotatingLogWriter>>,
) -> JoinHandle<()>
where
    R: Read + Send + 'static,
{
    std::thread::spawn(move || {
        let result = crate::diagnostic_format::read_server_records(reader, |level, line| {
            if level.filter() <= crate::configured_log_level() {
                eprintln!("axklib-server[{stream}]: {line}");
            }
            if level.filter() > crate::diagnostic_capture::retained_filter() {
                return true;
            }
            if let Ok(mut writer) = writer.lock() {
                if let Err(error) = writer.write_line(stream, line) {
                    log::error!(
                        "{}",
                        serde_json::json!({"event":"server_log_write_failed", "source":"application",
                        "level":"error", "stream":stream, "message":error.to_string()})
                    );
                    return false;
                }
            }
            true
        });
        if let Err(error) = result {
            log::error!(
                "{}",
                serde_json::json!({"event":"server_log_read_failed", "source":"application",
                "level":"error", "stream":stream, "message":error.to_string()})
            );
        }
    })
}

pub(super) fn join_log_threads(threads: Vec<JoinHandle<()>>) {
    for thread in threads {
        let _ = thread.join();
    }
}
