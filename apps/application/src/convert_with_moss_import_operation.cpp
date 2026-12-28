#include "convert_with_moss_operations_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "axklib/catalog.hpp"
#include "axklib/media.hpp"
#include "axklib/package.hpp"
#include "axklib/utf8.hpp"
#include "directory_cleanup.hpp"
#include "package_operations_internal.hpp"
#include "private_storage.hpp"

namespace axk::app::convert_with_moss_internal {
namespace {

using package_operations_internal::core_error;
using package_operations_internal::operation_error;
using package_operations_internal::package_json;
using package_operations_internal::retained_package_bytes;

struct PreparedImportInputs {
    std::vector<std::filesystem::path> source_paths;
    std::vector<UploadLease> upload_leases;
};

bool has_hds_extension(const std::filesystem::path &path) {
    auto ext = axk::text::path_to_utf8(path.extension());
    std::ranges::transform(ext, ext.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return ext == ".hds" || ext == ".hda";
}

bool is_valid_library_name(std::string_view value) noexcept {
    if (value.empty() || value.size() > 64U || value.front() == '-')
        return false;
    return std::ranges::none_of(value, [](unsigned char ch) { return ch < 0x20U || ch == 0x7FU; });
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
            prepared.source_paths.push_back(std::move(*resolved));
            return prepared;
        }
        if (kind == "WORKSPACE_DIRECTORY") {
            const auto &ref = source.at("directoryRef");
            const DirectoryRef dir_ref{ref.at("rootId").get<std::string>(), ref.at("relativePath").get<std::string>()};
            auto resolved = sandbox.resolve_directory(dir_ref);
            if (!resolved)
                return std::unexpected(resolved.error());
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
                prepared.source_paths.push_back(canonical);
            }
            return prepared;
        }
        return std::unexpected(operation_error("invalid_request", "Unsupported ConvertWithMoss import source kind."));
    } catch (const Json::exception &) {
        return std::unexpected(operation_error("invalid_request", "ConvertWithMoss import source is malformed."));
    }
}

std::vector<std::filesystem::path> collect_generated_hds_files(const std::filesystem::path &output_dir) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it{output_dir, ec}, end; !ec && it != end; it.increment(ec)) {
        std::error_code entry_ec;
        if (it->is_regular_file(entry_ec) && !entry_ec && has_hds_extension(it->path()))
            files.push_back(it->path());
    }
    std::ranges::sort(files, [](const auto &left, const auto &right) {
        return axk::text::path_to_utf8(left) < axk::text::path_to_utf8(right);
    });
    return files;
}

