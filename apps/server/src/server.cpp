#include "axklib/server/server.hpp"

#include <exception>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "axklib/server/external_tools.hpp"
#include "axklib/server/state_lease.hpp"
#include "axklib/server/workspaces.hpp"
#include "server_application.hpp"
#include "state_storage_paths.hpp"

axk::app::Result<int> axk::server::run(const Config &config, app::OperationRegistry registry,
                                       app::ConfigureSessionFormats &configure_formats, conversion::Registry profiles) {
    try {
        if (const auto valid = validate_config(config); !valid)
            return std::unexpected(valid.error());
        auto resolved_config = config;
        if (resolved_config.workspace_store.empty()) {
            auto workspace_path = WorkspaceStore::default_path();
            if (!workspace_path)
                return std::unexpected(workspace_path.error());
            resolved_config.workspace_store = std::move(*workspace_path);
        }
        if (resolved_config.state_directory.empty()) {
            resolved_config.state_directory = std::filesystem::temp_directory_path() / "axklib-server";
        }
        std::error_code path_error;
        resolved_config.workspace_store = std::filesystem::absolute(resolved_config.workspace_store, path_error);
        if (path_error)
            return std::unexpected(app::Error{"server_state_unavailable", "workspace store path is invalid"});
        resolved_config.state_directory = std::filesystem::absolute(resolved_config.state_directory, path_error);
        if (path_error)
            return std::unexpected(app::Error{"server_state_unavailable", "state directory path is invalid"});
        if (resolved_config.external_tools_store.empty()) {
            resolved_config.external_tools_store =
                resolved_config.workspace_store.parent_path() / "external-tools.json";
        } else {
            resolved_config.external_tools_store =
                std::filesystem::absolute(resolved_config.external_tools_store, path_error);
            if (path_error)
                return std::unexpected(app::Error{"server_state_unavailable", "external tools store path is invalid"});
        }

        if (const auto paths = detail::validate_download_cache_paths(resolved_config); !paths)
            return std::unexpected(paths.error());
        auto state_lease = StateNamespaceLease::acquire(
            {resolved_config.state_directory / ".axklib-server-owner.lock",
             resolved_config.workspace_store.parent_path() /
                 ("." + resolved_config.workspace_store.filename().string() + ".owner.lock")});
        if (!state_lease)
            return std::unexpected(state_lease.error());

        const auto default_cwm_staging = resolved_config.state_directory / "convertwithmoss-staging";
        std::vector<std::filesystem::path> protected_paths{
            resolved_config.state_directory,
            resolved_config.workspace_store,
            resolved_config.external_tools_store,
            default_cwm_staging,
        };
        if (!resolved_config.connection_file.empty())
            protected_paths.push_back(resolved_config.connection_file);
        if (!resolved_config.convert_with_moss_staging.empty())
            protected_paths.push_back(resolved_config.convert_with_moss_staging);

        ExternalToolsOptions external_tools_options;
        external_tools_options.store_path = resolved_config.external_tools_store;
        external_tools_options.default_staging_directory = default_cwm_staging;
        if (!resolved_config.convert_with_moss_path.empty())
            external_tools_options.cli_convert_with_moss_path = resolved_config.convert_with_moss_path;
        if (!resolved_config.convert_with_moss_staging.empty())
            external_tools_options.cli_convert_with_moss_staging = resolved_config.convert_with_moss_staging;
        external_tools_options.protected_paths = protected_paths;
        auto external_tools = ExternalToolsStore::open(std::move(external_tools_options));
        if (!external_tools)
            return std::unexpected(external_tools.error());
        protected_paths.push_back(external_tools->effective_staging_directory());

        auto workspaces = WorkspaceStore::open(resolved_config.workspace_store, std::move(protected_paths));
        if (!workspaces)
            return std::unexpected(workspaces.error());
        workspaces->set_dynamic_protected_path(external_tools->effective_staging_directory());
        detail::ServerApplication application{std::move(resolved_config), std::move(registry), std::move(*workspaces),
                                              std::move(*external_tools), configure_formats,   std::move(profiles)};
        return application.run();
    } catch (const std::exception &error) {
        return std::unexpected(
            app::Error{"server_start_failed", "server initialization failed: " + std::string{error.what()}});
    } catch (...) {
        return std::unexpected(app::Error{"server_start_failed", "server initialization failed"});
    }
}
