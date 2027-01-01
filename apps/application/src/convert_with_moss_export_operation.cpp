#include "convert_with_moss_operations_internal.hpp"

#include <algorithm>
#include <array>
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
#include <utility>
#include <vector>

#include "axklib/application/download_archives.hpp"
#include "axklib/application/formats/a_series/session_read.hpp"
#include "axklib/application/image_session_contracts.hpp"
#include "axklib/application/image_sessions.hpp"
#include "axklib/package.hpp"
#include "axklib/utf8.hpp"
#include "axklib/writer.hpp"
#include "directory_cleanup.hpp"
#include "package_operations_internal.hpp"
#include "private_storage.hpp"

namespace axk::app::convert_with_moss_internal {
namespace {

using package_operations_internal::core_error;
using package_operations_internal::operation_error;
using package_operations_internal::parse_session_export_roots;
using package_operations_internal::parse_session_identity;
using package_operations_internal::retained_package_bytes;

struct ExportBundle {
    std::string default_stem;
    std::vector<axk::PortablePackage> packages;
    std::vector<std::string> volume_names;
};

struct ExportDestination {
    std::string kind;
    std::optional<DirectoryRef> workspace_output;
    bool overwrite{};
    std::string download_directory_name;
};

std::string sanitize_sfs_volume_name(std::string_view raw, std::set<std::string, std::less<>> &used_folded) {
    std::string clean;
    for (const char ch : raw) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte >= 0x20U && byte <= 0x7EU)
            clean.push_back(ch);
        else
            clean.push_back('_');
    }
    while (!clean.empty() && clean.front() == ' ')
        clean.erase(clean.begin());
    while (!clean.empty() && clean.back() == ' ')
        clean.pop_back();
    if (clean.empty())
        clean = "Volume";
    if (clean.size() > 16U)
        clean.resize(16U);

    const auto fold = [](std::string_view text) {
        std::string out;
        out.reserve(text.size());
        for (const char ch : text)
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        return out;
    };

    std::string candidate = clean;
    for (std::size_t suffix = 2U; !used_folded.insert(fold(candidate)).second; ++suffix) {
        const std::string tag = " " + std::to_string(suffix);
        std::string base = clean;
        if (base.size() + tag.size() > 16U)
            base.resize(16U - tag.size());
        candidate = base + tag;
    }
    return candidate;
}

Result<ExportDestination> parse_destination(const Json &input, const Sandbox &sandbox) {
    ExportDestination dest;
    try {
        const auto &value = input.at("destination");
        dest.kind = value.at("kind").get<std::string>();
        if (dest.kind == "WORKSPACE") {
            const auto &output = value.at("output");
            dest.workspace_output =
                DirectoryRef{output.at("rootId").get<std::string>(), output.at("relativePath").get<std::string>()};
            dest.overwrite = value.value("overwrite", false);
            if (auto resolved = sandbox.resolve_output_directory(*dest.workspace_output, dest.overwrite); !resolved)
                return std::unexpected(resolved.error());
            return dest;
        }
        if (dest.kind == "DOWNLOAD") {
            dest.download_directory_name = value.value("directoryName", std::string{});
            const bool has_control = std::ranges::any_of(dest.download_directory_name,
                                                         [](unsigned char ch) { return ch < 0x20U || ch == 0x7FU; });
            if (dest.download_directory_name.empty() || dest.download_directory_name == "." ||
                dest.download_directory_name == ".." || has_control ||
                dest.download_directory_name.find_first_of("/\\") != std::string::npos) {
                return std::unexpected(operation_error("invalid_request", "download directoryName is invalid."));
            }
            return dest;
        }
        return std::unexpected(operation_error("invalid_request", "destination kind must be WORKSPACE or DOWNLOAD."));
    } catch (const Json::exception &) {
        return std::unexpected(operation_error("invalid_request", "destination is required and malformed."));
    }
}

