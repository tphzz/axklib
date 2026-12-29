#include "convert_with_moss_operations_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#include "axklib/package.hpp"
#include "axklib/utf8.hpp"
#include "directory_cleanup.hpp"
#include "package_operations_internal.hpp"
#include "private_storage.hpp"

namespace axk::app::convert_with_moss_internal {
namespace {

using package_operations_internal::operation_error;

struct PreparedImportInputs {
    std::vector<std::filesystem::path> source_paths;
    std::vector<UploadLease> upload_leases;
    std::string default_library_source_name;
    std::optional<std::filesystem::path> temporary_upload_input_dir;
};

bool has_hds_extension(const std::filesystem::path &path) {
    auto ext = axk::text::path_to_utf8(path.extension());
    std::ranges::transform(ext, ext.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return ext == ".hds" || ext == ".hda";
}

bool is_valid_library_name(std::string_view value) noexcept {
    if (value.empty() || value.size() > 64U)
        return false;
    if (value == "." || value == "..")
        return false;
    const auto first = static_cast<unsigned char>(value.front());
    const auto last = static_cast<unsigned char>(value.back());
    if (first == '-' || first == '.' || std::isspace(first) != 0 || last == '.' || std::isspace(last) != 0)
        return false;
    if (!axk::text::is_valid_utf8(value))
        return false;
    const bool has_forbidden = std::ranges::any_of(value, [](char ch) {
        const auto byte = static_cast<unsigned char>(ch);
        return byte < 0x20U || byte == 0x7FU || ch == '/' || ch == '\\' || ch == '<' || ch == '>' || ch == ':' ||
               ch == '"' || ch == '|' || ch == '?' || ch == '*';
    });
    if (has_forbidden || is_windows_reserved_basename(value))
        return false;
    return true;
}

std::string derive_library_name(std::string_view raw_source_name) {
    std::string cleaned = safe_filename_component(raw_source_name, "Converted");
    while (!cleaned.empty() && (cleaned.front() == '-' || cleaned.front() == ' ' || cleaned.front() == '.'))
        cleaned.erase(cleaned.begin());
    if (cleaned.size() > 64U) {
        std::size_t end = 64U;
        while (end > 0U && (static_cast<unsigned char>(cleaned[end]) & 0xC0U) == 0x80U)
            --end;
        cleaned.resize(end);
    }
    while (!cleaned.empty() && (cleaned.back() == ' ' || cleaned.back() == '.'))
        cleaned.pop_back();
    if (cleaned.empty() || !is_valid_library_name(cleaned))
        return "Converted";
    return cleaned;
}

std::string source_stem_from_path(const std::filesystem::path &path) {
    std::filesystem::path normalized = path.lexically_normal();
    if (normalized.filename().empty() && normalized.has_parent_path())
        normalized = normalized.parent_path();
    std::error_code ec;
    const auto st = std::filesystem::status(normalized, ec);
    if (!ec && std::filesystem::is_directory(st))
        return axk::text::path_to_utf8(normalized.filename());
    return axk::text::path_to_utf8(normalized.stem());
}

std::string sanitize_upload_extension(std::string_view raw_ext) {
    if (raw_ext.empty() || raw_ext.front() != '.')
        return {};
    std::string out = ".";
    for (const char ch : raw_ext.substr(1U)) {
        const auto byte = static_cast<unsigned char>(ch);
        if (std::isalnum(byte) != 0 || ch == '_' || ch == '-') {
            out.push_back(ch);
            if (out.size() >= 16U)
                break;
        }
    }
    return out.size() > 1U ? out : std::string{};
}

Result<void> link_or_copy_file(const std::filesystem::path &source, const std::filesystem::path &destination) {
    std::error_code ec;
    std::filesystem::create_hard_link(source, destination, ec);
    if (!ec)
        return {};
    ec.clear();
    std::filesystem::copy_file(source, destination, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
        return std::unexpected(operation_error("external_tool_execution_failed",
                                               "Failed to stage uploaded source file for ConvertWithMoss."));
    return {};
}

Result<PreparedImportInputs> prepare_import_inputs(const Json &source, const OperationContext &context,
                                                   const Sandbox &sandbox, UploadStore &uploads,
                                                   const ConvertWithMossRuntimeConfig &runtime,
                                                   const std::filesystem::path &run_dir) {
    PreparedImportInputs prepared;
    try {
        if (!source.is_object())
            return std::unexpected(operation_error("invalid_request", "source must be an object"));
        const auto kind = source.at("kind").get<std::string>();
        if (kind == "WORKSPACE_FILE") {
            const auto &ref = source.at("fileRef");
            const FileRef file_ref{ref.at("rootId").get<std::string>(), ref.at("relativePath").get<std::string>()};
            auto resolved = sandbox.resolve_file(file_ref);
            if (!resolved)
                return std::unexpected(resolved.error());
            prepared.default_library_source_name = source_stem_from_path(*resolved);
            prepared.source_paths.push_back(std::move(*resolved));
            return prepared;
        }
        if (kind == "WORKSPACE_DIRECTORY") {
            const auto &ref = source.at("directoryRef");
            const DirectoryRef dir_ref{ref.at("rootId").get<std::string>(), ref.at("relativePath").get<std::string>()};
            auto resolved = sandbox.resolve_directory(dir_ref);
            if (!resolved)
                return std::unexpected(resolved.error());
            prepared.default_library_source_name = source_stem_from_path(*resolved);
            prepared.source_paths.push_back(std::move(*resolved));
            return prepared;
        }
        if (kind == "UPLOADS") {
            const auto &refs = source.at("uploadRefs");
            if (!refs.is_array() || refs.empty() || refs.size() > 256U)
                return std::unexpected(operation_error("invalid_request", "uploadRefs must contain 1 to 256 items"));
            const auto input_dir = run_dir / "input";
            if (auto made = detail::prepare_private_directory(input_dir); !made)
                return std::unexpected(made.error());
            prepared.temporary_upload_input_dir = input_dir;
            std::set<std::string, std::less<>> used_names;
            for (const auto &ref_value : refs) {
                const UploadRef upload_ref{ref_value.at("uploadId").get<std::string>()};
                auto snapshot = uploads.inspect(upload_ref, context.owner_id);
                if (!snapshot)
                    return std::unexpected(snapshot.error());
                if (snapshot->state != UploadState::ready)
                    return std::unexpected(operation_error("upload_not_ready", "Upload is not ready for import."));
                auto lease = uploads.lease(upload_ref, context.owner_id);
                if (!lease)
                    return std::unexpected(lease.error());
                const std::filesystem::path raw_name = axk::text::path_from_utf8(snapshot->filename).value_or("source");
                const auto stem = safe_filename_component(axk::text::path_to_utf8(raw_name.stem()), "source");
                if (prepared.default_library_source_name.empty())
                    prepared.default_library_source_name = stem;
                const auto ext = sanitize_upload_extension(axk::text::path_to_utf8(raw_name.extension()));
                std::string candidate = stem + ext;
                for (std::size_t suffix = 2U; !used_names.insert(candidate).second; ++suffix)
                    candidate = stem + " (" + std::to_string(suffix) + ")" + ext;
                auto target_name = axk::text::path_from_utf8(candidate);
                if (!target_name)
                    return std::unexpected(operation_error("invalid_request", "Upload filename is not valid UTF-8"));
                if (auto staged = link_or_copy_file(lease->path(), input_dir / *target_name); !staged)
                    return std::unexpected(staged.error());
                prepared.upload_leases.push_back(std::move(*lease));
            }
            prepared.source_paths.push_back(input_dir);
            return prepared;
        }
        if (kind == "LOCAL_HOST_PATHS") {
            if (!runtime.allow_local_host_paths || context.owner_id != "loopback") {
                return std::unexpected(
                    operation_error("external_tool_configuration_restricted",
                                    "Local host path imports are restricted to local loopback desktop sessions."));
            }
            const auto &paths = source.at("localPaths");
            if (!paths.is_array() || paths.empty() || paths.size() > 256U)
                return std::unexpected(operation_error("invalid_request", "localPaths must contain 1 to 256 entries"));
            for (const auto &entry : paths) {
                const auto raw_utf8 = entry.get<std::string>();
                auto parsed = axk::text::path_from_utf8(raw_utf8);
                if (!parsed || !parsed->is_absolute()) {
                    return std::unexpected(
                        operation_error("invalid_request", "Every local host path must be an absolute UTF-8 path."));
                }
                std::error_code ec;
                const auto st = std::filesystem::status(*parsed, ec);
                if (ec || (!std::filesystem::is_regular_file(st) && !std::filesystem::is_directory(st))) {
                    return std::unexpected(
                        operation_error("entry_not_found", "Selected local path does not exist or is inaccessible."));
                }
                const auto canonical = std::filesystem::canonical(*parsed, ec);
                if (ec) {
                    return std::unexpected(
                        operation_error("entry_not_found", "Selected local path could not be resolved."));
                }
                if (prepared.default_library_source_name.empty())
                    prepared.default_library_source_name = source_stem_from_path(canonical);
                prepared.source_paths.push_back(canonical);
            }
            return prepared;
        }
        return std::unexpected(operation_error("invalid_request", "Unsupported ConvertWithMoss import source kind."));
    } catch (const Json::exception &) {
        return std::unexpected(operation_error("invalid_request", "ConvertWithMoss import source is malformed."));
    }
}

std::tuple<std::string, bool, std::uint64_t> split_trailing_copy_number(std::string_view stem) {
    const auto space = stem.rfind(' ');
    if (space != std::string_view::npos && space > 0U && space + 1U < stem.size()) {
        const auto tail = stem.substr(space + 1U);
        if (tail.size() <= 9U && std::ranges::all_of(tail, [](char ch) { return ch >= '0' && ch <= '9'; })) {
            std::uint64_t num = 0U;
            for (const char ch : tail)
                num = num * 10U + static_cast<std::uint64_t>(ch - '0');
            return {std::string{stem.substr(0U, space)}, true, num};
        }
    }
    return {std::string{stem}, false, 0U};
}

} // namespace

std::vector<std::filesystem::path> collect_generated_hds_files(const std::filesystem::path &output_dir) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it{output_dir, ec}, end; !ec && it != end; it.increment(ec)) {
        std::error_code entry_ec;
        if (it->is_regular_file(entry_ec) && !entry_ec && has_hds_extension(it->path()))
            files.push_back(it->path());
    }
    std::ranges::sort(files, [](const auto &left, const auto &right) {
        const auto left_parent = axk::text::path_to_utf8(left.parent_path());
        const auto right_parent = axk::text::path_to_utf8(right.parent_path());
        if (left_parent != right_parent)
            return left_parent < right_parent;
        const auto left_stem = axk::text::path_to_utf8(left.stem());
        const auto right_stem = axk::text::path_to_utf8(right.stem());
        const auto left_key = split_trailing_copy_number(left_stem);
        const auto right_key = split_trailing_copy_number(right_stem);
        if (left_key != right_key)
            return left_key < right_key;
        return axk::text::path_to_utf8(left.filename()) < axk::text::path_to_utf8(right.filename());
    });
    return files;
}

Result<void> bind_import_operation(OperationRegistry &registry, const Sandbox &sandbox, UploadStore &uploads,
                                   ConvertWithMossStagingStore &staging_store,
                                   ConvertWithMossRuntimeProvider runtime_provider) {
    if (!registry.is_implemented("convert_with_moss.import")) {
        auto bound = registry.bind(
            "convert_with_moss.import",
            [&sandbox, &uploads, &staging_store, provider = std::move(runtime_provider)](
                const Json &input, const OperationContext &context) -> Result<Json> {
                std::string source_format;
                std::string sample_output = "STEREO";
                std::optional<std::string> library_name;
                Json source_json;
                try {
                    source_format = input.at("sourceFormat").get<std::string>();
                    source_json = input.at("source");
                    if (input.contains("sampleOutput") && !input.at("sampleOutput").is_null())
                        sample_output = input.at("sampleOutput").get<std::string>();
                    if (input.contains("libraryName") && !input.at("libraryName").is_null()) {
                        auto candidate = input.at("libraryName").get<std::string>();
                        if (!candidate.empty())
                            library_name = std::move(candidate);
                    }
                } catch (const Json::exception &) {
                    return std::unexpected(
                        operation_error("invalid_request", "ConvertWithMoss import request is malformed."));
                }

                if (sample_output != "STEREO" && sample_output != "EFFECT1") {
                    return std::unexpected(
                        operation_error("invalid_request", "sampleOutput must be STEREO or EFFECT1."));
                }
                if (library_name && !is_valid_library_name(*library_name)) {
                    return std::unexpected(
                        operation_error("invalid_request",
                                        "libraryName must be 1 to 64 safe filename characters without path separators "
                                        "or leading hyphens."));
                }

                report_percent(context, axk::ProgressPhase::reading, 0U, "Preparing ConvertWithMoss");
                emit_job_output(context, JobOutputStream::stdout_stream, "[axklib] Preparing ConvertWithMoss…");

                auto runtime = provider(context.cancellation);
                if (!runtime)
                    return std::unexpected(runtime.error());
                if (runtime->inspection.status != ConvertWithMossStatus::available ||
                    !runtime->inspection.supports_a_series_import || !runtime->inspection.resolved_executable) {
                    return std::unexpected(operation_error("external_tool_unavailable",
                                                           runtime->inspection.status_message.empty()
                                                               ? "ConvertWithMoss is not available for A-Series import."
                                                               : runtime->inspection.status_message));
                }
                const bool format_supported =
                    std::ranges::any_of(runtime->inspection.import_source_formats,
                                        [&](const auto &desc) { return desc.id == source_format; });
                if (!format_supported) {
                    return std::unexpected(operation_error("unsupported_external_format",
                                                           "ConvertWithMoss does not support import source format '" +
                                                               source_format + "'."));
                }

                if (source_json.is_object() && source_json.value("kind", std::string{}) == "LOCAL_HOST_PATHS" &&
                    (!runtime->allow_local_host_paths || context.owner_id != "loopback")) {
                    return std::unexpected(
                        operation_error("external_tool_configuration_restricted",
                                        "Local host path imports are restricted to local loopback desktop sessions."));
                }

                auto run_dir = create_run_directory(runtime->staging_directory, "cwm-import-");
                if (!run_dir)
                    return std::unexpected(run_dir.error());
                file_operations_internal::DirectoryCleanup cleanup{*run_dir};

                const auto output_dir = *run_dir / "output";
                if (auto made = detail::prepare_private_directory(output_dir); !made)
                    return std::unexpected(made.error());

                report_percent(context, axk::ProgressPhase::reading, 0U, "Preparing source for ConvertWithMoss");
                emit_job_output(context, JobOutputStream::stdout_stream,
                                "[axklib] Preparing source for ConvertWithMoss…");
                auto prepared = prepare_import_inputs(source_json, context, sandbox, uploads, *runtime, *run_dir);
                if (!prepared)
                    return std::unexpected(prepared.error());

                const std::string effective_library_name =
                    library_name ? *library_name : derive_library_name(prepared->default_library_source_name);

                std::vector<std::string> warnings;
                const std::string sample_out_param = sample_output == "EFFECT1" ? "effect1" : "stereo";
                const std::size_t input_count = prepared->source_paths.size();
                for (std::size_t idx = 0U; idx < input_count; ++idx) {
                    const auto item_output =
                        input_count == 1U ? output_dir : (output_dir / ("src-" + std::to_string(idx + 1U)));
                    if (input_count > 1U) {
                        if (auto made = detail::prepare_private_directory(item_output); !made)
                            return std::unexpected(made.error());
                    }
                    const std::size_t start_pct = (idx * 85U) / input_count;
                    const std::size_t end_pct = ((idx + 1U) * 85U) / input_count;
                    const std::string item_library_name =
                        input_count == 1U
                            ? effective_library_name
                            : (library_name ? *library_name
                                            : derive_library_name(source_stem_from_path(prepared->source_paths[idx])));

                    RunConversionRequest cli_req;
                    cli_req.executable = *runtime->inspection.resolved_executable;
                    cli_req.arguments = {"-P",
                                         "-s",
                                         source_format,
                                         "-d",
                                         "aseries",
                                         "-p",
                                         "ASeriesOutputFormat=image",
                                         "-p",
                                         "ASeriesSampleOutput=" + sample_out_param,
                                         "-l",
                                         item_library_name,
                                         axk::text::path_to_utf8(prepared->source_paths[idx]),
                                         axk::text::path_to_utf8(item_output)};
                    cli_req.command_summary = "[axklib] Running ConvertWithMoss (-s " + source_format +
                                              " -d aseries -l " + item_library_name + ")";
                    cli_req.progress_phase = axk::ProgressPhase::writing;
                    cli_req.progress_start = start_pct;
                    cli_req.progress_end = end_pct;
                    cli_req.default_label = "Converting with ConvertWithMoss";

                    auto outcome = run_convert_with_moss_cli(cli_req, context);
                    if (!outcome)
                        return std::unexpected(outcome.error());
                    for (auto &w : outcome->warnings) {
                        if (warnings.size() < 32U)
                            warnings.push_back(std::move(w));
                    }
                }
                prepared->upload_leases.clear();
                if (prepared->temporary_upload_input_dir) {
                    std::error_code ignored;
                    std::filesystem::remove_all(*prepared->temporary_upload_input_dir, ignored);
                }

                const auto hds_files = collect_generated_hds_files(output_dir);
                if (hds_files.empty()) {
                    return std::unexpected(
                        operation_error("external_tool_execution_failed",
                                        "ConvertWithMoss completed without producing any A-Series disk image (.hds)."));
                }

                std::uint64_t total_disk_bytes = 0U;
                for (const auto &hds_path : hds_files) {
                    std::error_code ec;
                    const auto sz = std::filesystem::file_size(hds_path, ec);
                    if (!ec) {
                        if (sz > std::numeric_limits<std::uint64_t>::max() - total_disk_bytes) {
                            return std::unexpected(
                                operation_error("staged_import_capacity_exhausted", "Staged import size overflows."));
                        }
                        total_disk_bytes += sz;
                    }
                }

                std::vector<StagedConvertWithMossItem> all_items;
                std::size_t next_volume_index = 1U;
                std::size_t next_item_index = 1U;
                for (std::size_t i = 0U; i < hds_files.size(); ++i) {
                    const std::size_t pct = 85U + ((i * 13U) / hds_files.size());
                    const std::string hds_name = axk::text::path_to_utf8(hds_files[i].filename());
                    report_percent(context, axk::ProgressPhase::validating, pct,
                                   "Inspecting converted image " + hds_name);
                    emit_job_output(context, JobOutputStream::stdout_stream,
                                    "[axklib] Inspecting converted image " + hds_name);
                    if (auto indexed = index_items_from_hds(hds_files[i], i, context, next_volume_index,
                                                            next_item_index, all_items, warnings);
                        !indexed) {
                        return std::unexpected(indexed.error());
                    }
                }

                Json volumes_json = Json::array();
                Json items_json = Json::array();
                for (const auto &item : all_items) {
                    if (item.root_kind == axk::PackageRootKind::volume)
                        volumes_json.push_back(staged_item_json(item));
                    else
                        items_json.push_back(staged_item_json(item));
                }
                if (volumes_json.empty()) {
                    return std::unexpected(
                        operation_error("external_tool_execution_failed",
                                        "ConvertWithMoss did not produce any importable A-Series volumes."));
                }
                if (items_json.empty())
                    items_json = volumes_json;

                StagedConvertWithMossImportData import_data;
                import_data.run_directory = *run_dir;
                import_data.hds_files = hds_files;
                import_data.total_disk_bytes = total_disk_bytes;
                import_data.items = std::move(all_items);

                auto stored = staging_store.store(context.owner_id, std::move(import_data));
                if (!stored)
                    return std::unexpected(stored.error());
                cleanup.release();

                emit_job_output(context, JobOutputStream::stdout_stream,
                                "[axklib] Staged " + std::to_string(items_json.size()) + " items across " +
                                    std::to_string(volumes_json.size()) + " volumes (" +
                                    std::to_string(hds_files.size()) + " .hds).");
                report_percent(context, axk::ProgressPhase::validating, 100U, "Converted volumes ready for review");
                return Json{{"stagedImportId", stored->staged_import_id},
                            {"sourceFormat", source_format},
                            {"libraryName", effective_library_name},
                            {"expiresInSeconds", stored->expires_in_seconds},
                            {"warnings", std::move(warnings)},
                            {"volumes", std::move(volumes_json)},
                            {"items", std::move(items_json)}};
            });
        if (!bound)
            return bound;
    }

    return registry.bind_path_accesses(
        "convert_with_moss.import", [](const Json &input, const OperationContext &) -> Result<std::vector<PathAccess>> {
            std::vector<PathAccess> accesses;
            try {
                const auto &source = input.at("source");
                const auto kind = source.at("kind").get<std::string>();
                if (kind == "WORKSPACE_FILE") {
                    const auto &ref = source.at("fileRef");
                    accesses.push_back(
                        {{ref.at("rootId").get<std::string>(), ref.at("relativePath").get<std::string>()},
                         PathAccessMode::shared});
                } else if (kind == "WORKSPACE_DIRECTORY") {
                    const auto &ref = source.at("directoryRef");
                    accesses.push_back(
                        {{ref.at("rootId").get<std::string>(), ref.at("relativePath").get<std::string>()},
                         PathAccessMode::shared});
                }
            } catch (const Json::exception &) {
                return std::unexpected(
                    operation_error("invalid_request", "ConvertWithMoss import source is malformed."));
            }
            return accesses;
        });
}

} // namespace axk::app::convert_with_moss_internal
