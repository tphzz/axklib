#include "companion_source_resolution_a_series.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "axklib/application/image_session_contracts.hpp"
#include "axklib/floppy_catalog_internal.hpp"
#include "axklib/formats/a_series/floppy_companions.hpp"
#include "axklib/io.hpp"
#include "axklib/media.hpp"
#include "axklib/utf8.hpp"
#include "formats/a_series/support.hpp"

namespace axk::app::conversion_internal {
namespace {

using Json = nlohmann::json;

constexpr std::uint64_t maximum_floppy_file_bytes = 4U * 1024U * 1024U;
constexpr std::uint64_t maximum_candidate_scan_bytes = 64U * 1024U * 1024U;
constexpr std::size_t maximum_scan_entries = 1024U;

struct Identity {
    bool is_directory{};
    std::optional<std::filesystem::path> path;
    std::string upload_id;
};

bool same_identity(const Identity &left, const Identity &right) {
    if (left.is_directory != right.is_directory)
        return false;
    if (!left.path || !right.path)
        return !left.path && !right.path && left.upload_id == right.upload_id;
    std::error_code error;
    return *left.path == *right.path || std::filesystem::equivalent(*left.path, *right.path, error);
}

bool has_floppy_extension(std::string_view name) {
    const auto path = text::path_from_utf8(name);
    if (!path)
        return false;
    auto extension = text::path_to_utf8(path->extension());
    for (auto &ch : extension) {
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch + ('a' - 'A'));
    }
    return extension == ".ima" || extension == ".img";
}

std::string reference_display_name(const Json &reference) {
    if (reference.at("kind") == "FILE") {
        const auto rel = reference.at("file").at("relativePath").get<std::string>();
        const auto path = text::path_from_utf8(rel);
        return path && !path->filename().empty() ? text::path_to_utf8(path->filename()) : rel;
    }
    if (reference.at("kind") == "DIRECTORY") {
        const auto rel = reference.at("directory").at("relativePath").get<std::string>();
        if (rel.empty())
            return reference.at("directory").at("rootId").get<std::string>();
        const auto path = text::path_from_utf8(rel);
        return path && !path->filename().empty() ? text::path_to_utf8(path->filename()) : rel;
    }
    return reference.at("upload").at("uploadId").get<std::string>();
}

Result<Identity> parse_file_or_upload_identity(const Json &source, const Sandbox &sandbox) {
    if (!source.is_object() || source.size() != 2U)
        return std::unexpected(Error{"invalid_request", "Select FILE or UPLOAD sources"});
    const auto kind = source.at("kind").get<std::string>();
    if (kind == "UPLOAD") {
        const auto &upload = source.at("upload");
        if (!upload.is_object() || upload.size() != 1U)
            return std::unexpected(Error{"invalid_request", "Malformed upload reference"});
        return Identity{false, {}, upload.at("uploadId").get<std::string>()};
    }
    if (kind != "FILE" || !source.at("file").is_object() || source.at("file").size() != 2U)
        return std::unexpected(Error{"invalid_request", "Companion resolution cannot mix folders with files"});
    const auto parsed = image_source_ref_from_json(source);
    if (!parsed)
        return std::unexpected(parsed.error());
    const auto path = sandbox.resolve_file({parsed->root_id, parsed->relative_path});
    if (!path)
        return std::unexpected(path.error());
    return Identity{false, *path, {}};
}

Result<std::pair<DirectoryRef, Identity>> parse_directory_identity(const Json &source, const Sandbox &sandbox) {
    if (!source.is_object() || source.size() != 2U || source.at("kind") != "DIRECTORY" ||
        !source.at("directory").is_object() || source.at("directory").size() != 2U) {
        return std::unexpected(Error{"invalid_request", "Companion resolution cannot mix folders with files"});
    }
    const auto &dir = source.at("directory");
    DirectoryRef ref{dir.at("rootId").get<std::string>(), dir.at("relativePath").get<std::string>()};
    const auto path = sandbox.resolve_directory(ref);
    if (!path)
        return std::unexpected(path.error());
    return std::pair{std::move(ref), Identity{true, *path, {}}};
}

Json requirements_to_json(const axk::formats::a_series::FloppyCompanionResolution &resolution) {
    Json result = Json::array();
    for (const auto &req : resolution.requirements) {
        result.push_back(
            {{"name", req.name},
             {"state", req.state == axk::formats::a_series::FloppyCompanionRequirementState::ambiguous ? "AMBIGUOUS"
                                                                                                       : "MISSING"}});
    }
    return result;
}

Result<std::optional<AxkObjectDirectory>> open_leaf_directory(const Sandbox &sandbox, const DirectoryRef &ref,
                                                              std::uint64_t &scanned_bytes, bool explicit_source,
                                                              const CancellationToken &cancellation) {
    constexpr SandboxTreeLimits limits{AxkObjectDirectory::maximum_entries, AxkObjectDirectory::maximum_payload_bytes,
                                       2U, 64U * 1024U};
    auto tree = sandbox.open_tree(ref, limits, cancellation);
    if (!tree) {
        if (!explicit_source)
            return std::nullopt;
        return std::unexpected(tree.error());
    }
    std::uint64_t tree_bytes{};
    bool has_catalog = false;
    for (const auto &entry : tree->entries()) {
        if (const auto active = cancellation.check(); !active)
            return std::unexpected(Error{"operation_cancelled", "Companion resolution cancelled"});
        if (entry.kind == SandboxTreeEntryKind::directory || entry.relative_path.find('/') != std::string::npos) {
            // Nested directory (e.g., parent folder holding Disk 1 & Disk 2) is not a leaf disk folder.
            return std::nullopt;
        }
        if (entry.size > AxkObjectDirectory::maximum_payload_bytes - tree_bytes)
            return std::nullopt;
        tree_bytes += entry.size;
        if (axk::detail::is_yamaha_floppy_catalog_path(entry.relative_path))
            has_catalog = true;
    }
    if (!has_catalog)
        return std::nullopt;
    if (!explicit_source) {
        if (tree_bytes > maximum_candidate_scan_bytes - scanned_bytes)
            return std::unexpected(Error{"companion_discovery_limit", "Companion discovery exceeds 64 MiB"});
        scanned_bytes += tree_bytes;
    }
    std::vector<AxkObjectDirectoryEntry> entries;
    entries.reserve(tree->entries().size());
    for (std::size_t i = 0U; i < tree->entries().size(); ++i) {
        if (const auto active = cancellation.check(); !active)
            return std::unexpected(Error{"operation_cancelled", "Companion resolution cancelled"});
        auto opened = tree->open_file(i);
        if (!opened) {
            if (!explicit_source)
                return std::nullopt;
            return std::unexpected(opened.error());
        }
        entries.push_back({tree->entries()[i].relative_path, std::move(opened->reader)});
    }
    auto dir = AxkObjectDirectory::open(std::move(entries), ref.relative_path, cancellation);
    if (!dir) {
        if (dir.error().code == ErrorCode::operation_cancelled)
            return std::unexpected(Error{"operation_cancelled", "Companion resolution cancelled"});
        return std::nullopt;
    }
    return std::move(*dir);
}

Result<Json> resolve_directory_companions(const Json &input, const Sandbox &sandbox, const OperationContext &context) {
    const auto &selected = input.at("sources");
    const auto supplied = input.value("candidates", Json::array());
    const auto excluded = input.value("exclusions", Json::array());
    std::vector<Identity> exclusions;
    for (const auto &ref : excluded) {
        auto parsed = parse_directory_identity(ref, sandbox);
        if (!parsed)
            return std::unexpected(parsed.error());
        exclusions.push_back(std::move(parsed->second));
    }

    struct DirItem {
        Json reference;
        DirectoryRef dir_ref;
        std::string name;
        std::optional<AxkObjectDirectory> directory;
    };
    std::vector<DirItem> selected_items;
    std::vector<Identity> visited;
    std::uint64_t scanned_bytes{};
    bool all_trusted_leaves = true;
    for (const auto &ref : selected) {
        auto parsed = parse_directory_identity(ref, sandbox);
        if (!parsed)
            return std::unexpected(parsed.error());
        if (std::ranges::any_of(visited, [&](const auto &seen) { return same_identity(seen, parsed->second); }))
            continue;
        visited.push_back(parsed->second);
        auto leaf = open_leaf_directory(sandbox, parsed->first, scanned_bytes, true, context.cancellation);
        if (!leaf)
            return std::unexpected(leaf.error());
        if (!leaf->has_value() || !(*leaf)->disk_identity().trusted_for_disk_set)
            all_trusted_leaves = false;
        selected_items.push_back({ref, std::move(parsed->first), reference_display_name(ref), std::move(*leaf)});
    }

    auto passthrough = [&]() -> Json {
        Json members = Json::array();
        for (const auto &item : selected_items)
            members.push_back({{"source", item.reference}, {"name", item.name}, {"origin", "SELECTED"}});
        return Json{{"members", std::move(members)}, {"requirements", Json::array()}};
    };
    if (!all_trusted_leaves || selected_items.empty())
        return passthrough();

    std::vector<AxkObjectDirectory> selected_dirs;
    selected_dirs.reserve(selected_items.size());
    for (const auto &item : selected_items)
        selected_dirs.push_back(*item.directory);

    auto initial = axk::formats::a_series::resolve_floppy_directory_companions(selected_dirs, {}, context.cancellation);
    if (!initial)
        return std::unexpected(Error{initial.error().code == ErrorCode::operation_cancelled
                                         ? "operation_cancelled"
                                         : "invalid_companion_sources",
                                     initial.error().message});
    if (!initial->needs_companions)
        return passthrough();

    Json nearby = supplied;
    if (input.value("searchNearby", true)) {
        const ImageSourceRef first_source{selected_items.front().dir_ref.root_id,
                                          selected_items.front().dir_ref.relative_path, ImageSourceKind::directory};
        auto siblings = axk::app::formats::a_series::immediate_sibling_directories(sandbox, first_source);
        if (!siblings)
            return std::unexpected(siblings.error());
        for (const auto &sibling : *siblings) {
            nearby.push_back({{"kind", "DIRECTORY"},
                              {"directory", {{"rootId", sibling.root_id}, {"relativePath", sibling.relative_path}}}});
        }
    }
    if (nearby.size() > maximum_scan_entries)
        return std::unexpected(Error{"companion_discovery_limit", "Too many companion discovery candidates"});

    std::vector<DirItem> candidate_items;
    std::vector<AxkObjectDirectory> candidate_dirs;
    for (std::size_t i = 0U; i < nearby.size(); ++i) {
        if (const auto active = context.cancellation.check(); !active)
            return std::unexpected(Error{"operation_cancelled", "Companion resolution cancelled"});
        const bool is_supplied = i < supplied.size();
        auto parsed = parse_directory_identity(nearby.at(i), sandbox);
        if (!parsed) {
            if (!is_supplied)
                continue;
            return std::unexpected(parsed.error());
        }
        if (std::ranges::any_of(visited, [&](const auto &seen) { return same_identity(seen, parsed->second); }) ||
            std::ranges::any_of(exclusions, [&](const auto &ex) { return same_identity(ex, parsed->second); })) {
            continue;
        }
        visited.push_back(parsed->second);
        auto leaf = open_leaf_directory(sandbox, parsed->first, scanned_bytes, false, context.cancellation);
        if (!leaf) {
            if (leaf.error().code == "operation_cancelled" || leaf.error().code == "companion_discovery_limit")
                return std::unexpected(leaf.error());
            continue;
        }
        if (!leaf->has_value() || !(*leaf)->disk_identity().trusted_for_disk_set)
            continue;
        candidate_dirs.push_back(**leaf);
        candidate_items.push_back(
            {nearby.at(i), std::move(parsed->first), reference_display_name(nearby.at(i)), std::move(*leaf)});
    }

    auto resolved = axk::formats::a_series::resolve_floppy_directory_companions(selected_dirs, candidate_dirs,
                                                                                context.cancellation);
    if (!resolved)
        return std::unexpected(Error{resolved.error().code == ErrorCode::operation_cancelled
                                         ? "operation_cancelled"
                                         : "invalid_companion_sources",
                                     resolved.error().message});

    Json members = Json::array();
    for (const auto &item : selected_items)
        members.push_back({{"source", item.reference}, {"name", item.name}, {"origin", "SELECTED"}});
    for (const auto index : resolved->adopted_candidates) {
        const auto &item = candidate_items.at(index);
        members.push_back({{"source", item.reference}, {"name", item.name}, {"origin", "AUTO_ADDED"}});
    }
    return Json{{"members", std::move(members)}, {"requirements", requirements_to_json(*resolved)}};
}

Result<Json> resolve_file_companions(const Json &input, const Sandbox &sandbox, UploadStore &uploads,
                                     const OperationContext &context) {
    const auto &selected = input.at("sources");
    const auto supplied = input.value("candidates", Json::array());
    const auto excluded = input.value("exclusions", Json::array());
    std::vector<Identity> exclusions;
    for (const auto &ref : excluded) {
        auto parsed = parse_file_or_upload_identity(ref, sandbox);
        if (!parsed)
            return std::unexpected(parsed.error());
        exclusions.push_back(std::move(*parsed));
    }

    struct FileItem {
        Json reference;
        std::string name;
        std::optional<FatImage> fat;
    };
    // Declare upload_leases before selected_items so open FileReaders release OS handles before leases drop.
    std::vector<UploadLease> upload_leases;
    std::vector<FileItem> selected_items;
    std::vector<Identity> visited;
    std::uint64_t candidate_bytes{};

    auto open_member = [&](const Json &ref, bool explicit_source) -> Result<std::optional<FileItem>> {
        if (const auto active = context.cancellation.check(); !active)
            return std::unexpected(Error{"operation_cancelled", "Companion resolution cancelled"});
        auto parsed = parse_file_or_upload_identity(ref, sandbox);
        if (!parsed)
            return std::unexpected(parsed.error());
        if (std::ranges::any_of(visited, [&](const auto &seen) { return same_identity(seen, *parsed); }) ||
            (!explicit_source &&
             std::ranges::any_of(exclusions, [&](const auto &ex) { return same_identity(ex, *parsed); }))) {
            return std::nullopt;
        }
        visited.push_back(*parsed);

        std::shared_ptr<const RandomAccessReader> reader;
        std::string name = reference_display_name(ref);
        std::uint64_t size{};
        if (parsed->path) {
            auto file = sandbox.open_file(
                {ref.at("file").at("rootId").get<std::string>(), ref.at("file").at("relativePath").get<std::string>()});
            if (!file)
                return std::unexpected(file.error());
            size = file->size;
            reader = std::move(file->reader);
        } else {
            auto upload = uploads.inspect({parsed->upload_id}, context.owner_id);
            if (!upload)
                return std::unexpected(upload.error());
            size = upload->declared_size;
            if (upload->state != UploadState::ready)
                return std::unexpected(Error{"invalid_request", "Upload is not complete"});
            auto lease = uploads.lease({parsed->upload_id}, context.owner_id);
            if (!lease)
                return std::unexpected(lease.error());
            auto file_reader = FileReader::open(lease->path());
            if (!file_reader)
                return std::unexpected(Error{"image_open_failed", file_reader.error().message});
            if ((*file_reader)->size() != size)
                return std::unexpected(Error{"image_source_changed", "Upload size changed during companion check"});
            upload_leases.push_back(std::move(*lease));
            reader = std::move(*file_reader);
        }
        if (size > maximum_floppy_file_bytes) {
            if (!explicit_source)
                return std::nullopt;
            return std::unexpected(Error{"companion_discovery_limit", "Companion source exceeds 4 MiB"});
        }
        if (!explicit_source) {
            if (size > maximum_candidate_scan_bytes - candidate_bytes)
                return std::unexpected(Error{"companion_discovery_limit", "Companion discovery exceeds 64 MiB"});
            candidate_bytes += size;
        }
        auto fat = FatImage::open(std::move(reader), name, context.cancellation);
        if (!fat) {
            if (fat.error().code == ErrorCode::operation_cancelled)
                return std::unexpected(Error{"operation_cancelled", "Companion resolution cancelled"});
            return FileItem{ref, std::move(name), std::nullopt};
        }
        return FileItem{ref, std::move(name), std::move(*fat)};
    };

    bool all_trusted = true;
    for (const auto &ref : selected) {
        auto item = open_member(ref, true);
        if (!item)
            return std::unexpected(item.error());
        if (!item->has_value())
            continue;
        if (!(*item)->fat || !(*item)->fat->disk_identity().trusted_for_disk_set)
            all_trusted = false;
        selected_items.push_back(std::move(**item));
    }

    auto passthrough = [&]() -> Json {
        Json members = Json::array();
        for (const auto &item : selected_items)
            members.push_back({{"source", item.reference}, {"name", item.name}, {"origin", "SELECTED"}});
        return Json{{"members", std::move(members)}, {"requirements", Json::array()}};
    };
    if (!all_trusted || selected_items.empty())
        return passthrough();

    std::vector<FatImage> selected_fats;
    selected_fats.reserve(selected_items.size());
    for (const auto &item : selected_items)
        selected_fats.push_back(*item.fat);

    auto initial = axk::formats::a_series::resolve_floppy_companions(selected_fats, {}, context.cancellation);
    if (!initial)
        return std::unexpected(Error{initial.error().code == ErrorCode::operation_cancelled
                                         ? "operation_cancelled"
                                         : "invalid_companion_sources",
                                     initial.error().message});
    if (!initial->needs_companions)
        return passthrough();

    Json nearby = supplied;
    const auto supplied_count = nearby.size();
    if (input.value("searchNearby", true) && selected.front().at("kind") == "FILE") {
        auto first = image_source_ref_from_json(selected.front());
        if (!first)
            return std::unexpected(first.error());
        const auto first_path = text::path_from_utf8(first->relative_path);
        if (first_path && !first_path->filename().empty()) {
            const auto parent = text::path_to_utf8(first_path->parent_path());
            auto listing = sandbox.scan_directory({first->root_id, parent}, maximum_scan_entries, context.cancellation);
            if (!listing)
                return std::unexpected(listing.error());
            for (const auto &entry : *listing) {
                if (entry.kind != DirectoryEntryKind::file || entry.relative_path == first->relative_path ||
                    !has_floppy_extension(entry.name)) {
                    continue;
                }
                if (entry.size && *entry.size > maximum_floppy_file_bytes)
                    continue;
                nearby.push_back(image_source_ref_json({first->root_id, entry.relative_path, ImageSourceKind::file}));
            }
        }
    }
    if (nearby.size() > maximum_scan_entries)
        return std::unexpected(Error{"companion_discovery_limit", "Too many companion discovery candidates"});

    std::vector<FileItem> candidate_items;
    std::vector<FatImage> candidate_fats;
    for (std::size_t i = 0U; i < nearby.size(); ++i) {
        auto item = open_member(nearby.at(i), false);
        if (!item) {
            if (i >= supplied_count &&
                (item.error().code == "entry_not_found" || item.error().code == "image_open_failed" ||
                 item.error().code == "filesystem_invalid")) {
                continue;
            }
            return std::unexpected(item.error());
        }
        if (!item->has_value() || !(*item)->fat || !(*item)->fat->disk_identity().trusted_for_disk_set)
            continue;
        candidate_fats.push_back(*(*item)->fat);
        candidate_items.push_back(std::move(**item));
    }

    auto resolved =
        axk::formats::a_series::resolve_floppy_companions(selected_fats, candidate_fats, context.cancellation);
    if (!resolved)
        return std::unexpected(Error{resolved.error().code == ErrorCode::operation_cancelled
                                         ? "operation_cancelled"
                                         : "invalid_companion_sources",
                                     resolved.error().message});

    Json members = Json::array();
    for (const auto &item : selected_items)
        members.push_back({{"source", item.reference}, {"name", item.name}, {"origin", "SELECTED"}});
    for (const auto index : resolved->adopted_candidates) {
        const auto &item = candidate_items.at(index);
        members.push_back({{"source", item.reference}, {"name", item.name}, {"origin", "AUTO_ADDED"}});
    }
    return Json{{"members", std::move(members)}, {"requirements", requirements_to_json(*resolved)}};
}

} // namespace

Result<Json> resolve_a_series_companion_sources(const Json &input, const Sandbox &sandbox, UploadStore &uploads,
                                                const OperationContext &context) {
    const auto &selected = input.at("sources");
    const auto &first = selected.front();
    if (!first.is_object() || !first.contains("kind") || !first.at("kind").is_string())
        return std::unexpected(Error{"invalid_request", "Malformed companion source reference"});
    if (first.at("kind") == "DIRECTORY")
        return resolve_directory_companions(input, sandbox, context);
    return resolve_file_companions(input, sandbox, uploads, context);
}

} // namespace axk::app::conversion_internal