Result<ExportBundle> build_export_bundle(const Json &input, const OperationContext &context,
                                         const std::optional<ImageContentScope> &partition_scope,
                                         const axk::app::formats::a_series::SessionRead &session) {
    const auto &roots_json = input.at("roots");
    if (!roots_json.is_array() || roots_json.empty() || roots_json.size() > 1024U)
        return std::unexpected(operation_error("invalid_request", "roots must contain 1 to 1024 selectors."));

    ExportBundle bundle;
    if (partition_scope) {
        bundle.default_stem = safe_filename_component(partition_scope->item.display_name, "Partition");
        for (const auto &child : partition_scope->children) {
            if (child.kind != "volume" || !child.partition_index || !child.volume_directory_id)
                continue;
            const bool has_objects = std::ranges::any_of(session.catalog_objects, [&](const auto *obj) {
                return obj->placement && obj->placement->partition.value == *child.partition_index &&
                       obj->placement->volume_directory.value == *child.volume_directory_id;
            });
            if (!has_objects)
                continue;
            axk::PackageRootSelector selector;
            selector.kind = axk::PackageRootKind::volume;
            selector.partition_index = *child.partition_index;
            selector.volume_directory_id = *child.volume_directory_id;
            const std::array selectors{selector};
            auto built = axk::build_portable_graph(*session.media, selectors, context.cancellation);
            if (!built)
                return std::unexpected(core_error(built.error(), session.source.relative_path));
            bundle.packages.push_back(std::move(*built));
            bundle.volume_names.push_back(child.display_name);
        }
        if (bundle.packages.empty()) {
            return std::unexpected(
                operation_error("export_selection_empty", "The selected partition contains no exportable volumes."));
        }
        return bundle;
    }

    auto selectors = parse_session_export_roots(input, session.object_keys_by_id, session.volume_scopes_by_id);
    if (!selectors)
        return std::unexpected(selectors.error());

    const bool all_volumes =
        std::ranges::all_of(*selectors, [](const auto &sel) { return sel.kind == axk::PackageRootKind::volume; });
    if (all_volumes) {
        for (const auto &sel : *selectors) {
            const std::array single{sel};
            auto built = axk::build_portable_graph(*session.media, single, context.cancellation);
            if (!built)
                return std::unexpected(core_error(built.error(), session.source.relative_path));
            const std::string name = built->roots.empty() ? std::string{"Volume"} : built->roots.front().display_name;
            if (bundle.default_stem.empty())
                bundle.default_stem = safe_filename_component(name, "Volume");
            bundle.packages.push_back(std::move(*built));
            bundle.volume_names.push_back(name);
        }
        if (bundle.packages.size() > 1U)
            bundle.default_stem += " and others";
        return bundle;
    }

    auto built = axk::build_portable_graph(*session.media, *selectors, context.cancellation);
    if (!built)
        return std::unexpected(core_error(built.error(), session.source.relative_path));
    const std::string name = built->roots.empty() ? std::string{"Export"} : built->roots.front().display_name;
    bundle.default_stem = safe_filename_component(selectors->size() == 1U ? name : (name + " and others"), "Export");
    bundle.packages.push_back(std::move(*built));
    bundle.volume_names.push_back(name);
    return bundle;
}

