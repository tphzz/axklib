use std::collections::{HashMap, VecDeque};
use std::io::Read;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use reqwest::StatusCode;
use reqwest::header::{AUTHORIZATION, RANGE};
use tauri::{
    AppHandle, Emitter, Manager, PhysicalPosition, PhysicalSize, State, WebviewUrl, WebviewWindow,
    WebviewWindowBuilder,
};

use crate::program_mapping;
use crate::remote_settings::ServerConnectionState;

pub(crate) const WINDOW_LABEL: &str = "lower-zone";
const DEFAULT_WIDTH: f64 = 920.0;
const DEFAULT_HEIGHT: f64 = 560.0;
const MIN_WIDTH: f64 = 460.0;
const MIN_HEIGHT: f64 = 340.0;
const MAX_SNAPSHOT_BYTES: usize = 16 * 1024 * 1024;
const MAX_COMMAND_BYTES: usize = 4 * 1024 * 1024;
const MAX_AUDITION_BYTES: usize = 128 * 1024 * 1024;
const MAX_AUTHORIZED_AUDITIONS: usize = 8;
const MAX_CONCURRENT_AUDITION_READS: usize = 2;
const AUDITION_CHUNK_BYTES: usize = 1024 * 1024;
const AUDITION_READ_TIMEOUT_SECS: u64 = 30;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct SavedWindowBounds {
    x: i32,
    y: i32,
    width: u32,
    height: u32,
}

#[derive(Default)]
struct LowerZoneInner {
    saved_bounds: Option<SavedWindowBounds>,
    authorized_auditions: HashMap<String, usize>,
    audition_order: VecDeque<String>,
    active_generation: Option<u64>,
    next_generation: u64,
    in_flight_audition_reads: usize,
}

#[derive(Clone, Default)]
pub(crate) struct LowerZoneState {
    inner: Arc<Mutex<LowerZoneInner>>,
}

struct AuditionReadPermit {
    inner: Arc<Mutex<LowerZoneInner>>,
}

impl Drop for AuditionReadPermit {
    fn drop(&mut self) {
        let mut guard = self
            .inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        guard.in_flight_audition_reads = guard.in_flight_audition_reads.saturating_sub(1);
    }
}

impl LowerZoneState {
    fn begin_session(&self) -> u64 {
        let mut guard = self
            .inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        guard.next_generation = guard.next_generation.wrapping_add(1).max(1);
        let generation = guard.next_generation;
        guard.active_generation = Some(generation);
        generation
    }

    fn ensure_active_session(&self) {
        let mut guard = self
            .inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        if guard.active_generation.is_none() && guard.next_generation > 0 {
            guard.active_generation = Some(guard.next_generation);
        }
    }

    fn end_programmatic_session(&self) {
        let mut guard = self
            .inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        guard.active_generation = None;
        guard.authorized_auditions.clear();
        guard.audition_order.clear();
    }

    fn consume_external_close(&self, generation: u64) -> bool {
        let mut guard = self
            .inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        if guard.active_generation != Some(generation) {
            return false;
        }
        guard.active_generation = None;
        guard.authorized_auditions.clear();
        guard.audition_order.clear();
        true
    }

    fn acquire_audition_read(&self) -> Result<AuditionReadPermit, String> {
        let mut guard = self
            .inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        if guard.in_flight_audition_reads >= MAX_CONCURRENT_AUDITION_READS {
            return Err("Too many concurrent detached audition reads".to_owned());
        }
        guard.in_flight_audition_reads += 1;
        Ok(AuditionReadPermit {
            inner: Arc::clone(&self.inner),
        })
    }

    fn record_bounds(&self, bounds: SavedWindowBounds) {
        if bounds.width == 0 || bounds.height == 0 {
            return;
        }
        let mut guard = self
            .inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        guard.saved_bounds = Some(bounds);
    }

