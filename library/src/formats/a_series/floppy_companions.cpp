#include "axklib/formats/a_series/floppy_companions.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace axk::formats::a_series {
namespace {

constexpr std::uint16_t catalog_file_records = 224U;

std::optional<std::uint16_t> catalog_slot_from_filename(std::string_view filename) {
    if (filename.size() < 4U || filename[filename.size() - 4U] != '.')
        return std::nullopt;
    std::uint16_t result{};
    for (const auto character : filename.substr(filename.size() - 3U)) {
        if (character < '0' || character > '9')
            return std::nullopt;
        result = static_cast<std::uint16_t>(result * 10U + static_cast<unsigned int>(character - '0'));
    }
    return result < catalog_file_records ? std::optional<std::uint16_t>{result} : std::nullopt;
}

struct SmplKey {
    std::string catalog_series_path;
    std::string object_name;
    std::array<std::byte, 64> normalized_header{};
    std::uint32_t total_bytes{};

    auto operator<=>(const SmplKey &) const = default;
};

struct SmplSegment {
    SmplKey key;
    std::uint32_t offset{};
    std::uint32_t bytes{};

    [[nodiscard]] bool has_previous() const noexcept { return offset > 0U; }
    [[nodiscard]] bool has_next() const noexcept {
        return static_cast<std::uint64_t>(offset) + bytes < key.total_bytes;
    }
};

struct MemberProfile {
    FloppyDiskIdentity identity;
    bool selected{};
    std::size_t source_index{};
    std::vector<SmplSegment> segments;
};

std::string upper_ascii(std::string_view text) {
    std::string result(text);
    for (auto &ch : result) {
        if (ch >= 'a' && ch <= 'z')
            ch = static_cast<char>(ch - ('a' - 'A'));
    }
    return result;
}

bool is_blank_set_name(std::string_view name) {
    return std::ranges::all_of(name, [](char ch) { return ch == ' '; });
}

std::optional<SmplSegment> make_smpl_segment(const MediaObject &object, std::string_view catalog_path) {
    const auto &header = object.decoded.header;
    if (header.type != ObjectType::smpl)
        return std::nullopt;
    const bool continuation =
        header.payload_offset_0x24 != 0U || header.payload_bytes_0x20 != header.payload_bytes_0x1c;
    if (!continuation)
        return std::nullopt;
    auto normalized = header.raw_prefix;
    std::fill(normalized.begin() + 0x20, normalized.begin() + 0x28, std::byte{});
    auto series = upper_ascii(catalog_path);
    if (series.size() >= 2U && std::ranges::all_of(std::string_view{series}.substr(series.size() - 2U),
                                                   [](char ch) { return ch >= '0' && ch <= '9'; })) {
        series.resize(series.size() - 2U);
    }
    return SmplSegment{
        SmplKey{std::move(series), header.name, normalized, header.payload_bytes_0x1c},
        header.payload_offset_0x24,
        header.payload_bytes_0x20,
    };
}

Result<MemberProfile> profile_fat_member(const FatImage &image, bool selected, std::size_t source_index,
                                         const CancellationToken &cancellation) {
    MemberProfile profile{image.disk_identity(), selected, source_index, {}};
    if (!profile.identity.trusted_for_disk_set || !image.yamaha_catalog())
        return profile;
    auto objects = image.objects(MediaObjectReadMode::decoded_metadata, 64U * 1024U * 1024U, cancellation);
    if (!objects)
        return std::unexpected{objects.error()};
    for (const auto &object : *objects) {
        if (object.decoded.header.type != ObjectType::smpl)
            continue;
        const auto file = std::ranges::find(image.files(), object.logical_path, &FatFile::path);
        if (file == image.files().end())
            continue;
        const auto slot = catalog_slot_from_filename(file->name);
        if (!slot)
            continue;
        const auto entry = std::ranges::find(image.yamaha_catalog()->files, *slot, &YamahaFloppyCatalogEntry::slot);
        if (entry == image.yamaha_catalog()->files.end())
            continue;
        if (auto segment = make_smpl_segment(object, entry->logical_path))
            profile.segments.push_back(std::move(*segment));
    }
    return profile;
}

Result<MemberProfile> profile_directory_member(const AxkObjectDirectory &directory, bool selected,
                                               std::size_t source_index, const CancellationToken &cancellation) {
    if (const auto check = cancellation.check(); !check)
        return std::unexpected{check.error()};
    MemberProfile profile{directory.disk_identity(), selected, source_index, {}};
    if (!profile.identity.trusted_for_disk_set || !directory.yamaha_catalog() || directory.disk_members().size() != 1U)
        return profile;
    for (const auto &object : directory.stored_objects()) {
        if (object.decoded.header.type != ObjectType::smpl)
            continue;
        const auto slot = catalog_slot_from_filename(object.logical_path);
        if (!slot)
            continue;
        const auto entry = std::ranges::find(directory.yamaha_catalog()->files, *slot, &YamahaFloppyCatalogEntry::slot);
        if (entry == directory.yamaha_catalog()->files.end())
            continue;
        if (auto segment = make_smpl_segment(object, entry->logical_path))
            profile.segments.push_back(std::move(*segment));
    }
    return profile;
}

bool adjacent_compatible(const MemberProfile &left, const MemberProfile &right) {
    if (left.identity.index + 1U != right.identity.index || left.identity.marker != FloppySetMarker::continuation)
        return false;
    std::vector<const SmplSegment *> left_dangling;
    std::vector<const SmplSegment *> right_incoming;
    for (const auto &segment : left.segments) {
        if (segment.has_next())
            left_dangling.push_back(&segment);
    }
    for (const auto &segment : right.segments) {
        if (segment.has_previous())
            right_incoming.push_back(&segment);
    }
    if (left_dangling.empty() && right_incoming.empty())
        return !is_blank_set_name(left.identity.set_name);
    for (const auto *segment : left_dangling) {
        const auto expected_offset = static_cast<std::uint64_t>(segment->offset) + segment->bytes;
        const bool matched = std::ranges::any_of(right_incoming, [&](const SmplSegment *candidate) {
            return candidate->key == segment->key && candidate->offset == expected_offset;
        });
        if (!matched)
            return false;
    }
    for (const auto *segment : right_incoming) {
        const bool matched = std::ranges::any_of(left_dangling, [&](const SmplSegment *candidate) {
            return candidate->key == segment->key &&
                   static_cast<std::uint64_t>(candidate->offset) + candidate->bytes == segment->offset;
        });
        if (!matched)
            return false;
    }
    return true;
}

template <typename VerifyFn>
Result<FloppyCompanionResolution> resolve_profiles(std::vector<MemberProfile> selected,
                                                   std::vector<MemberProfile> candidates, VerifyFn &&verify_chain,
                                                   const CancellationToken &cancellation) {
    FloppyCompanionResolution empty{};
    if (selected.empty() || selected.size() > FloppyDiskSet::maximum_members)
        return empty;
    const auto &seed_identity = selected.front().identity;
    if (!seed_identity.trusted_for_disk_set)
        return empty;
    const std::string seed_set_name = seed_identity.set_name;

    std::map<std::uint16_t, MemberProfile> resolved;
    std::optional<std::uint16_t> final_index;
    for (auto &member : selected) {
        if (const auto check = cancellation.check(); !check)
            return std::unexpected{check.error()};
        const auto &id = member.identity;
        if (!id.trusted_for_disk_set || id.set_name != seed_set_name || id.index == 0U ||
            id.index > FloppyDiskSet::maximum_members || resolved.contains(id.index)) {
            return empty;
        }
        if (id.marker == FloppySetMarker::final) {
            if (final_index.has_value())
                return empty;
            final_index = id.index;
        }
        resolved.emplace(id.index, std::move(member));
    }
    if (final_index.has_value() && *final_index < resolved.rbegin()->first)
        return empty;

    // Check if selected already forms a complete contiguous set 1..K ending with final.
    bool already_complete = final_index.has_value() && resolved.size() == *final_index;
    if (already_complete) {
        for (std::uint16_t index = 1U; index <= *final_index; ++index) {
            const auto it = resolved.find(index);
            if (it == resolved.end() ||
                (index < *final_index && it->second.identity.marker != FloppySetMarker::continuation)) {
                already_complete = false;
                break;
            }
        }
    }
    if (already_complete)
        return empty;

    const auto max_selected_index = resolved.rbegin()->first;
    std::map<std::uint16_t, std::vector<MemberProfile>> candidates_by_index;
    for (auto &candidate : candidates) {
        const auto &id = candidate.identity;
        if (!id.trusted_for_disk_set || id.set_name != seed_set_name || id.index == 0U ||
            id.index > FloppyDiskSet::maximum_members || resolved.contains(id.index)) {
            continue;
        }
        if (final_index.has_value() && id.index >= *final_index)
            continue;
        if (id.marker == FloppySetMarker::final && id.index <= max_selected_index)
            continue;
        candidates_by_index[id.index].push_back(std::move(candidate));
    }

    std::set<std::uint16_t> ambiguous_indices;
    bool progress = true;
    while (progress) {
        if (const auto check = cancellation.check(); !check)
            return std::unexpected{check.error()};
        progress = false;
        std::set<std::uint16_t> frontier;
        for (const auto &[index, member] : resolved) {
            if (member.identity.marker == FloppySetMarker::continuation && index < FloppyDiskSet::maximum_members &&
                !resolved.contains(static_cast<std::uint16_t>(index + 1U)) &&
                (!final_index.has_value() || static_cast<std::uint16_t>(index + 1U) < *final_index)) {
                frontier.insert(static_cast<std::uint16_t>(index + 1U));
            }
            if (index > 1U && !resolved.contains(static_cast<std::uint16_t>(index - 1U)))
                frontier.insert(static_cast<std::uint16_t>(index - 1U));
        }

        const auto current_max = resolved.rbegin()->first;
        for (const auto target : frontier) {
            const auto bucket = candidates_by_index.find(target);
            if (bucket == candidates_by_index.end())
                continue;
            const auto left_it = resolved.find(static_cast<std::uint16_t>(target - 1U));
            const auto right_it = resolved.find(static_cast<std::uint16_t>(target + 1U));
            std::vector<const MemberProfile *> matches;
            for (const auto &candidate : bucket->second) {
                if ((target < current_max || final_index.has_value()) &&
                    candidate.identity.marker != FloppySetMarker::continuation) {
                    continue;
                }
                if (left_it != resolved.end() && !adjacent_compatible(left_it->second, candidate))
                    continue;
                if (right_it != resolved.end() && !adjacent_compatible(candidate, right_it->second))
                    continue;
                matches.push_back(&candidate);
            }
            if (matches.size() == 1U) {
                MemberProfile chosen = *matches.front();
                if (chosen.identity.marker == FloppySetMarker::final)
                    final_index = target;
                resolved.emplace(target, std::move(chosen));
                ambiguous_indices.erase(target);
                progress = true;
            } else if (matches.size() > 1U) {
                ambiguous_indices.insert(target);
            } else {
                ambiguous_indices.erase(target);
            }
        }
    }

    // Verify full library assembly compatibility when adopting companions.
    const bool has_adopted = std::ranges::any_of(resolved, [](const auto &entry) { return !entry.second.selected; });
    if (has_adopted) {
        std::vector<const MemberProfile *> ordered;
        ordered.reserve(resolved.size());
        for (const auto &[index, member] : resolved) {
            static_cast<void>(index);
            ordered.push_back(&member);
        }
        auto verified = verify_chain(ordered);
        if (!verified)
            return std::unexpected{verified.error()};
        if (!*verified) {
            std::erase_if(resolved, [](const auto &entry) { return !entry.second.selected; });
            final_index.reset();
            for (const auto &[index, member] : resolved) {
                if (member.identity.marker == FloppySetMarker::final)
                    final_index = index;
            }
        }
    }

    FloppyCompanionResolution result;
    result.needs_companions = true;
    for (const auto &[index, member] : resolved) {
        static_cast<void>(index);
        if (!member.selected)
            result.adopted_candidates.push_back(member.source_index);
    }

    const auto highest_index = resolved.rbegin()->first;
    for (std::uint16_t index = 1U; index < highest_index; ++index) {
        if (resolved.contains(index))
            continue;
        const auto name = std::format("Disk {}", index);
        const bool is_ambiguous = ambiguous_indices.contains(index);
        result.requirements.push_back(
            {index, name,
             is_ambiguous ? FloppyCompanionRequirementState::ambiguous : FloppyCompanionRequirementState::missing});
        if (is_ambiguous)
            result.ambiguous_requirements.push_back(name);
    }
    if (resolved.rbegin()->second.identity.marker == FloppySetMarker::continuation &&
        highest_index < FloppyDiskSet::maximum_members) {
        const auto next = static_cast<std::uint16_t>(highest_index + 1U);
        const auto name = std::format("Disk {}", next);
        const bool is_ambiguous = ambiguous_indices.contains(next);
        result.requirements.push_back(
            {next, name,
             is_ambiguous ? FloppyCompanionRequirementState::ambiguous : FloppyCompanionRequirementState::missing});
        if (is_ambiguous)
            result.ambiguous_requirements.push_back(name);
    }
    return result;
}

bool is_contiguous_from_one(std::span<const MemberProfile *const> ordered) {
    for (std::size_t i = 0U; i < ordered.size(); ++i) {
        if (ordered[i]->identity.index != static_cast<std::uint16_t>(i + 1U))
            return false;
    }
    return !ordered.empty();
}

} // namespace

