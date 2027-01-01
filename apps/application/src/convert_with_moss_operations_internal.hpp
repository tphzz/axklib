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
    std::string command_summary;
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
[[nodiscard]] bool is_windows_reserved_basename(std::string_view name) noexcept;
[[nodiscard]] std::string safe_filename_component(std::string_view value, std::string_view fallback);
void report_percent(const OperationContext &context, axk::ProgressPhase phase, std::size_t completed,
                    std::string label);
void emit_job_output(const OperationContext &context, JobOutputStream stream, std::string_view line);
[[nodiscard]] Result<RunConversionOutcome> run_convert_with_moss_cli(const RunConversionRequest &request,
                                                                     const OperationContext &context);
[[nodiscard]] std::vector<std::filesystem::path> collect_generated_hds_files(const std::filesystem::path &output_dir);
[[nodiscard]] std::string format_staged_item_display_name(std::string_view header_name,
                                                          std::optional<std::string_view> program_name,
                                                          std::string_view fallback_volume_name);

[[nodiscard]] Result<void> index_items_from_hds(const std::filesystem::path &hds_path, std::size_t source_image_index,
                                                const OperationContext &context, std::size_t &next_volume_index,
                                                std::size_t &next_item_index,
                                                std::vector<StagedConvertWithMossItem> &all_items,
                                                std::vector<std::string> &warnings);
[[nodiscard]] Json staged_item_json(const StagedConvertWithMossItem &item);

[[nodiscard]] Result<void> bind_import_operation(OperationRegistry &registry, const Sandbox &sandbox,
                                                 UploadStore &uploads, ConvertWithMossStagingStore &staging_store,
                                                 ConvertWithMossRuntimeProvider runtime_provider);

[[nodiscard]] Result<void> bind_export_operation(OperationRegistry &registry, const Sandbox &sandbox,
                                                 ImageSessionManager &images, DownloadArchiveStore &downloads,
                                                 ConvertWithMossRuntimeProvider runtime_provider);

} // namespace axk::app::convert_with_moss_internal