    fn saved_bounds(&self) -> Option<SavedWindowBounds> {
        self.inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner)
            .saved_bounds
    }

    fn set_audition(&self, audition_id: String, size_bytes: usize) -> Result<(), String> {
        validate_audition_id(&audition_id)?;
        let mut guard = self
            .inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        if size_bytes == 0 {
            guard.authorized_auditions.remove(&audition_id);
            guard.audition_order.retain(|id| id != &audition_id);
            return Ok(());
        }
        if size_bytes > MAX_AUDITION_BYTES {
            return Err("Audition exceeds maximum detached editor read limit".to_owned());
        }
        if guard.authorized_auditions.contains_key(&audition_id) {
            guard.audition_order.retain(|id| id != &audition_id);
        } else {
            while guard.authorized_auditions.len() >= MAX_AUTHORIZED_AUDITIONS {
                let Some(oldest) = guard.audition_order.pop_front() else {
                    break;
                };
                guard.authorized_auditions.remove(&oldest);
            }
        }
        guard.audition_order.push_back(audition_id.clone());
        guard.authorized_auditions.insert(audition_id, size_bytes);
        Ok(())
    }

    fn authorized_size(&self, audition_id: &str) -> Result<usize, String> {
        validate_audition_id(audition_id)?;
        self.inner
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner)
            .authorized_auditions
            .get(audition_id)
            .copied()
            .ok_or_else(|| "Audition is not authorized for the detached editor".to_owned())
    }
}

fn require_window(actual: &str, expected: &str) -> Result<(), String> {
    if actual == expected {
        Ok(())
    } else {
        Err("Detached editor command is not available in this window".to_owned())
    }
}

fn validate_audition_id(id: &str) -> Result<(), String> {
    if id.is_empty()
        || id.len() > 128
        || !id
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || byte == b'-' || byte == b'_')
    {
        return Err("Invalid audition identifier".to_owned());
    }
    Ok(())
}

fn validate_command_payload(command: &serde_json::Value) -> Result<(), String> {
    let encoded = serde_json::to_vec(command).map_err(|error| error.to_string())?;
    if encoded.len() > MAX_COMMAND_BYTES {
        return Err("Detached editor command payload is too large".to_owned());
    }
    let kind = command
        .get("kind")
        .and_then(serde_json::Value::as_str)
        .unwrap_or("");
    if kind.is_empty() || kind.len() > 64 {
        return Err("Detached editor command is missing a valid kind".to_owned());
    }
    Ok(())
}

fn clamp_bounds(
    bounds: SavedWindowBounds,
    work_x: i32,
    work_y: i32,
    work_w: u32,
    work_h: u32,
    scale_factor: f64,
) -> SavedWindowBounds {
    let scale = if scale_factor.is_finite() && scale_factor > 0.0 {
        scale_factor
    } else {
        1.0
    };
    let min_w = (MIN_WIDTH * scale).round().max(1.0) as u32;
    let min_h = (MIN_HEIGHT * scale).round().max(1.0) as u32;
    let width = bounds
        .width
        .clamp(min_w.min(work_w.max(1)), work_w.max(min_w));
    let height = bounds
        .height
        .clamp(min_h.min(work_h.max(1)), work_h.max(min_h));
    let max_x = work_x.saturating_add((work_w.saturating_sub(width)) as i32);
    let max_y = work_y.saturating_add((work_h.saturating_sub(height)) as i32);
    SavedWindowBounds {
        x: bounds.x.clamp(work_x, max_x.max(work_x)),
        y: bounds.y.clamp(work_y, max_y.max(work_y)),
        width,
        height,
    }
}

fn capture_webview_bounds(window: &WebviewWindow) -> Option<SavedWindowBounds> {
    if window.is_minimized().unwrap_or(false) {
        return None;
    }
    let pos = window.outer_position().ok()?;
    let size = window.inner_size().ok()?;
    Some(SavedWindowBounds {
        x: pos.x,
        y: pos.y,
        width: size.width,
        height: size.height,
    })
}

fn apply_saved_bounds(app: &AppHandle, window: &WebviewWindow, saved: SavedWindowBounds) {
    let monitors = app.available_monitors().unwrap_or_default();
    let target = monitors.into_iter().find(|monitor| {
        let pos = monitor.position();
        let size = monitor.size();
        let right = pos.x.saturating_add(size.width as i32);
        let bottom = pos.y.saturating_add(size.height as i32);
        saved.x >= pos.x && saved.x < right && saved.y >= pos.y && saved.y < bottom
    });
    let monitor = target.or_else(|| app.primary_monitor().ok().flatten());
    let clamped = if let Some(m) = monitor {
        let area = m.work_area();
        clamp_bounds(
            saved,
            area.position.x,
            area.position.y,
            area.size.width,
            area.size.height,
            m.scale_factor(),
        )
    } else {
        saved
    };
    let _ = window.set_size(PhysicalSize::new(clamped.width, clamped.height));
    let _ = window.set_position(PhysicalPosition::new(clamped.x, clamped.y));
}