Result<FloppyCompanionResolution> resolve_floppy_companions(std::span<const FatImage> selected,
                                                            std::span<const FatImage> candidates,
                                                            const CancellationToken &cancellation) {
    std::vector<MemberProfile> selected_profiles;
    selected_profiles.reserve(selected.size());
    for (std::size_t i = 0U; i < selected.size(); ++i) {
        auto profile = profile_fat_member(selected[i], true, i, cancellation);
        if (!profile)
            return std::unexpected{profile.error()};
        selected_profiles.push_back(std::move(*profile));
    }
    std::vector<MemberProfile> candidate_profiles;
    candidate_profiles.reserve(candidates.size());
    for (std::size_t i = 0U; i < candidates.size(); ++i) {
        auto profile = profile_fat_member(candidates[i], false, i, cancellation);
        if (!profile) {
            if (profile.error().code == ErrorCode::operation_cancelled)
                return std::unexpected{profile.error()};
            continue;
        }
        candidate_profiles.push_back(std::move(*profile));
    }
    return resolve_profiles(
        std::move(selected_profiles), std::move(candidate_profiles),
        [&](std::span<const MemberProfile *const> ordered) -> Result<bool> {
            if (!is_contiguous_from_one(ordered))
                return true;
            std::vector<FatImage> members;
            members.reserve(ordered.size());
            for (const auto *item : ordered) {
                members.push_back(item->selected ? selected[item->source_index] : candidates[item->source_index]);
            }
            auto set = FloppyDiskSet::open(std::move(members), {}, cancellation);
            if (!set) {
                if (set.error().code == ErrorCode::operation_cancelled)
                    return std::unexpected{set.error()};
                return false;
            }
            auto objects = set->objects(MediaObjectReadMode::complete, 64U * 1024U * 1024U, cancellation);
            if (!objects) {
                if (objects.error().code == ErrorCode::operation_cancelled)
                    return std::unexpected{objects.error()};
                return false;
            }
            return true;
        },
        cancellation);
}

