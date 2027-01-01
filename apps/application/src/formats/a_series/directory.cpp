#include "formats/a_series/directory.hpp"
#include "axklib/formats/a_series/floppy_companions.hpp"
#include "formats/a_series/support.hpp"
#include "image_sessions_internal.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "axklib/floppy_catalog_internal.hpp"

namespace axk::app::formats::a_series {
namespace {
struct LoadedDirectory {
    AxkObjectDirectory directory;
    std::vector<AxkObjectDirectoryEntry> entries;
};

Result<LoadedDirectory> load_directory(const ImageSourceMember &member, const CancellationToken &cancellation) {
    const auto &source = member.reference;
    if (source.kind != ImageSourceKind::directory)
        return std::unexpected(session_error("invalid_companion_sources", "Select extracted companion disk folders"));
    LoadedDirectory result;
    for (const auto &root : member.roots)
        for (const auto &entry : root.entries) {
            if (auto checked = cancellation.check(); !checked)
                return std::unexpected(core_error(checked.error(), source));
            if (!entry.reader)
                continue;
            result.entries.push_back({entry.path, entry.reader, MediaFileLocation{member.id, entry.path}});
        }
    auto directory = AxkObjectDirectory::open(result.entries, source.relative_path, cancellation);
    if (!directory && directory.error().code == ErrorCode::container_unrecognized)
        return std::unexpected(session_error("native_format_unrecognized", directory.error().message));
    if (!directory)
        return std::unexpected(core_error(directory.error(), source));
    result.directory = std::move(*directory);
    return result;
}

std::string marker_name(FloppySetMarker marker) {
    switch (marker) {
    case FloppySetMarker::ordinary:
        return "ORDINARY";
    case FloppySetMarker::continuation:
        return "CONTINUATION";
    case FloppySetMarker::final:
        return "FINAL";
    case FloppySetMarker::invalid:
        return "INVALID";
    case FloppySetMarker::none:
        return "NONE";
    }
    return "NONE";
}

ImageFloppySetSummary directory_summary(const AxkObjectDirectory &directory, const ImageSourceRef &source,
                                        const std::vector<ImageSourceRef> &companions) {
    ImageFloppySetSummary result;
    const auto &identity = directory.disk_identity();
    if (identity.trusted_for_disk_set) {
        result.set_label = identity.set_name;
        for (const auto &member : directory.disk_members())
            result.members.push_back({member.index, member.label, marker_name(member.marker)});
        const auto &last = result.members.back();
        result.status = identity.index == 1U && last.marker == "FINAL" ? ImageFloppySetStatus::complete
                                                                       : ImageFloppySetStatus::incomplete;
        if (result.status == ImageFloppySetStatus::incomplete)
            result.next_required_index = identity.index != 1U ? 1U : static_cast<std::uint16_t>(last.index + 1U);
    } else if (!directory.disk_members().empty() && directory.validation_issues().empty() &&
               identity.marker == FloppySetMarker::ordinary) {
        result.status = ImageFloppySetStatus::single;
        result.set_label = identity.label;
        result.members.push_back({identity.index, identity.label, "ORDINARY"});
    } else {
        result.status = ImageFloppySetStatus::recovery;
        result.set_label = source.relative_path;
        result.members.push_back({1U, source.relative_path, "NONE"});
        for (std::size_t index = 0U; index < companions.size(); ++index)
            result.members.push_back({static_cast<std::uint16_t>(index + 2U), companions[index].relative_path, "NONE"});
    }
    return result;
}
} // namespace

Result<OpenedDirectorySource> open_directory_source(const ImageSourceMember &primary_source,
                                                    const std::vector<std::shared_ptr<ImageSourceMember>> &companions,
                                                    const CancellationToken &cancellation) {
    const auto &source = primary_source.reference;
    auto primary = load_directory(primary_source, cancellation);
    if (!primary)
        return std::unexpected(primary.error());
    auto directory = std::move(primary->directory);
    std::vector<axk::AxkObjectDirectory> leaf_members;
    std::vector<ImageSourceRef> matched;
    if (directory.disk_identity().trusted_for_disk_set) {
        const bool assemble = !companions.empty() || directory.disk_identity().index == 1U;
        if (assemble) {
            if (companions.size() >= FloppyDiskSet::maximum_members)
                return std::unexpected(
                    session_error("invalid_companion_sources", "Select at most 31 companion folders"));
            std::vector<AxkObjectDirectory> members;
            members.push_back(std::move(directory));
            auto entry_count = primary->entries.size();
            std::uint64_t payload_bytes{};
            for (const auto &entry : primary->entries)
                payload_bytes += entry.reader->size();
            for (const auto &source_member : companions) {
                auto member = load_directory(*source_member, cancellation);
                if (!member) {
                    if (member.error().code != "native_format_unrecognized")
                        return std::unexpected(member.error());
                    continue;
                }
                if (!member->directory.disk_identity().trusted_for_disk_set ||
                    member->directory.disk_identity().set_name != members.front().disk_identity().set_name)
                    continue;
                if (member->entries.size() > AxkObjectDirectory::maximum_entries - entry_count)
                    return std::unexpected(
                        session_error("invalid_companion_sources", "Companion set exceeds the directory entry limit"));
                entry_count += member->entries.size();
                for (const auto &entry : member->entries) {
                    if (entry.reader->size() > AxkObjectDirectory::maximum_payload_bytes - payload_bytes)
                        return std::unexpected(session_error("invalid_companion_sources",
                                                             "Companion set exceeds the directory payload limit"));
                    payload_bytes += entry.reader->size();
                }
                members.push_back(std::move(member->directory));
                matched.push_back(source_member->reference);
            }
            leaf_members = members;
            // A later disk remains independently browseable until disk one is admitted.
            if (members.size() == 1U && members.front().disk_identity().index != 1U) {
                directory = std::move(members.front());
            } else {
                auto assembled =
                    AxkObjectDirectory::open_members(std::move(members), source.relative_path, cancellation);
                if (!assembled)
                    return std::unexpected(core_error(assembled.error(), source));
                directory = std::move(*assembled);
            }
        } else {
            leaf_members.push_back(directory);
        }
    } else {
        auto recovered = append_required_companion_wave_data(directory, companions, primary->entries, cancellation);
        if (!recovered)
            return std::unexpected(recovered.error());
        matched = std::move(recovered->sources);
        if (!matched.empty()) {
            auto reopened = AxkObjectDirectory::open(std::move(primary->entries), source.relative_path, cancellation);
            if (!reopened)
                return std::unexpected(core_error(reopened.error(), source));
            directory = std::move(*reopened);
        }
    }
    std::vector<std::byte> snapshot;
    for (const auto &object : directory.stored_objects()) {
        for (const char ch : object.logical_path)
            snapshot.push_back(static_cast<std::byte>(ch));
        snapshot.push_back(std::byte{});
        const auto size = static_cast<std::uint64_t>(object.raw_payload.size());
        for (std::size_t byte = 0U; byte < sizeof(size); ++byte)
            snapshot.push_back(static_cast<std::byte>((size >> (byte * 8U)) & 0xffU));
        snapshot.insert(snapshot.end(), object.raw_payload.begin(), object.raw_payload.end());
    }
    auto summary = directory_summary(directory, source, matched);
    return OpenedDirectorySource{{MediaContainer{std::move(directory)}, std::move(matched), std::move(summary)},
                                 std::make_shared<MemoryReader>(std::move(snapshot)),
                                 std::move(leaf_members)};
}

Result<std::vector<ImageSourceRef>> sibling_directory_sources(const Sandbox &sandbox, const ImageSourceRef &source,
                                                              const std::vector<ImageSourceRef> &already_attached,
                                                              std::vector<axk::AxkObjectDirectory> selected,
                                                              bool cataloged, const CancellationToken &cancellation) {
    constexpr std::uint64_t maximum_total_bytes = 64U * 1024U * 1024U;
    auto siblings = immediate_sibling_directories(sandbox, source);
    if (!siblings)
        return std::unexpected(siblings.error());
    if (!cataloged) {
        std::vector<ImageSourceRef> result;
        for (const auto &sibling : *siblings)
            result.push_back({sibling.root_id, sibling.relative_path, ImageSourceKind::directory});
        return result;
    }
    if (selected.empty())
        return std::vector<ImageSourceRef>{};

    std::vector<std::filesystem::path> visited_paths;
    for (const auto &ref : already_attached) {
        if (ref.kind != ImageSourceKind::directory)
            continue;
        if (const auto resolved_path = sandbox.resolve_directory({ref.root_id, ref.relative_path}))
            visited_paths.push_back(*resolved_path);
    }
    auto already_visited = [&](const std::filesystem::path &path) {
        return std::ranges::any_of(visited_paths, [&](const auto &seen) {
            std::error_code ec;
            return seen == path || std::filesystem::equivalent(seen, path, ec);
        });
    };

    std::vector<axk::AxkObjectDirectory> candidate_dirs;
    std::vector<ImageSourceRef> candidate_refs;
    std::uint64_t total_bytes{};
    constexpr SandboxTreeLimits leaf_limits{AxkObjectDirectory::maximum_entries,
                                            AxkObjectDirectory::maximum_payload_bytes, 2U, 64U * 1024U};
    for (const auto &sibling : *siblings) {
        if (const auto active = cancellation.check(); !active)
            return std::unexpected(core_error(active.error(), source));
        ImageSourceRef candidate{sibling.root_id, sibling.relative_path, ImageSourceKind::directory};
        auto resolved_candidate = sandbox.resolve_directory({candidate.root_id, candidate.relative_path});
        if (!resolved_candidate || already_visited(*resolved_candidate))
            continue;
        visited_paths.push_back(std::move(*resolved_candidate));
        auto tree = sandbox.open_tree({candidate.root_id, candidate.relative_path}, leaf_limits, cancellation);
        if (!tree) {
            if (tree.error().code == "operation_cancelled")
                return std::unexpected(tree.error());
            continue;
        }
        std::uint64_t leaf_bytes{};
        bool is_leaf = true;
        bool has_catalog = false;
        for (const auto &entry : tree->entries()) {
            if (entry.kind == SandboxTreeEntryKind::directory || entry.relative_path.find('/') != std::string::npos ||
                entry.size > AxkObjectDirectory::maximum_payload_bytes - leaf_bytes) {
                is_leaf = false;
                break;
            }
            leaf_bytes += entry.size;
            if (axk::detail::is_yamaha_floppy_catalog_path(entry.relative_path))
                has_catalog = true;
        }
        if (!is_leaf || !has_catalog)
            continue;
        if (leaf_bytes > maximum_total_bytes - total_bytes)
            return std::unexpected(
                session_error("companion_discovery_limit", "Nearby folder scan exceeds 64 MiB; select explicitly"));
        total_bytes += leaf_bytes;
        std::vector<AxkObjectDirectoryEntry> entries;
        entries.reserve(tree->entries().size());
        bool open_failed = false;
        for (std::size_t i = 0U; i < tree->entries().size(); ++i) {
            if (const auto active = cancellation.check(); !active)
                return std::unexpected(core_error(active.error(), candidate));
            auto opened = tree->open_file(i);
            if (!opened) {
                open_failed = true;
                break;
            }
            entries.push_back({tree->entries()[i].relative_path, std::move(opened->reader)});
        }
        if (open_failed)
            continue;
        auto dir = AxkObjectDirectory::open(std::move(entries), candidate.relative_path, cancellation);
        if (!dir) {
            if (dir.error().code == ErrorCode::operation_cancelled)
                return std::unexpected(core_error(dir.error(), candidate));
            continue;
        }
        if (!dir->disk_identity().trusted_for_disk_set)
            continue;
        candidate_dirs.push_back(std::move(*dir));
        candidate_refs.push_back(std::move(candidate));
    }
    auto resolved = axk::formats::a_series::resolve_floppy_directory_companions(selected, candidate_dirs, cancellation);
    if (!resolved)
        return std::unexpected(core_error(resolved.error(), source));
    if (resolved->adopted_candidates.empty() && !resolved->ambiguous_requirements.empty()) {
        return std::unexpected(session_error(
            "companion_ambiguous", "Multiple nearby folders have the same disk index; select companions explicitly"));
    }
    std::vector<std::uint16_t> indices;
    indices.reserve(selected.size() + resolved->adopted_candidates.size());
    for (const auto &member : selected)
        indices.push_back(member.disk_identity().index);
    for (const auto index : resolved->adopted_candidates)
        indices.push_back(candidate_dirs.at(index).disk_identity().index);
    std::ranges::sort(indices);
    if (!resolved->adopted_candidates.empty() && (indices.empty() || indices.front() != 1U)) {
        return std::unexpected(session_error("companion_segment_not_found",
                                             "Disk 1 is missing nearby; select companion folders explicitly"));
    }
    std::vector<ImageSourceRef> result;
    result.reserve(resolved->adopted_candidates.size());
    for (const auto index : resolved->adopted_candidates)
        result.push_back(std::move(candidate_refs.at(index)));
    return result;
}
} // namespace axk::app::formats::a_series