#[tauri::command]
pub(crate) async fn open_lower_zone(
    app: AppHandle,
    window: WebviewWindow,
    state: State<'_, LowerZoneState>,
) -> Result<(), String> {
    require_window(window.label(), "main")?;
    if let Some(existing) = app.get_webview_window(WINDOW_LABEL) {
        state.ensure_active_session();
        let _ = existing.unminimize();
        existing.show().map_err(|error| error.to_string())?;
        return existing.set_focus().map_err(|error| error.to_string());
    }
    let generation = state.begin_session();
    let created = WebviewWindowBuilder::new(
        &app,
        WINDOW_LABEL,
        WebviewUrl::App("index.html?view=lower-zone".into()),
    )
    .title("Editor · axkdeck")
    .background_color(tauri::window::Color(0x11, 0x13, 0x15, 0xff))
    .inner_size(DEFAULT_WIDTH, DEFAULT_HEIGHT)
    .min_inner_size(MIN_WIDTH, MIN_HEIGHT)
    .visible(false)
    .build()
    .map_err(|error| {
        state.end_programmatic_session();
        error.to_string()
    })?;
    if let Some(saved) = state.saved_bounds() {
        apply_saved_bounds(&app, &created, saved);
    }
    let event_window = created.clone();
    let event_app = app.clone();
    created.on_window_event(move |event| {
        let state = event_app.state::<LowerZoneState>();
        match event {
            tauri::WindowEvent::Moved(_) => {
                if let Some(bounds) = capture_webview_bounds(&event_window) {
                    state.record_bounds(bounds);
                }
            }
            tauri::WindowEvent::Resized(size) => {
                if size.width > 0
                    && size.height > 0
                    && let Some(bounds) = capture_webview_bounds(&event_window)
                {
                    state.record_bounds(bounds);
                }
            }
            tauri::WindowEvent::CloseRequested { .. } | tauri::WindowEvent::Destroyed => {
                if let Some(bounds) = capture_webview_bounds(&event_window) {
                    state.record_bounds(bounds);
                }
                if state.consume_external_close(generation)
                    && event_app.get_webview_window("main").is_some()
                {
                    let _ = event_app.emit_to("main", "lower-zone-reattached", ());
                }
            }
            _ => {}
        }
    });
    Ok(())
}

#[tauri::command]
pub(crate) fn close_lower_zone(
    app: AppHandle,
    window: WebviewWindow,
    state: State<'_, LowerZoneState>,
) -> Result<(), String> {
    require_window(window.label(), "main")?;
    // Clear active session before destroying so asynchronous Destroyed does not
    // re-emit lower-zone-reattached or wipe a subsequent rapid re-detach.
    state.end_programmatic_session();
    if let Some(existing) = app.get_webview_window(WINDOW_LABEL) {
        if let Some(bounds) = capture_webview_bounds(&existing) {
            state.record_bounds(bounds);
        }
        existing.destroy().map_err(|error| error.to_string())?;
    }
    Ok(())
}

#[tauri::command]
pub(crate) fn focus_lower_zone(app: AppHandle, window: WebviewWindow) -> Result<(), String> {
    require_window(window.label(), "main")?;
    if let Some(existing) = app.get_webview_window(WINDOW_LABEL) {
        let _ = existing.unminimize();
        existing.show().map_err(|error| error.to_string())?;
        existing.set_focus().map_err(|error| error.to_string())?;
    }
    Ok(())
}

#[tauri::command]
pub(crate) fn focus_main_window(app: AppHandle, window: WebviewWindow) -> Result<(), String> {
    require_window(window.label(), "main")?;
    if let Some(main) = app.get_webview_window("main") {
        let _ = main.unminimize();
        main.show().map_err(|error| error.to_string())?;
        main.set_focus().map_err(|error| error.to_string())?;
    }
    Ok(())
}