Result<FloppyCompanionResolution> resolve_floppy_directory_companions(std::span<const AxkObjectDirectory> selected,
                                                                      std::span<const AxkObjectDirectory> candidates,
                                                                      const CancellationToken &cancellation) {
    std::vector<MemberProfile> selected_profiles;
    selected_profiles.reserve(selected.size());
    for (std::size_t i = 0U; i < selected.size(); ++i) {
        auto profile = profile_directory_member(selected[i], true, i, cancellation);
        if (!profile)
            return std::unexpected{profile.error()};
        selected_profiles.push_back(std::move(*profile));
    }
    std::vector<MemberProfile> candidate_profiles;
    candidate_profiles.reserve(candidates.size());
    for (std::size_t i = 0U; i < candidates.size(); ++i) {
        auto profile = profile_directory_member(candidates[i], false, i, cancellation);
        if (!profile) {
            if (profile.error().code == ErrorCode::operation_cancelled)
                return std::unexpected{profile.error()};
            continue;
        }
        candidate_profiles.push_back(std::move(*profile));
    }
    return resolve_profiles(
        std::move(selected_profiles), std::move(candidate_profiles),
        [&](std::span<const MemberProfile *const> ordered) -> Result<bool> {
            if (!is_contiguous_from_one(ordered))
                return true;
            std::vector<AxkObjectDirectory> members;
            members.reserve(ordered.size());
            for (const auto *item : ordered) {
                members.push_back(item->selected ? selected[item->source_index] : candidates[item->source_index]);
            }
            auto assembled = AxkObjectDirectory::open_members(std::move(members), {}, cancellation);
            if (!assembled) {
                if (assembled.error().code == ErrorCode::operation_cancelled)
                    return std::unexpected{assembled.error()};
                return false;
            }
            return true;
        },
        cancellation);
}

} // namespace axk::formats::a_series
