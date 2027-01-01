#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "axklib/application/contracts.hpp"
#include "axklib/io.hpp"

namespace axk::app {

enum class ConvertWithMossMode : std::uint8_t { auto_detect, custom, disabled };
enum class ConvertWithMossStatus : std::uint8_t { available, unavailable, unsupported_version, disabled, error };
enum class ConvertWithMossDetectionSource : std::uint8_t { auto_detected, custom, cli_override, none };

struct ConvertWithMossFormatDescriptor {
    std::string id;
    std::string label;
    std::string group;

    friend bool operator==(const ConvertWithMossFormatDescriptor &, const ConvertWithMossFormatDescriptor &) = default;
};

struct ConvertWithMossProgress {
    std::uint8_t percent{};
    std::string phase;
    std::string detail;

    friend bool operator==(const ConvertWithMossProgress &, const ConvertWithMossProgress &) = default;
};

struct ConvertWithMossInspectionResult {
    ConvertWithMossStatus status{ConvertWithMossStatus::unavailable};
    ConvertWithMossDetectionSource detection_source{ConvertWithMossDetectionSource::none};
    std::optional<std::filesystem::path> resolved_executable;
    std::optional<std::string> version;
    bool supports_a_series_import{};
    bool supports_a_series_export{};
    std::string status_message;
    std::vector<ConvertWithMossFormatDescriptor> import_source_formats;
    std::vector<ConvertWithMossFormatDescriptor> export_destination_formats;
};

struct ConvertWithMossResolutionInput {
    ConvertWithMossMode mode{ConvertWithMossMode::auto_detect};
    std::optional<std::filesystem::path> configured_executable;
    std::optional<std::filesystem::path> cli_override_executable;
    std::filesystem::path inspection_scratch_root;
};

[[nodiscard]] std::string_view convert_with_moss_mode_name(ConvertWithMossMode mode) noexcept;
[[nodiscard]] std::string_view convert_with_moss_status_name(ConvertWithMossStatus status) noexcept;
[[nodiscard]] std::string_view convert_with_moss_detection_source_name(ConvertWithMossDetectionSource source) noexcept;
[[nodiscard]] std::optional<ConvertWithMossMode> parse_convert_with_moss_mode(std::string_view value) noexcept;

[[nodiscard]] std::optional<std::string> parse_convert_with_moss_version(std::string_view output);
[[nodiscard]] bool is_convert_with_moss_version_supported(std::string_view version) noexcept;
[[nodiscard]] std::vector<std::string> parse_convert_with_moss_allowed_formats(std::string_view output);
[[nodiscard]] std::optional<ConvertWithMossProgress> parse_convert_with_moss_progress_line(std::string_view line);
[[nodiscard]] ConvertWithMossFormatDescriptor describe_convert_with_moss_format(std::string_view id);

[[nodiscard]] std::filesystem::path normalize_convert_with_moss_executable_path(const std::filesystem::path &path);
[[nodiscard]] std::vector<std::filesystem::path> candidate_convert_with_moss_paths();

[[nodiscard]] ConvertWithMossInspectionResult
inspect_convert_with_moss(const ConvertWithMossResolutionInput &input, const axk::CancellationToken &cancellation = {});
[[nodiscard]] ConvertWithMossInspectionResult
inspect_convert_with_moss_executable(const std::filesystem::path &executable, ConvertWithMossDetectionSource source,
                                     const std::filesystem::path &inspection_scratch_root,
                                     const axk::CancellationToken &cancellation = {});

} // namespace axk::app