#[tauri::command]
pub(crate) fn publish_lower_zone(
    app: AppHandle,
    window: WebviewWindow,
    message: serde_json::Value,
) -> Result<(), String> {
    require_window(window.label(), "main")?;
    let encoded = serde_json::to_vec(&message).map_err(|error| error.to_string())?;
    if encoded.len() > MAX_SNAPSHOT_BYTES {
        return Err("Detached editor snapshot is too large".to_owned());
    }
    if app.get_webview_window(WINDOW_LABEL).is_some() {
        app.emit_to(WINDOW_LABEL, "lower-zone-state", &message)
            .map_err(|error| error.to_string())?;
    }
    Ok(())
}

#[tauri::command]
pub(crate) fn command_lower_zone(
    app: AppHandle,
    window: WebviewWindow,
    command: serde_json::Value,
) -> Result<(), String> {
    require_window(window.label(), WINDOW_LABEL)?;
    validate_command_payload(&command)?;
    if app.get_webview_window("main").is_none() {
        return Err("The main workspace window is closed".to_owned());
    }
    app.emit_to("main", "lower-zone-command", &command)
        .map_err(|error| error.to_string())
}

#[tauri::command]
pub(crate) fn authorize_lower_zone_audition(
    window: WebviewWindow,
    state: State<'_, LowerZoneState>,
    audition_id: String,
    size_bytes: usize,
) -> Result<(), String> {
    require_window(window.label(), "main")?;
    state.set_audition(audition_id, size_bytes)
}

#[tauri::command]
pub(crate) async fn read_lower_zone_audition_bytes(
    window: WebviewWindow,
    state: State<'_, LowerZoneState>,
    connections: State<'_, ServerConnectionState>,
    audition_id: String,
) -> Result<tauri::ipc::Response, String> {
    require_window(window.label(), WINDOW_LABEL)?;
    let expected_size = state.authorized_size(&audition_id)?;
    let permit = state.acquire_audition_read()?;
    let connection = connections
        .connection()?
        .ok_or_else(|| "axklib-server is unavailable".to_owned())?;
    let url = format!(
        "{}/auditions/{audition_id}/content",
        connection.base_url.trim_end_matches('/')
    );
    let bearer = format!("Bearer {}", connection.bearer_token);
    let bytes = tauri::async_runtime::spawn_blocking(move || {
        let _permit = permit;
        let client = reqwest::blocking::Client::builder()
            .redirect(reqwest::redirect::Policy::none())
            .timeout(Duration::from_secs(AUDITION_READ_TIMEOUT_SECS))
            .build()
            .map_err(|error| format!("create audition client: {error}"))?;
        let mut output = Vec::with_capacity(expected_size);
        let mut start: usize = 0;
        while start < expected_size {
            let end = expected_size.min(start + AUDITION_CHUNK_BYTES) - 1;
            let expected_chunk = end - start + 1;
            let response = client
                .get(&url)
                .header(AUTHORIZATION, &bearer)
                .header(RANGE, format!("bytes={start}-{end}"))
                .send()
                .map_err(|error| format!("read audition content: {error}"))?;
            let status = response.status();
            let valid_status = status == StatusCode::PARTIAL_CONTENT
                || (start == 0 && expected_chunk == expected_size && status == StatusCode::OK);
            if !valid_status {
                return Err(format!(
                    "read audition content failed with HTTP {}",
                    status.as_u16()
                ));
            }
            let mut chunk = Vec::with_capacity(expected_chunk);
            response
                .take((expected_chunk + 1) as u64)
                .read_to_end(&mut chunk)
                .map_err(|error| format!("read audition chunk: {error}"))?;
            if chunk.len() != expected_chunk {
                return Err(format!(
                    "Audition range {start}-{end} returned {} bytes; expected {expected_chunk}",
                    chunk.len()
                ));
            }
            output.extend_from_slice(&chunk);
            start += expected_chunk;
        }
        Ok::<Vec<u8>, String>(output)
    })
    .await
    .map_err(|error| format!("audition reader task failed: {error}"))??;
    Ok(tauri::ipc::Response::new(bytes))
}

