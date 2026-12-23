#include "formats/a_series/floppy_set.hpp"
#include "formats/a_series/support.hpp"
#include "image_sessions_internal.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <iterator>
#include <ranges>
#include <utility>

#include "axklib/formats/a_series/floppy_companions.hpp"
#include "axklib/utf8.hpp"

namespace axk::app::formats::a_series {
namespace {

std::string marker_name(axk::FloppySetMarker marker) {
    switch (marker) {
    case axk::FloppySetMarker::ordinary:
        return "ORDINARY";
    case axk::FloppySetMarker::continuation:
        return "CONTINUATION";
    case axk::FloppySetMarker::final:
        return "FINAL";
    case axk::FloppySetMarker::invalid:
        return "INVALID";
    case axk::FloppySetMarker::none:
        return "NONE";
    }
    return "NONE";
}

ImageFloppySetMember member_summary(const axk::FatImage &member) {
    const auto &identity = member.disk_identity();
    return {.index = identity.index, .label = identity.label, .marker = marker_name(identity.marker)};
}

ImageFloppySetSummary single_summary(const axk::FatImage &image) {
    const auto &identity = image.disk_identity();
    ImageFloppySetSummary result;
    result.set_label = identity.trusted_for_disk_set ? identity.set_name : identity.label;
    result.members.push_back(member_summary(image));
    if (!identity.trusted_for_disk_set || identity.marker == axk::FloppySetMarker::none) {
        result.status = ImageFloppySetStatus::single;
    } else if (identity.marker == axk::FloppySetMarker::continuation || identity.index != 1U) {
        result.status = ImageFloppySetStatus::incomplete;
        result.next_required_index =
            identity.index != 1U ? std::uint16_t{1U} : static_cast<std::uint16_t>(identity.index + 1U);
    } else {
        result.status = ImageFloppySetStatus::complete;
    }
    return result;
}

ImageFloppySetSummary set_summary(const axk::FloppyDiskSet &set) {
    ImageFloppySetSummary result;
    result.status = set.status() == axk::FloppySetStatus::complete ? ImageFloppySetStatus::complete
                                                                   : ImageFloppySetStatus::incomplete;
    result.next_required_index = set.next_required_index();
    if (!set.members().empty())
        result.set_label = set.members().front().disk_identity().set_name;
    result.members.reserve(set.members().size());
    std::ranges::transform(set.members(), std::back_inserter(result.members), member_summary);
    return result;
}

bool has_floppy_extension(std::string_view name) {
    const auto path = axk::text::path_from_utf8(name);
    if (!path)
        return false;
    auto extension = axk::text::path_to_utf8(path->extension());
    std::ranges::transform(extension, extension.begin(), [](char value) {
        return value >= 'A' && value <= 'Z' ? static_cast<char>(value + ('a' - 'A')) : value;
    });
    return extension == ".ima" || extension == ".img";
}

} // namespace

Result<OpenedFloppySource> open_floppy_source(const ImageSourceMember &primary,
                                              const std::vector<std::shared_ptr<ImageSourceMember>> &companions,
                                              const CancellationToken &cancellation) {
    const auto &source = primary.reference;
    auto media = *primary.media;
    if (const auto *archive_set = std::get_if<axk::FloppyDiskSet>(&media.storage())) {
        if (!companions.empty()) {
            return std::unexpected(
                session_error("companion_sources_unsupported", "a packaged floppy disk set is already self-contained"));
        }
        auto summary = set_summary(*archive_set);
        return OpenedFloppySource{.media = std::move(media), .companion_sources = {}, .summary = std::move(summary)};
    }

    const auto *primary_fat = std::get_if<axk::FatImage>(&media.storage());
    if (primary_fat == nullptr) {
        if (!companions.empty()) {
            return std::unexpected(session_error("companion_sources_unsupported",
                                                 "companion image files can only be attached to a FAT12 floppy"));
        }
        return std::unexpected(session_error("companion_sources_unsupported", "the image is not a FAT12 floppy"));
    }
    if (companions.empty()) {
        auto summary = single_summary(*primary_fat);
        return OpenedFloppySource{.media = std::move(media), .companion_sources = {}, .summary = std::move(summary)};
    }

    std::vector<axk::FatImage> members{*primary_fat};
    std::vector<ImageSourceRef> references;
    for (const auto &candidate : companions) {
        const auto *member = candidate->media ? std::get_if<axk::FatImage>(&candidate->media->storage()) : nullptr;
        if (!member || candidate->reference.kind != ImageSourceKind::file)
            return std::unexpected(
                session_error("invalid_companion_sources", "A raw floppy set requires admitted FAT image files"));
        members.push_back(*member);
        references.push_back(candidate->reference);
    }
    auto set = axk::FloppyDiskSet::open(std::move(members), source.relative_path, cancellation);
    if (!set)
        return std::unexpected(core_error(set.error(), source));
    auto summary = set_summary(*set);
    return OpenedFloppySource{.media = MediaContainer{std::move(*set)},
                              .companion_sources = std::move(references),
                              .summary = std::move(summary)};
}

Result<std::vector<ImageSourceRef>>
immediate_sibling_floppy_sources(const Sandbox &sandbox, const ImageSourceRef &source,
                                 const std::vector<ImageSourceRef> &already_attached,
                                 std::vector<axk::FatImage> selected, const CancellationToken &cancellation) {
    constexpr std::uint64_t maximum_file_bytes = 4U * 1024U * 1024U;
    constexpr std::uint64_t maximum_total_bytes = 64U * 1024U * 1024U;
    const auto source_path = axk::text::path_from_utf8(source.relative_path);
    if (!source_path || source_path->filename().empty() || selected.empty())
        return std::vector<ImageSourceRef>{};
    const auto parent = axk::text::path_to_utf8(source_path->parent_path());
    auto listing = image_sessions_internal::list_bounded_directory(sandbox, {source.root_id, parent}, 1024U);
    if (!listing)
        return std::unexpected(listing.error());

    std::vector<std::filesystem::path> visited_paths;
    for (const auto &ref : already_attached) {
        if (ref.kind != ImageSourceKind::file)
            continue;
        if (const auto resolved_path = sandbox.resolve_file({ref.root_id, ref.relative_path}))
            visited_paths.push_back(*resolved_path);
    }
    auto already_visited = [&](const std::filesystem::path &path) {
        return std::ranges::any_of(visited_paths, [&](const auto &seen) {
            std::error_code ec;
            return seen == path || std::filesystem::equivalent(seen, path, ec);
        });
    };

    std::vector<axk::FatImage> candidate_images;
    std::vector<ImageSourceRef> candidate_refs;
    std::uint64_t total_bytes{};
    for (const auto &entry : *listing) {
        if (const auto active = cancellation.check(); !active)
            return std::unexpected(core_error(active.error(), source));
        if (entry.kind != DirectoryEntryKind::file || entry.relative_path == source.relative_path ||
            !has_floppy_extension(entry.name)) {
            continue;
        }
        if (entry.size && *entry.size > maximum_file_bytes)
            continue;
        ImageSourceRef candidate{source.root_id, entry.relative_path, ImageSourceKind::file};
        auto resolved_candidate = sandbox.resolve_file({candidate.root_id, candidate.relative_path});
        if (!resolved_candidate || already_visited(*resolved_candidate))
            continue;
        visited_paths.push_back(std::move(*resolved_candidate));
        auto opened = sandbox.open_file({candidate.root_id, candidate.relative_path});
        if (!opened)
            continue;
        if (opened->size > maximum_file_bytes)
            continue;
        if (opened->size > maximum_total_bytes - total_bytes)
            return std::unexpected(
                session_error("companion_discovery_limit", "Nearby floppy scan exceeds 64 MiB; select explicitly"));
        total_bytes += opened->size;
        auto image = axk::FatImage::open(opened->reader, opened->filename, cancellation);
        if (!image) {
            if (image.error().code == ErrorCode::operation_cancelled)
                return std::unexpected(core_error(image.error(), candidate));
            continue;
        }
        if (!image->disk_identity().trusted_for_disk_set)
            continue;
        candidate_images.push_back(std::move(*image));
        candidate_refs.push_back(std::move(candidate));
    }
    auto resolved = axk::formats::a_series::resolve_floppy_companions(selected, candidate_images, cancellation);
    if (!resolved)
        return std::unexpected(core_error(resolved.error(), source));
    if (resolved->adopted_candidates.empty() && !resolved->ambiguous_requirements.empty()) {
        return std::unexpected(
            session_error("companion_ambiguous",
                          "Multiple nearby floppy images match the same disk index; select companions explicitly"));
    }
    // Open sessions require a contiguous disk set starting at Disk 1; avoid returning an unopenable partial chain.
    std::vector<std::uint16_t> indices;
    indices.reserve(selected.size() + resolved->adopted_candidates.size());
    for (const auto &member : selected)
        indices.push_back(member.disk_identity().index);
    for (const auto index : resolved->adopted_candidates)
        indices.push_back(candidate_images.at(index).disk_identity().index);
    std::ranges::sort(indices);
    if (!resolved->adopted_candidates.empty() && (indices.empty() || indices.front() != 1U)) {
        return std::unexpected(session_error("companion_segment_not_found",
                                             "Disk 1 is missing nearby; select companion disks explicitly"));
    }
    std::vector<ImageSourceRef> result;
    result.reserve(resolved->adopted_candidates.size());
    for (const auto index : resolved->adopted_candidates)
        result.push_back(std::move(candidate_refs.at(index)));
    return result;
}

} // namespace axk::app::formats::a_series
