use crate::{allocation_inspector, diagnostic_logs, lower_zone, program_mapping};

pub(crate) fn allows_command(window: &str, command: &str) -> bool {
    if window == "main" {
        return true;
    }
    if program_mapping::WINDOWS.contains(&window) {
        return matches!(
            command,
            "command_mapping_editor"
                | "desktop_interface_scale_mode"
                | "diagnostic_log_level"
                | "open_developer_tools"
        );
    }
    if window == lower_zone::WINDOW_LABEL {
        return matches!(
            command,
            "command_lower_zone"
                | "read_lower_zone_audition_bytes"
                | "desktop_interface_scale_mode"
                | "diagnostic_log_level"
                | "open_developer_tools"
        );
    }
    if window == diagnostic_logs::WINDOW_LABEL {
        return matches!(
            command,
            "read_diagnostic_logs"
                | "clear_diagnostic_log_view"
                | "save_diagnostic_logs"
                | "diagnostic_capture_state"
                | "set_diagnostic_capture"
                | "desktop_interface_scale_mode"
                | "diagnostic_log_level"
                | "open_developer_tools"
        );
    }
    if window == allocation_inspector::WINDOW_LABEL {
        return matches!(
            command,
            "save_allocation_map_json"
                | "server_connection"
                | "use_local_server"
                | "desktop_preferred_a_series_generation"
                | "desktop_interface_scale_mode"
                | "diagnostic_log_level"
                | "open_developer_tools"
        );
    }
    false
}

// Local custom commands are not scoped by plugin capabilities. Keep auxiliary
// webviews strictly allowlisted so secondary windows cannot reach unrelated
// credentials, filesystem pickers, or write commands.
pub(crate) fn restricted_handler<R: tauri::Runtime>(
    handler: impl Fn(tauri::ipc::Invoke<R>) -> bool + Send + Sync + 'static,
) -> impl Fn(tauri::ipc::Invoke<R>) -> bool + Send + Sync + 'static {
    move |invoke| {
        let label = invoke.message.webview_ref().label();
        if allows_command(label, invoke.message.command()) {
            handler(invoke)
        } else {
            let reason = if label == lower_zone::WINDOW_LABEL {
                "Command is not available in the detached Editor window"
            } else if program_mapping::WINDOWS.contains(&label) {
                "Command is not available in the Mapping Editor"
            } else {
                "Command is not available in this window"
            };
            invoke.resolver.reject(reason);
            true
        }
    }
}

#[cfg(test)]
mod tests {
    use super::allows_command;

    #[test]
    fn mapping_windows_allow_only_relay_and_display_commands() {
        for window in crate::program_mapping::WINDOWS {
            assert!(allows_command(window, "command_mapping_editor"));
            assert!(allows_command(window, "desktop_interface_scale_mode"));
            assert!(allows_command(window, "diagnostic_log_level"));
            assert!(allows_command(window, "open_developer_tools"));
            assert!(!allows_command(window, "server_connection"));
            assert!(!allows_command(window, "publish_mapping_editor"));
            assert!(!allows_command(window, "reveal_local_export"));
            assert!(!allows_command(window, "release_local_export_reveal"));
            assert!(!allows_command(window, "command_lower_zone"));
            assert!(!allows_command(window, "read_lower_zone_audition_bytes"));
        }
    }

    #[test]
    fn lower_zone_window_allows_only_relay_scoped_audio_and_display_commands() {
        let label = crate::lower_zone::WINDOW_LABEL;
        assert!(allows_command(label, "command_lower_zone"));
        assert!(allows_command(label, "read_lower_zone_audition_bytes"));
        assert!(allows_command(label, "desktop_interface_scale_mode"));
        assert!(allows_command(label, "diagnostic_log_level"));
        assert!(allows_command(label, "open_developer_tools"));
        assert!(!allows_command(label, "server_connection"));
        assert!(!allows_command(label, "remote_server_settings"));
        assert!(!allows_command(label, "publish_lower_zone"));
        assert!(!allows_command(label, "authorize_lower_zone_audition"));
        assert!(!allows_command(label, "open_lower_zone"));
        assert!(!allows_command(label, "command_mapping_editor"));
        assert!(!allows_command(label, "select_local_workspace"));
    }

    #[test]
    fn logs_and_allocation_windows_are_explicitly_scoped_and_unknown_windows_denied() {
        let logs = crate::diagnostic_logs::WINDOW_LABEL;
        assert!(allows_command(logs, "read_diagnostic_logs"));
        assert!(allows_command(logs, "save_diagnostic_logs"));
        assert!(allows_command(logs, "set_diagnostic_capture"));
        assert!(!allows_command(logs, "server_connection"));
        assert!(!allows_command(logs, "remote_server_settings"));
        assert!(!allows_command(logs, "select_local_workspace"));

        let alloc = crate::allocation_inspector::WINDOW_LABEL;
        assert!(allows_command(alloc, "save_allocation_map_json"));
        assert!(allows_command(alloc, "server_connection"));
        assert!(!allows_command(alloc, "remote_server_settings"));
        assert!(!allows_command(alloc, "select_local_workspace"));

        assert!(!allows_command("unknown-window", "server_connection"));
        assert!(!allows_command(
            "unknown-window",
            "desktop_interface_scale_mode"
        ));

        let main_only_commands = [
            "select_local_convert_with_moss_executable",
            "select_local_convert_with_moss_staging_directory",
            "commit_local_convert_with_moss_settings",
            "select_local_convert_with_moss_import_files",
            "select_local_convert_with_moss_import_folder",
            "start_local_convert_with_moss_import",
            "open_convert_with_moss_website",
            "reveal_local_export",
            "release_local_export_reveal",
        ];
        for command in main_only_commands {
            assert!(allows_command("main", command));
            assert!(!allows_command(logs, command));
            assert!(!allows_command(alloc, command));
            assert!(!allows_command(crate::lower_zone::WINDOW_LABEL, command));
            assert!(!allows_command("unknown-window", command));
        }
    }

    #[test]
    fn main_window_retains_full_command_access() {
        assert!(allows_command("main", "server_connection"));
        assert!(allows_command("main", "open_lower_zone"));
        assert!(allows_command("main", "publish_lower_zone"));
        assert!(allows_command("main", "authorize_lower_zone_audition"));
    }
}
