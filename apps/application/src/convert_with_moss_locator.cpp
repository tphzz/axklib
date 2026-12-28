#include "axklib/application/convert_with_moss.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "axklib/application/external_process.hpp"
#include "axklib/application/secure_random.hpp"
#include "axklib/utf8.hpp"
#include "directory_cleanup.hpp"
#include "private_storage.hpp"

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace axk::app {
namespace {

constexpr auto kInspectionTimeout = std::chrono::seconds{15};
constexpr std::string_view kFormatQuerySentinel = "__axklib_format_query__";

std::optional<std::string> read_env_var(const char *name) {
#if defined(_WIN32)
    std::wstring wide_name;
    for (const char *p = name; *p != '\0'; ++p)
        wide_name.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    wchar_t *buffer = nullptr;
    std::size_t size = 0;
    if (_wdupenv_s(&buffer, &size, wide_name.c_str()) != 0 || buffer == nullptr)
        return std::nullopt;
    const std::string value = axk::text::path_to_utf8(std::filesystem::path{buffer});
    std::free(buffer);
    if (value.empty())
        return std::nullopt;
    return value;
#else
    const char *raw = std::getenv(name);
    if (raw == nullptr || *raw == '\0')
        return std::nullopt;
    return std::string{raw};
#endif
}

bool is_executable_regular_file(const std::filesystem::path &path) {
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status))
        return false;
#if defined(_WIN32)
    return true;
#else
    const std::string utf8 = axk::text::path_to_utf8(path);
    return ::access(utf8.c_str(), X_OK) == 0;
#endif
}

std::vector<ExternalProcessEnvironmentOverride> headless_inspection_environment() {
    std::vector<ExternalProcessEnvironmentOverride> env;
#if !defined(_WIN32)
    // Ensure JavaFX/AWT never attempts to connect to an X11 display during headless CLI calls.
    env.push_back(ExternalProcessEnvironmentOverride{"DISPLAY", std::nullopt});
#endif
    return env;
}

std::vector<ConvertWithMossFormatDescriptor> build_format_descriptors(const std::vector<std::string> &ids) {
    std::vector<ConvertWithMossFormatDescriptor> descriptors;
    descriptors.reserve(ids.size());
    for (const auto &id : ids) {
        if (id == "aseries")
            continue;
        descriptors.push_back(describe_convert_with_moss_format(id));
    }
    std::ranges::sort(descriptors, [](const auto &left, const auto &right) {
        if (left.group != right.group) {
            if (left.group == "Other")
                return false;
            if (right.group == "Other")
                return true;
            return left.group < right.group;
        }
        if (left.label != right.label)
            return left.label < right.label;
        return left.id < right.id;
    });
    return descriptors;
}

Result<std::filesystem::path> make_inspection_directory(const std::filesystem::path &scratch_root) {
    std::error_code ec;
    std::filesystem::path base = scratch_root;
    if (base.empty()) {
        base = std::filesystem::temp_directory_path(ec);
        if (ec || base.empty()) {
            return std::unexpected(
                Error{"private_storage_unavailable", "Temporary directory is unavailable for ConvertWithMoss check."});
        }
    } else {
        const auto root_st = std::filesystem::symlink_status(base, ec);
        if (ec || !std::filesystem::exists(root_st)) {
            if (auto made = detail::prepare_private_directory(base); !made)
                return std::unexpected(made.error());
        } else if (std::filesystem::is_symlink(root_st) || !std::filesystem::is_directory(root_st)) {
            return std::unexpected(
                Error{"private_storage_unavailable", "ConvertWithMoss staging path is not a local directory."});
        }
    }
    auto token = secure_random_hex(12U);
    if (!token)
        return std::unexpected(token.error());
    auto dir = base / ("cwm-inspect-" + *token);
    if (auto made = detail::prepare_private_directory(dir); !made)
        return std::unexpected(made.error());
    return dir;
}

std::vector<std::filesystem::path> search_path_executables(std::initializer_list<std::string_view> names) {
    std::vector<std::filesystem::path> results;
    const auto path_env = read_env_var("PATH");
    if (!path_env)
        return results;
#if defined(_WIN32)
    constexpr char delimiter = ';';
#else
    constexpr char delimiter = ':';
#endif
    std::size_t pos = 0;
    while (pos <= path_env->size()) {
        const auto sep = path_env->find(delimiter, pos);
        const auto segment = sep == std::string::npos ? std::string_view{*path_env}.substr(pos)
                                                      : std::string_view{*path_env}.substr(pos, sep - pos);
        if (!segment.empty()) {
            if (auto dir = axk::text::path_from_utf8(segment); dir) {
                for (const auto name : names) {
                    if (auto name_path = axk::text::path_from_utf8(name); name_path)
                        results.push_back(*dir / *name_path);
                }
            }
        }
        if (sep == std::string::npos)
            break;
        pos = sep + 1U;
    }
    return results;
}

} // namespace

