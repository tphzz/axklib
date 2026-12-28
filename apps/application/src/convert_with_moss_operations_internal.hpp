#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "axklib/application/convert_with_moss_service.hpp"
#include "axklib/io.hpp"

namespace axk::app::convert_with_moss_internal {

using Json = nlohmann::json;

inline constexpr auto kConversionTimeout = std::chrono::minutes{30};

struct RunConversionRequest {
    std::filesystem::path executable;
    std::vector<std::string> arguments;
    axk::ProgressPhase progress_phase{axk::ProgressPhase::writing};
    std::size_t progress_start{};
    std::size_t progress_end{100U};
    std::string default_label;
};

struct RunConversionOutcome {
    std::vector<std::string> warnings;
};

[[nodiscard]] Result<std::filesystem::path> create_run_directory(const std::filesystem::path &staging_root,
                                                                 std::string_view prefix);
[[nodiscard]] std::string safe_filename_component(std::string_view value, std::string_view fallback);
void report_percent(const OperationContext &context, axk::ProgressPhase phase, std::size_t completed,
                    std::string label);
[[nodiscard]] Result<RunConversionOutcome> run_convert_with_moss_cli(const RunConversionRequest &request,
                                                                     const OperationContext &context);

[[nodiscard]] Result<void> bind_import_operation(OperationRegistry &registry, const Sandbox &sandbox,
                                                 UploadStore &uploads, ConvertWithMossStagingStore &staging_store,
                                                 ConvertWithMossRuntimeProvider runtime_provider);

[[nodiscard]] Result<void> bind_export_operation(OperationRegistry &registry, const Sandbox &sandbox,
                                                 ImageSessionManager &images, DownloadArchiveStore &downloads,
                                                 ConvertWithMossRuntimeProvider runtime_provider);

} // namespace axk::app::convert_with_moss_internal