Result<void> extract_packages_from_hds(const std::filesystem::path &hds_path, const OperationContext &context,
                                       std::size_t &next_package_index,
                                       std::vector<StagedConvertWithMossPackage> &staged_packages,
                                       std::vector<std::string> &warnings) {
    auto media = axk::open_media(hds_path, context.cancellation);
    if (!media)
        return std::unexpected(core_error(media.error()));
    if (media->kind() != axk::MediaKind::sfs) {
        warnings.push_back("Skipped non-SFS image produced by ConvertWithMoss: " +
                           axk::text::path_to_utf8(hds_path.filename()));
        return {};
    }
    auto catalog = axk::build_object_catalog(*media, 64U * 1024U * 1024U, context.cancellation);
    if (!catalog)
        return std::unexpected(core_error(catalog.error()));

    std::map<std::pair<std::uint8_t, std::uint32_t>, std::string> volumes;
    for (const auto &obj : catalog->objects) {
        if (!obj.placement)
            continue;
        volumes.try_emplace({obj.placement->partition.value, obj.placement->volume_directory.value},
                            obj.placement->volume_name);
    }
    if (volumes.empty()) {
        warnings.push_back("Converted image contained no A-Series volumes: " +
                           axk::text::path_to_utf8(hds_path.filename()));
        return {};
    }

    const std::string hds_stem = safe_filename_component(axk::text::path_to_utf8(hds_path.stem()), "Converted");
    const bool multi_volume = volumes.size() > 1U;
    for (const auto &[key, volume_name] : volumes) {
        if (const auto checked = context.cancellation.check(); !checked)
            return std::unexpected(core_error(checked.error()));
        axk::PackageRootSelector selector;
        selector.kind = axk::PackageRootKind::volume;
        selector.partition_index = key.first;
        selector.volume_directory_id = key.second;
        const std::array selectors{selector};
        auto built = axk::build_portable_graph(*media, selectors, context.cancellation);
        if (!built)
            return std::unexpected(core_error(built.error()));
        if (const auto verified = axk::verify_portable_package(*built); !verified)
            return std::unexpected(core_error(verified.error()));
        auto bytes = retained_package_bytes(*built);
        if (!bytes)
            return std::unexpected(bytes.error());

        const std::string display_vol = safe_filename_component(volume_name, hds_stem);
        const std::string source_filename =
            multi_volume ? (hds_stem + " - " + display_vol + ".axkvol") : (hds_stem + ".axkvol");
        StagedConvertWithMossPackage entry;
        entry.staged_package_id = "pkg-" + std::to_string(next_package_index++);
        entry.source_filename = source_filename;
        entry.package = std::move(*built);
        entry.retained_payload_bytes = *bytes;
        staged_packages.push_back(std::move(entry));
    }
    return {};
}

} // namespace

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
                        operation_error("invalid_request", "libraryName must be 1 to 64 printable characters."));
                }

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
                auto prepared = prepare_import_inputs(source_json, context, sandbox, uploads, *runtime, *run_dir);
                if (!prepared)
                    return std::unexpected(prepared.error());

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
                                         "ASeriesSampleOutput=" + sample_out_param};
                    if (library_name) {
                        cli_req.arguments.push_back("-l");
                        cli_req.arguments.push_back(*library_name);
                    }
                    cli_req.arguments.push_back(axk::text::path_to_utf8(prepared->source_paths[idx]));
                    cli_req.arguments.push_back(axk::text::path_to_utf8(item_output));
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

                const auto hds_files = collect_generated_hds_files(output_dir);
                if (hds_files.empty()) {
                    return std::unexpected(
                        operation_error("external_tool_execution_failed",
                                        "ConvertWithMoss completed without producing any A-Series disk image (.hds)."));
                }

                std::vector<StagedConvertWithMossPackage> staged_packages;
                std::size_t next_package_index = 1U;
                for (std::size_t i = 0U; i < hds_files.size(); ++i) {
                    const std::size_t pct = 85U + ((i * 13U) / hds_files.size());
                    report_percent(context, axk::ProgressPhase::validating, pct,
                                   "Inspecting converted image " + axk::text::path_to_utf8(hds_files[i].filename()));
                    if (auto extracted = extract_packages_from_hds(hds_files[i], context, next_package_index,
                                                                   staged_packages, warnings);
                        !extracted) {
                        return std::unexpected(extracted.error());
                    }
                }

                Json packages_json = Json::array();
                for (const auto &pkg : staged_packages) {
                    packages_json.push_back({{"stagedPackageId", pkg.staged_package_id},
                                             {"sourceFilename", pkg.source_filename},
                                             {"inspection", package_json(pkg.package)}});
                }

                auto stored = staging_store.store(context.owner_id, std::move(staged_packages));
                if (!stored)
                    return std::unexpected(stored.error());

                report_percent(context, axk::ProgressPhase::validating, 100U, "Converted volumes ready for review");
                return Json{{"stagedImportId", stored->staged_import_id},
                            {"sourceFormat", source_format},
                            {"expiresInSeconds", stored->expires_in_seconds},
                            {"warnings", std::move(warnings)},
                            {"packages", std::move(packages_json)}};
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
