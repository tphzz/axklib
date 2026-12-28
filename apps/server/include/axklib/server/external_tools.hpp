#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "axklib/application/contracts.hpp"
#include "axklib/application/convert_with_moss.hpp"
#include "axklib/application/convert_with_moss_service.hpp"
#include "axklib/io.hpp"

namespace axk::server {

struct ExternalToolsOptions {
    std::filesystem::path store_path;
    std::filesystem::path default_staging_directory;
    std::optional<std::filesystem::path> cli_convert_with_moss_path;
    std::optional<std::filesystem::path> cli_convert_with_moss_staging;
    std::vector<std::filesystem::path> protected_paths;
};

struct ConvertWithMossSettings {
    app::ConvertWithMossMode mode{app::ConvertWithMossMode::auto_detect};
    std::optional<std::filesystem::path> executable_path;
    std::optional<std::filesystem::path> staging_directory;
};

struct ConvertWithMossSnapshot {
    std::uint64_t revision{};
    app::ConvertWithMossMode mode{app::ConvertWithMossMode::auto_detect};
    std::optional<std::filesystem::path> configured_executable_path;
    std::optional<std::filesystem::path> configured_staging_directory;
    std::filesystem::path effective_staging_directory;
    bool cli_override_active{};
    bool staging_overridden_by_cli{};
    std::optional<std::string> configuration_issue;
    app::ConvertWithMossInspectionResult inspection;
};

class ExternalToolsStore {
  public:
    [[nodiscard]] static app::Result<ExternalToolsStore> open(ExternalToolsOptions options);

    [[nodiscard]] const std::filesystem::path &path() const noexcept;
    [[nodiscard]] std::filesystem::path effective_staging_directory() const;
    [[nodiscard]] ConvertWithMossSnapshot snapshot(bool force_refresh = false,
                                                   const axk::CancellationToken &cancellation = {});
    [[nodiscard]] app::Result<ConvertWithMossSnapshot>
    update(ConvertWithMossSettings settings, std::uint64_t expected_revision,
           std::span<const std::filesystem::path> workspace_paths = {},
           const axk::CancellationToken &cancellation = {});
    [[nodiscard]] app::Result<app::ConvertWithMossRuntimeConfig>
    runtime_config(bool allow_local_host_paths, const axk::CancellationToken &cancellation = {});

  private:
    struct State;
    explicit ExternalToolsStore(std::shared_ptr<State> state) : state_(std::move(state)) {}

    std::shared_ptr<State> state_;
};

} // namespace axk::server