Result<std::filesystem::path> synthesize_temporary_hds(const ExportBundle &bundle, const std::filesystem::path &run_dir,
                                                       const std::filesystem::path &input_dir,
                                                       const OperationContext &context) {
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    constexpr std::uint64_t kMaxPartitionPayloadBudget = 900ULL * kMiB;
    constexpr std::uint64_t kMaxPartitionSize = 1024ULL * kMiB;

    std::vector<std::uint64_t> pkg_estimates;
    pkg_estimates.reserve(bundle.packages.size());
    for (const auto &pkg : bundle.packages) {
        auto bytes = retained_package_bytes(pkg);
        if (!bytes)
            return std::unexpected(bytes.error());
        const std::uint64_t overhead = static_cast<std::uint64_t>(pkg.nodes.size()) * 8192ULL + 2ULL * kMiB;
        pkg_estimates.push_back(*bytes + overhead);
    }

    std::vector<std::uint8_t> pkg_partition(bundle.packages.size(), 0U);
    std::vector<std::uint64_t> part_loads{0U};
    for (std::size_t i = 0U; i < bundle.packages.size(); ++i) {
        if (part_loads.back() > 0U && part_loads.back() + pkg_estimates[i] > kMaxPartitionPayloadBudget) {
            if (part_loads.size() >= 8U) {
                return std::unexpected(operation_error(
                    "export_too_large", "Selection exceeds maximum temporary A-Series disk image capacity (8 GiB)."));
            }
            part_loads.push_back(0U);
        }
        pkg_partition[i] = static_cast<std::uint8_t>(part_loads.size() - 1U);
        part_loads.back() += pkg_estimates[i];
    }

    const std::size_t partition_count = part_loads.size();
    std::uint64_t max_part_load = 0U;
    for (const auto load : part_loads)
        max_part_load = std::max(max_part_load, load);
    // Double estimated space with a 4 MiB floor for SFS bitmap/index/directory headroom, rounded to 1 MiB.
    std::uint64_t per_partition_bytes = std::max<std::uint64_t>(4ULL * kMiB, max_part_load * 2ULL + 4ULL * kMiB);
    per_partition_bytes = ((per_partition_bytes + kMiB - 1U) / kMiB) * kMiB;
    per_partition_bytes = std::min(per_partition_bytes, kMaxPartitionSize);

    std::uint64_t total_hds_bytes = per_partition_bytes * static_cast<std::uint64_t>(partition_count);
    total_hds_bytes = std::clamp(total_hds_bytes, axk::minimum_hds_size, axk::maximum_hds_size);

    axk::HdsBuildManifest manifest;
    manifest.schema_version = std::string{axk::build_manifest_schema_version};
    manifest.size_bytes = total_hds_bytes;
    manifest.partitions.resize(partition_count);
    for (std::size_t p = 0U; p < partition_count; ++p)
        manifest.partitions[p].name = "PART " + std::to_string(p + 1U);

    const auto blank_hds = run_dir / "__blank.hds";
    const auto populated_name = axk::text::path_from_utf8(bundle.default_stem + ".hds").value_or("export.hds");
    const auto populated_hds = input_dir / populated_name;
    if (auto written = axk::write_hds_image(manifest, blank_hds, true, context.cancellation); !written)
        return std::unexpected(core_error(written.error()));

    axk::PackageImportRequest import_request;
    std::vector<std::set<std::string, std::less<>>> used_names_per_partition(partition_count);
    for (std::size_t p = 0U; p < bundle.packages.size(); ++p) {
        const auto part_idx = pkg_partition[p];
        const std::string vol_name =
            sanitize_sfs_volume_name(bundle.volume_names[p], used_names_per_partition[part_idx]);
        for (std::size_t r = 0U; r < bundle.packages[p].roots.size(); ++r) {
            axk::PackageRootDestination dest;
            dest.package_index = p;
            dest.root_index = r;
            dest.partition_index = part_idx;
            dest.volume_name = vol_name;
            dest.create_destination = true;
            import_request.root_destinations.push_back(std::move(dest));
        }
    }

    auto plan = axk::plan_package_import(blank_hds, bundle.packages, import_request, context.cancellation);
    if (!plan)
        return std::unexpected(core_error(plan.error()));

    if (!plan->opaque_sequences.empty()) {
        for (const auto &seq : plan->opaque_sequences) {
            import_request.policy.opaque_sequence_decisions.push_back(
                {seq.package_index, seq.node_id, axk::PackageOpaqueSequenceAction::preserve_unchanged});
        }
        plan = axk::plan_package_import(blank_hds, bundle.packages, import_request, context.cancellation);
        if (!plan)
            return std::unexpected(core_error(plan.error()));
    }

    if (!plan->valid()) {
        const std::string detail = plan->conflicts.empty() ? "Could not stage selection into temporary A-Series image."
                                                           : plan->conflicts.front().message;
        return std::unexpected(operation_error("external_tool_execution_failed", detail));
    }

    if (auto applied =
            axk::apply_package_import(blank_hds, bundle.packages, *plan, populated_hds, true, context.cancellation);
        !applied) {
        return std::unexpected(core_error(applied.error()));
    }
    std::error_code ignored;
    std::filesystem::remove(blank_hds, ignored);
    return populated_hds;
}

