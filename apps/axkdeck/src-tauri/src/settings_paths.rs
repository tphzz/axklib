use std::path::{Path, PathBuf};

pub struct SettingsPaths {
    pub axkdeck_settings: PathBuf,
    pub sidecar_workspace_store: PathBuf,
}

impl SettingsPaths {
    pub fn from_app_config_directory(app_config_directory: &Path) -> Self {
        Self {
            axkdeck_settings: app_config_directory.join("settings.json"),
            sidecar_workspace_store: app_config_directory
                .join("axklib-server")
                .join("workspaces.json"),
        }
    }
}

#[cfg(test)]
mod tests {
    use std::path::Path;

    use super::SettingsPaths;

    #[test]
    fn settings_files_separate_axkdeck_from_its_sidecar_store() {
        let paths =
            SettingsPaths::from_app_config_directory(Path::new("config/app.axkdeck.desktop"));

        assert_eq!(
            paths.axkdeck_settings,
            Path::new("config/app.axkdeck.desktop/settings.json")
        );
        assert_eq!(
            paths.sidecar_workspace_store,
            Path::new("config/app.axkdeck.desktop/axklib-server/workspaces.json")
        );
    }
}