pub(crate) fn window_event(window: &tauri::Window, event: &tauri::WindowEvent) {
    if window.label() == "main" && matches!(event, tauri::WindowEvent::Destroyed) {
        let state = window.app_handle().state::<LowerZoneState>();
        state.end_programmatic_session();
        if let Some(detached) = window.app_handle().get_webview_window(WINDOW_LABEL) {
            let _ = detached.destroy();
        }
        for label in program_mapping::WINDOWS {
            if let Some(mapping) = window.app_handle().get_webview_window(label) {
                let _ = mapping.destroy();
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn audition_id_rejects_traversal_and_special_chars() {
        assert!(validate_audition_id("audition-abc_123").is_ok());
        assert!(validate_audition_id("").is_err());
        assert!(validate_audition_id("../secrets").is_err());
        assert!(validate_audition_id("audition/1").is_err());
        assert!(validate_audition_id("audition?foo=1").is_err());
        assert!(validate_audition_id(&"a".repeat(129)).is_err());
    }

    #[test]
    fn audition_authorization_enforces_size_fifo_eviction_and_revocation() {
        let state = LowerZoneState::default();
        assert!(state.authorized_size("aud-1").is_err());
        for i in 0..MAX_AUTHORIZED_AUDITIONS {
            assert!(state.set_audition(format!("aud-{i}"), 4096).is_ok());
        }
        // Adding one more must evict aud-0 (oldest FIFO), keeping aud-1..7 and aud-new.
        assert!(state.set_audition("aud-new".to_owned(), 2048).is_ok());
        assert!(state.authorized_size("aud-0").is_err());
        assert_eq!(state.authorized_size("aud-1").unwrap(), 4096);
        assert_eq!(state.authorized_size("aud-new").unwrap(), 2048);

        assert!(state.set_audition("aud-new".to_owned(), 0).is_ok());
        assert!(state.authorized_size("aud-new").is_err());
        assert!(
            state
                .set_audition("aud-big".to_owned(), MAX_AUDITION_BYTES + 1)
                .is_err()
        );
    }

    #[test]
    fn external_close_emits_only_once_and_ignores_stale_generations() {
        let state = LowerZoneState::default();
        let gen1 = state.begin_session();
        assert!(state.consume_external_close(gen1));
        // Second Destroyed after CloseRequested does not emit again.
        assert!(!state.consume_external_close(gen1));

        // Programmatic close followed by rapid re-detach ignores stale gen2 Destroyed.
        let gen2 = state.begin_session();
        state.end_programmatic_session();
        let gen3 = state.begin_session();
        assert!(!state.consume_external_close(gen2));
        // Reusing an existing window preserves its generation instead of incrementing it.
        state.ensure_active_session();
        assert!(state.consume_external_close(gen3));

        // Reusing an existing window before Destroyed finishes restores its generation cleanly.
        let gen4 = state.begin_session();
        state.end_programmatic_session();
        state.ensure_active_session();
        assert!(state.consume_external_close(gen4));
    }

    #[test]
    fn audition_read_concurrency_cap_releases_on_drop() {
        let state = LowerZoneState::default();
        let p1 = state.acquire_audition_read().unwrap();
        let p2 = state.acquire_audition_read().unwrap();
        assert!(state.acquire_audition_read().is_err());
        drop(p1);
        assert!(state.acquire_audition_read().is_ok());
        drop(p2);
    }

    #[test]
    fn command_validation_requires_kind_and_bounds_size() {
        assert!(validate_command_payload(&serde_json::json!({ "kind": "ready" })).is_ok());
        assert!(validate_command_payload(&serde_json::json!({})).is_err());
        assert!(validate_command_payload(&serde_json::json!({ "kind": "" })).is_err());
    }

    #[test]
    fn saved_bounds_clamp_inside_monitor_work_area_with_scale_factor() {
        let offscreen = SavedWindowBounds {
            x: 5000,
            y: -200,
            width: 920,
            height: 560,
        };
        let clamped = clamp_bounds(offscreen, 0, 0, 1920, 1040, 1.0);
        assert_eq!(clamped.x, 1000);
        assert_eq!(clamped.y, 0);
        assert_eq!(clamped.width, 920);
        assert_eq!(clamped.height, 560);

        let hidpi_small = SavedWindowBounds {
            x: 0,
            y: 0,
            width: 500,
            height: 400,
        };
        let hidpi = clamp_bounds(hidpi_small, 0, 0, 3840, 2100, 2.0);
        assert_eq!(hidpi.width, 920);
        assert_eq!(hidpi.height, 680);
    }
}