std::size_t count_regular_files(const std::filesystem::path &root) {
    std::size_t count = 0U;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it{root, ec}, end; !ec && it != end; it.increment(ec)) {
        std::error_code entry_ec;
        if (it->is_regular_file(entry_ec) && !entry_ec)
            ++count;
    }
    return count;
}

std::filesystem::path select_publish_root(const std::filesystem::path &output_dir, std::string_view synthetic_stem) {
    std::vector<std::filesystem::path> top_level;
    std::error_code ec;
    for (std::filesystem::directory_iterator it{output_dir, ec}, end; !ec && it != end; it.increment(ec)) {
        top_level.push_back(it->path());
        if (top_level.size() > 1U)
            return output_dir;
    }
    if (!ec && top_level.size() == 1U) {
        std::error_code dir_ec;
        const auto status = std::filesystem::symlink_status(top_level.front(), dir_ec);
        if (!dir_ec && std::filesystem::is_directory(status) && !std::filesystem::is_symlink(status) &&
            axk::text::path_to_utf8(top_level.front().filename()) == synthetic_stem) {
            return top_level.front();
        }
    }
    return output_dir;
}

} // namespace

Result<void> bind_export_operation(OperationRegistry &registry, const Sandbox &sandbox, ImageSessionManager &images,
                                   DownloadArchiveStore &downloads, ConvertWithMossRuntimeProvider runtime_provider) {
    if (!registry.is_implemented("images.convert_with_moss_export")) {
        auto bound = registry.bind(
            "images.convert_with_moss_export",
            [&sandbox, &images, &downloads, provider = std::move(runtime_provider)](
                const Json &input, const OperationContext &context) -> Result<Json> {
                const auto identity = parse_session_identity(input);
                if (!identity)
                    return std::unexpected(identity.error());

                std::string destination_format;
                try {
                    destination_format = input.at("destinationFormat").get<std::string>();
                } catch (const Json::exception &) {
                    return std::unexpected(operation_error("invalid_request", "destinationFormat is required."));
                }

                report_percent(context, axk::ProgressPhase::resolving, 0U, "Preparing ConvertWithMoss");
                emit_job_output(context, JobOutputStream::stdout_stream, "[axklib] Preparing ConvertWithMoss…");

                auto runtime = provider(context.cancellation);
                if (!runtime)
                    return std::unexpected(runtime.error());
                if (runtime->inspection.status != ConvertWithMossStatus::available ||
                    !runtime->inspection.supports_a_series_export || !runtime->inspection.resolved_executable) {
                    return std::unexpected(operation_error("external_tool_unavailable",
                                                           runtime->inspection.status_message.empty()
                                                               ? "ConvertWithMoss is not available for A-Series export."
                                                               : runtime->inspection.status_message));
                }
                const bool format_supported =
                    std::ranges::any_of(runtime->inspection.export_destination_formats,
                                        [&](const auto &desc) { return desc.id == destination_format; });
                if (!format_supported) {
                    return std::unexpected(operation_error(
                        "unsupported_external_format",
                        "ConvertWithMoss does not support export destination format '" + destination_format + "'."));
                }

                auto destination = parse_destination(input, sandbox);
                if (!destination)
                    return std::unexpected(destination.error());

                std::optional<ImageContentScope> partition_scope;
                std::optional<std::string> pending_partition_scope_error;
                if (input.contains("roots") && input.at("roots").is_array()) {
                    const auto &roots_json = input.at("roots");
                    const bool has_partition = std::ranges::any_of(roots_json, [](const Json &item) {
                        return item.is_object() && item.value("kind", "") == "PARTITION";
                    });
                    if (has_partition) {
                        if (roots_json.size() != 1U) {
                            return std::unexpected(operation_error(
                                "invalid_request", "PARTITION export root cannot be combined with other roots."));
                        }
                        const auto scope_id = roots_json.front().value("contentId", std::string{});
                        if (scope_id.empty()) {
                            return std::unexpected(
                                operation_error("invalid_request", "PARTITION root requires contentId."));
                        }
                        auto content = images.content_scope(image_document_ref(input), context.owner_id, scope_id);
                        if (!content) {
                            pending_partition_scope_error = content.error().message;
                        } else if (content->item.kind != "partition") {
                            return std::unexpected(
                                operation_error("content_scope_invalid", "Selected scope is not a partition."));
                        } else {
                            partition_scope = std::move(*content);
                        }
                    }
                }

                report_percent(context, axk::ProgressPhase::resolving, 2U, "Collecting selected A-Series objects");
                auto session = axk::app::formats::a_series::SessionReader::acquire(images, image_document_ref(input),
                                                                                   context.owner_id, identity->second);
                if (!session)
                    return std::unexpected(session.error());
                if (pending_partition_scope_error) {
                    return std::unexpected(
                        operation_error("content_scope_not_found", std::move(*pending_partition_scope_error)));
                }
                if (partition_scope && partition_scope->item.partition_index) {
                    const auto target_part = *partition_scope->item.partition_index;
                    std::size_t expected_volumes = 0U;
                    for (const auto &child : partition_scope->children) {
                        if (child.kind != "volume" || !child.partition_index || !child.volume_directory_id)
                            continue;
                        const auto found = session->volume_scopes_by_id.find(child.id);
                        if (found == session->volume_scopes_by_id.end() ||
                            found->second.partition_index != *child.partition_index ||
                            found->second.volume_directory_id != *child.volume_directory_id) {
                            return std::unexpected(
                                operation_error("image_revision_stale", "Partition scope changed before export."));
                        }
                        ++expected_volumes;
                    }
                    std::size_t actual_volumes = 0U;
                    for (const auto &[id, vol] : session->volume_scopes_by_id) {
                        static_cast<void>(id);
                        if (vol.partition_index == target_part)
                            ++actual_volumes;
                    }
                    if (actual_volumes != expected_volumes) {
                        return std::unexpected(
                            operation_error("image_revision_stale", "Partition scope changed before export."));
                    }
                }

                auto bundle = build_export_bundle(input, context, partition_scope, *session);
                if (!bundle)
                    return std::unexpected(bundle.error());
                session->lease.reset();

                auto run_dir = create_run_directory(runtime->staging_directory, "cwm-export-");
                if (!run_dir)
                    return std::unexpected(run_dir.error());
                file_operations_internal::DirectoryCleanup cleanup{*run_dir};

                const auto input_dir = *run_dir / "input";
                const auto output_dir = *run_dir / "output";
                if (auto made = detail::prepare_private_directory(input_dir); !made)
                    return std::unexpected(made.error());
                if (auto made = detail::prepare_private_directory(output_dir); !made)
                    return std::unexpected(made.error());

                report_percent(context, axk::ProgressPhase::writing, 10U,
                               "Building temporary A-Series image for ConvertWithMoss");
                emit_job_output(context, JobOutputStream::stdout_stream,
                                "[axklib] Building temporary A-Series image for ConvertWithMoss…");
                auto populated_hds = synthesize_temporary_hds(*bundle, *run_dir, input_dir, context);
                if (!populated_hds)
                    return std::unexpected(populated_hds.error());

                report_percent(context, axk::ProgressPhase::exporting, 20U, "Running ConvertWithMoss");
                RunConversionRequest cli_req;
                cli_req.executable = *runtime->inspection.resolved_executable;
                cli_req.arguments = {"-P",
                                     "-s",
                                     "aseries",
                                     "-d",
                                     destination_format,
                                     axk::text::path_to_utf8(*populated_hds),
                                     axk::text::path_to_utf8(output_dir)};
                cli_req.command_summary = "[axklib] Running ConvertWithMoss (-s aseries -d " + destination_format + ")";
                cli_req.progress_phase = axk::ProgressPhase::exporting;
                cli_req.progress_start = 20U;
                cli_req.progress_end = 90U;
                cli_req.default_label = "Exporting with ConvertWithMoss";

                auto cli_outcome = run_convert_with_moss_cli(cli_req, context);
                if (!cli_outcome)
                    return std::unexpected(cli_outcome.error());

                const auto publish_root =
                    select_publish_root(output_dir, axk::text::path_to_utf8(populated_hds->stem()));
                if (publish_root != output_dir) {
                    if (auto restricted = detail::restrict_private_directory(publish_root); !restricted)
                        return std::unexpected(restricted.error());
                }
                const std::size_t file_count = count_regular_files(publish_root);
                if (file_count == 0U) {
                    return std::unexpected(
                        operation_error("external_tool_execution_failed",
                                        "ConvertWithMoss completed without producing any exported files."));
                }

                Json result{{"imageId", identity->first},
                            {"revision", identity->second},
                            {"destinationFormat", destination_format},
                            {"fileCount", file_count},
                            {"warnings", std::move(cli_outcome->warnings)}};

                report_percent(context, axk::ProgressPhase::publishing, 92U, "Publishing exported files");
                emit_job_output(context, JobOutputStream::stdout_stream,
                                "[axklib] Publishing " + std::to_string(file_count) + " exported file(s)…");
                if (destination->kind == "WORKSPACE") {
                    if (auto published = sandbox.publish_directory(
                            *destination->workspace_output, destination->overwrite, publish_root, context.cancellation);
                        !published) {
                        return std::unexpected(published.error());
                    }
                    result["destination"] = "WORKSPACE";
                    result["output"] = {{"rootId", destination->workspace_output->root_id},
                                        {"relativePath", destination->workspace_output->relative_path}};
                    result["download"] = nullptr;
                } else {
                    auto retained = downloads.create_owned_directory(context.owner_id, publish_root,
                                                                     destination->download_directory_name + ".tar",
                                                                     context.cancellation);
                    if (!retained)
                        return std::unexpected(retained.error());
                    result["destination"] = "DOWNLOAD";
                    result["output"] = nullptr;
                    result["download"] = {
                        {"archiveId", retained->reference.archive_id},
                        {"filename", retained->filename},
                        {"sizeBytes", retained->size_bytes},
                        {"expiresInSeconds", retained->expires_in_seconds},
                        {"contentPath", "/api/v1/download-archives/" + retained->reference.archive_id + "/content"}};
                }

                report_percent(context, axk::ProgressPhase::publishing, 100U, "ConvertWithMoss export ready");
                return result;
            });
        if (!bound)
            return bound;
    }

    return registry.bind_path_accesses(
        "images.convert_with_moss_export",
        [](const Json &input, const OperationContext &) -> Result<std::vector<PathAccess>> {
            std::vector<PathAccess> accesses;
            try {
                const auto &dest = input.at("destination");
                if (dest.value("kind", "") == "WORKSPACE") {
                    const auto &output = dest.at("output");
                    accesses.push_back(
                        {{output.at("rootId").get<std::string>(), output.at("relativePath").get<std::string>()},
                         PathAccessMode::exclusive});
                }
            } catch (const Json::exception &) {
                return std::unexpected(operation_error("invalid_request", "destination is malformed."));
            }
            return accesses;
        });
}

} // namespace axk::app::convert_with_moss_internal