std::filesystem::path normalize_convert_with_moss_executable_path(const std::filesystem::path &path) {
    if (path.empty())
        return {};
    std::filesystem::path clean = path.lexically_normal();
    while (clean.has_filename() && clean.filename().empty() && clean != clean.root_path())
        clean = clean.parent_path();
    std::error_code ec;
#if defined(__APPLE__)
    {
        auto ext = axk::text::path_to_utf8(clean.extension());
        std::ranges::transform(ext, ext.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (ext == ".app" && std::filesystem::is_directory(clean, ec)) {
            const auto bundle_binary = clean / "Contents" / "MacOS" / "ConvertWithMoss";
            if (std::filesystem::is_regular_file(bundle_binary, ec))
                return bundle_binary;
        }
    }
#elif defined(_WIN32)
    if (std::filesystem::is_directory(clean, ec)) {
        const auto cli = clean / "ConvertWithMossCLI.exe";
        if (std::filesystem::is_regular_file(cli, ec))
            return cli;
        const auto gui = clean / "ConvertWithMoss.exe";
        if (std::filesystem::is_regular_file(gui, ec))
            return gui;
    }
    auto filename = axk::text::path_to_utf8(clean.filename());
    std::ranges::transform(filename, filename.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (filename == "convertwithmoss.exe") {
        const auto sibling_cli = clean.parent_path() / "ConvertWithMossCLI.exe";
        if (std::filesystem::is_regular_file(sibling_cli, ec))
            return sibling_cli;
    }
#else
    if (std::filesystem::is_directory(clean, ec)) {
        const auto direct = clean / "ConvertWithMoss";
        if (std::filesystem::is_regular_file(direct, ec))
            return direct;
        const auto nested = clean / "bin" / "ConvertWithMoss";
        if (std::filesystem::is_regular_file(nested, ec))
            return nested;
    }
#endif
    return clean;
}

std::vector<std::filesystem::path> candidate_convert_with_moss_paths() {
    std::vector<std::filesystem::path> raw_candidates;
#if defined(_WIN32)
    for (const char *env_name : {"ProgramFiles", "ProgramFiles(x86)"}) {
        if (auto root = read_env_var(env_name); root) {
            if (auto root_path = axk::text::path_from_utf8(*root); root_path) {
                raw_candidates.push_back(*root_path / "ConvertWithMoss" / "ConvertWithMossCLI.exe");
                raw_candidates.push_back(*root_path / "ConvertWithMoss" / "ConvertWithMoss.exe");
            }
        }
    }
    if (auto local_app = read_env_var("LOCALAPPDATA"); local_app) {
        if (auto base = axk::text::path_from_utf8(*local_app); base) {
            raw_candidates.push_back(*base / "Programs" / "ConvertWithMoss" / "ConvertWithMossCLI.exe");
            raw_candidates.push_back(*base / "Programs" / "ConvertWithMoss" / "ConvertWithMoss.exe");
            raw_candidates.push_back(*base / "ConvertWithMoss" / "ConvertWithMossCLI.exe");
        }
    }
    for (auto &from_path : search_path_executables({"ConvertWithMossCLI.exe", "ConvertWithMoss.exe"}))
        raw_candidates.push_back(std::move(from_path));
#elif defined(__APPLE__)
    raw_candidates.emplace_back("/Applications/ConvertWithMoss.app/Contents/MacOS/ConvertWithMoss");
    if (auto home = read_env_var("HOME"); home) {
        if (auto home_path = axk::text::path_from_utf8(*home); home_path) {
            raw_candidates.push_back(*home_path / "Applications" / "ConvertWithMoss.app" / "Contents" / "MacOS" /
                                     "ConvertWithMoss");
        }
    }
    raw_candidates.emplace_back("/opt/homebrew/bin/ConvertWithMoss");
    raw_candidates.emplace_back("/usr/local/bin/ConvertWithMoss");
    for (auto &from_path : search_path_executables({"ConvertWithMoss"}))
        raw_candidates.push_back(std::move(from_path));
#else
    raw_candidates.emplace_back("/opt/convertwithmoss/bin/ConvertWithMoss");
    raw_candidates.emplace_back("/usr/bin/ConvertWithMoss");
    raw_candidates.emplace_back("/usr/local/bin/ConvertWithMoss");
    if (auto home = read_env_var("HOME"); home) {
        if (auto home_path = axk::text::path_from_utf8(*home); home_path)
            raw_candidates.push_back(*home_path / ".local" / "bin" / "ConvertWithMoss");
    }
    for (auto &from_path : search_path_executables({"ConvertWithMoss"}))
        raw_candidates.push_back(std::move(from_path));
#endif

    std::vector<std::filesystem::path> deduped;
    std::set<std::string> seen;
    for (const auto &candidate : raw_candidates) {
        const auto normalized = normalize_convert_with_moss_executable_path(candidate);
        const std::string key = axk::text::path_to_utf8(normalized);
        if (!key.empty() && seen.insert(key).second)
            deduped.push_back(normalized);
    }
    return deduped;
}

ConvertWithMossInspectionResult
inspect_convert_with_moss_executable(const std::filesystem::path &executable, ConvertWithMossDetectionSource source,
                                     const std::filesystem::path &inspection_scratch_root,
                                     const axk::CancellationToken &cancellation) {
    ConvertWithMossInspectionResult result;
    result.detection_source = source;

    const auto normalized = normalize_convert_with_moss_executable_path(executable);
    if (!is_executable_regular_file(normalized)) {
        result.status = ConvertWithMossStatus::unavailable;
        result.status_message = "ConvertWithMoss executable was not found or is not executable.";
        return result;
    }

    std::error_code ec;
    const auto canonical = std::filesystem::weakly_canonical(normalized, ec);
    result.resolved_executable = ec ? normalized : canonical;

    const auto env = headless_inspection_environment();

    ExternalProcessRequest version_req;
    version_req.executable = *result.resolved_executable;
    version_req.arguments = {"--version"};
    version_req.environment_overrides = env;
    version_req.timeout = kInspectionTimeout;
    auto version_run = run_external_process(version_req, cancellation);
    if (!version_run) {
        result.status = ConvertWithMossStatus::error;
        result.status_message = version_run.error().message;
        return result;
    }
    if (version_run->cancelled || version_run->timed_out) {
        result.status = ConvertWithMossStatus::error;
        result.status_message =
            version_run->timed_out ? "Timed out while checking ConvertWithMoss version." : "Version check cancelled.";
        return result;
    }
    const std::string combined_version = version_run->stdout_text + "\n" + version_run->stderr_text;
    auto version = parse_convert_with_moss_version(combined_version);
    if (!version) {
        result.status = ConvertWithMossStatus::error;
        result.status_message = "Selected executable did not report a ConvertWithMoss version.";
        return result;
    }
    result.version = std::move(*version);
    if (!is_convert_with_moss_version_supported(*result.version)) {
        result.status = ConvertWithMossStatus::unsupported_version;
        result.status_message =
            "ConvertWithMoss " + *result.version + " is unsupported (requires version 22.2.0 or newer).";
        return result;
    }

    auto inspect_dir_result = make_inspection_directory(inspection_scratch_root);
    if (!inspect_dir_result) {
        result.status = ConvertWithMossStatus::error;
        result.status_message = inspect_dir_result.error().message;
        return result;
    }
    const auto inspect_dir = std::move(*inspect_dir_result);
    file_operations_internal::DirectoryCleanup inspect_cleanup{inspect_dir};
    const std::string inspect_dir_utf8 = axk::text::path_to_utf8(inspect_dir);

    ExternalProcessRequest src_req;
    src_req.executable = *result.resolved_executable;
    src_req.arguments = {"-s",
                         std::string{kFormatQuerySentinel},
                         "-d",
                         std::string{kFormatQuerySentinel},
                         inspect_dir_utf8,
                         inspect_dir_utf8};
    src_req.environment_overrides = env;
    src_req.timeout = kInspectionTimeout;
    auto src_run = run_external_process(src_req, cancellation);
    if (!src_run || src_run->timed_out || src_run->cancelled) {
        result.status = ConvertWithMossStatus::error;
        result.status_message = "Failed to query supported source formats from ConvertWithMoss.";
        return result;
    }
    const auto source_ids = parse_convert_with_moss_allowed_formats(src_run->stdout_text + "\n" + src_run->stderr_text);
    if (source_ids.empty()) {
        result.status = ConvertWithMossStatus::error;
        result.status_message = "ConvertWithMoss did not report any supported source formats.";
        return result;
    }

    const bool has_aseries_source = std::ranges::find(source_ids, "aseries") != source_ids.end();
    const std::string query_source = has_aseries_source ? std::string{"aseries"} : source_ids.front();

    ExternalProcessRequest dst_req;
    dst_req.executable = *result.resolved_executable;
    dst_req.arguments = {
        "-s", query_source, "-d", std::string{kFormatQuerySentinel}, inspect_dir_utf8, inspect_dir_utf8};
    dst_req.environment_overrides = env;
    dst_req.timeout = kInspectionTimeout;
    auto dst_run = run_external_process(dst_req, cancellation);
    if (!dst_run || dst_run->timed_out || dst_run->cancelled) {
        result.status = ConvertWithMossStatus::error;
        result.status_message = "Failed to query supported destination formats from ConvertWithMoss.";
        return result;
    }
    const auto dest_ids = parse_convert_with_moss_allowed_formats(dst_run->stdout_text + "\n" + dst_run->stderr_text);
    if (dest_ids.empty()) {
        result.status = ConvertWithMossStatus::error;
        result.status_message = "ConvertWithMoss did not report any supported destination formats.";
        return result;
    }

    const bool has_aseries_destination = std::ranges::find(dest_ids, "aseries") != dest_ids.end();
    result.supports_a_series_import = has_aseries_destination;
    result.supports_a_series_export = has_aseries_source;

    if (!result.supports_a_series_import && !result.supports_a_series_export) {
        result.status = ConvertWithMossStatus::unsupported_version;
        result.status_message = "ConvertWithMoss " + *result.version +
                                " does not support Yamaha A-Series (requires 'aseries' format support).";
        return result;
    }

    if (result.supports_a_series_import)
        result.import_source_formats = build_format_descriptors(source_ids);
    if (result.supports_a_series_export)
        result.export_destination_formats = build_format_descriptors(dest_ids);

    result.status = ConvertWithMossStatus::available;
    result.status_message = "ConvertWithMoss " + *result.version + " ready (" +
                            std::to_string(result.import_source_formats.size()) + " import, " +
                            std::to_string(result.export_destination_formats.size()) + " export formats).";
    return result;
}

ConvertWithMossInspectionResult inspect_convert_with_moss(const ConvertWithMossResolutionInput &input,
                                                          const axk::CancellationToken &cancellation) {
    if (input.cli_override_executable.has_value() && !input.cli_override_executable->empty()) {
        return inspect_convert_with_moss_executable(*input.cli_override_executable,
                                                    ConvertWithMossDetectionSource::cli_override,
                                                    input.inspection_scratch_root, cancellation);
    }
    if (input.mode == ConvertWithMossMode::disabled) {
        ConvertWithMossInspectionResult disabled;
        disabled.status = ConvertWithMossStatus::disabled;
        disabled.detection_source = ConvertWithMossDetectionSource::none;
        disabled.status_message = "ConvertWithMoss integration is disabled.";
        return disabled;
    }
    if (input.mode == ConvertWithMossMode::custom) {
        if (!input.configured_executable.has_value() || input.configured_executable->empty()) {
            ConvertWithMossInspectionResult missing;
            missing.status = ConvertWithMossStatus::unavailable;
            missing.detection_source = ConvertWithMossDetectionSource::custom;
            missing.status_message = "No custom ConvertWithMoss executable path is configured.";
            return missing;
        }
        return inspect_convert_with_moss_executable(*input.configured_executable,
                                                    ConvertWithMossDetectionSource::custom,
                                                    input.inspection_scratch_root, cancellation);
    }

    std::optional<ConvertWithMossInspectionResult> first_unsupported;
    for (const auto &candidate : candidate_convert_with_moss_paths()) {
        if (!is_executable_regular_file(candidate))
            continue;
        auto inspected = inspect_convert_with_moss_executable(candidate, ConvertWithMossDetectionSource::auto_detected,
                                                              input.inspection_scratch_root, cancellation);
        if (inspected.status == ConvertWithMossStatus::available)
            return inspected;
        if (inspected.status == ConvertWithMossStatus::unsupported_version && !first_unsupported)
            first_unsupported = std::move(inspected);
    }
    if (first_unsupported)
        return std::move(*first_unsupported);

    ConvertWithMossInspectionResult not_found;
    not_found.status = ConvertWithMossStatus::unavailable;
    not_found.detection_source = ConvertWithMossDetectionSource::none;
    not_found.status_message = "ConvertWithMoss was not found automatically. Configure a custom path in Settings.";
    return not_found;
}

} // namespace axk::app
