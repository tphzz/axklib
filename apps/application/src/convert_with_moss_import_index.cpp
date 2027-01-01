#include "convert_with_moss_operations_internal.hpp"

#include <algorithm>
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
#include <tuple>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "axklib/catalog.hpp"
#include "axklib/media.hpp"
#include "axklib/object.hpp"
#include "axklib/package.hpp"
#include "axklib/relationship.hpp"
#include "axklib/utf8.hpp"
#include "package_operations_internal.hpp"

namespace axk::app::convert_with_moss_internal {
namespace {

using package_operations_internal::core_error;

bool is_closure_relationship(std::string_view type) noexcept {
    return type == "SBNK_LEFT_MEMBER_TO_SMPL" || type == "SBNK_RIGHT_MEMBER_TO_SMPL" || type == "SBAC_SLOT_TO_SBNK" ||
           type == "PROG_ASSIGNMENT_TO_SBAC" || type == "PROG_ASSIGNMENT_TO_SBNK";
}

void tally_object_type(axk::ObjectType type, StagedConvertWithMossObjectCounts &counts) noexcept {
    switch (type) {
    case axk::ObjectType::prog:
        ++counts.programs;
        break;
    case axk::ObjectType::sbac:
        ++counts.sample_banks;
        break;
    case axk::ObjectType::sbnk:
        ++counts.samples;
        break;
    case axk::ObjectType::smpl:
        ++counts.wave_data;
        break;
    case axk::ObjectType::sequ:
        ++counts.sequences;
        break;
    case axk::ObjectType::prf3:
    case axk::ObjectType::unknown:
        break;
    }
}

std::string_view wire_package_kind(axk::PackageKind kind) noexcept {
    switch (kind) {
    case axk::PackageKind::volume:
        return "VOLUME";
    case axk::PackageKind::program:
        return "PROGRAM";
    case axk::PackageKind::sbac:
        return "SBAC";
    case axk::PackageKind::sbnk:
        return "SBNK";
    case axk::PackageKind::smpl:
        return "SMPL";
    case axk::PackageKind::sequence:
        return "SEQUENCE";
    case axk::PackageKind::bundle:
        return "BUNDLE";
    }
    return "BUNDLE";
}

std::string_view wire_root_kind(axk::PackageRootKind kind) noexcept {
    switch (kind) {
    case axk::PackageRootKind::volume:
        return "VOLUME";
    case axk::PackageRootKind::prog:
        return "PROG";
    case axk::PackageRootKind::sbac:
        return "SBAC";
    case axk::PackageRootKind::sbnk:
        return "SBNK";
    case axk::PackageRootKind::smpl:
        return "SMPL";
    case axk::PackageRootKind::sequ:
        return "SEQU";
    }
    return "VOLUME";
}

axk::PackageKind package_kind_for_object_type(axk::ObjectType type) noexcept {
    switch (type) {
    case axk::ObjectType::prog:
        return axk::PackageKind::program;
    case axk::ObjectType::sbac:
        return axk::PackageKind::sbac;
    case axk::ObjectType::sbnk:
        return axk::PackageKind::sbnk;
    case axk::ObjectType::smpl:
        return axk::PackageKind::smpl;
    case axk::ObjectType::sequ:
        return axk::PackageKind::sequence;
    case axk::ObjectType::prf3:
    case axk::ObjectType::unknown:
        return axk::PackageKind::bundle;
    }
    return axk::PackageKind::bundle;
}

axk::PackageRootKind root_kind_for_object_type(axk::ObjectType type) noexcept {
    switch (type) {
    case axk::ObjectType::prog:
        return axk::PackageRootKind::prog;
    case axk::ObjectType::sbac:
        return axk::PackageRootKind::sbac;
    case axk::ObjectType::sbnk:
        return axk::PackageRootKind::sbnk;
    case axk::ObjectType::smpl:
        return axk::PackageRootKind::smpl;
    case axk::ObjectType::sequ:
        return axk::PackageRootKind::sequ;
    case axk::ObjectType::prf3:
    case axk::ObjectType::unknown:
        return axk::PackageRootKind::volume;
    }
    return axk::PackageRootKind::volume;
}

struct ClosureStats {
    std::set<std::string, std::less<>> keys;
    StagedConvertWithMossObjectCounts counts;
    std::uint64_t total_payload_bytes{};
};

ClosureStats compute_closure_stats(const std::vector<std::string> &seed_keys, const axk::RelationshipGraph &graph,
                                   const std::unordered_map<std::string, const axk::ObjectSnapshot *> &objects_by_key,
                                   const std::unordered_map<std::string, std::uint64_t> &stored_sizes_by_key) {
    ClosureStats stats;
    std::vector<std::string> queue = seed_keys;
    for (std::size_t cursor = 0U; cursor < queue.size(); ++cursor) {
        const auto &key = queue[cursor];
        if (!stats.keys.insert(key).second)
            continue;
        const auto obj_it = objects_by_key.find(key);
        if (obj_it == objects_by_key.end())
            continue;
        tally_object_type(obj_it->second->object.header.type, stats.counts);
        if (const auto sz_it = stored_sizes_by_key.find(key); sz_it != stored_sizes_by_key.end())
            stats.total_payload_bytes += sz_it->second;
        for (const auto *rel : graph.children(key)) {
            if (rel->quality != axk::RelationshipQuality::known || !rel->target_key)
                continue;
            if (!is_closure_relationship(rel->type))
                continue;
            if (rel->type.starts_with("PROG_ASSIGNMENT_TO_") && !axk::is_program_assignment_row(*rel))
                continue;
            if (objects_by_key.contains(*rel->target_key))
                queue.push_back(*rel->target_key);
        }
    }
    return stats;
}

} // namespace

std::string format_staged_item_display_name(std::string_view header_name, std::optional<std::string_view> program_name,
                                            std::string_view fallback_volume_name) {
    const auto sanitize = [](std::string_view raw) {
        std::string cleaned;
        cleaned.reserve(raw.size());
        for (const char ch : raw) {
            const auto byte = static_cast<unsigned char>(ch);
            cleaned.push_back((byte < 0x20U || byte >= 0x7fU) ? ' ' : ch);
        }
        std::size_t start = 0U;
        while (start < cleaned.size() && cleaned[start] == ' ')
            ++start;
        std::size_t end = cleaned.size();
        while (end > start && cleaned[end - 1U] == ' ')
            --end;
        return cleaned.substr(start, end - start);
    };
    const std::string clean_header = sanitize(header_name);
    const std::string clean_prog = program_name ? sanitize(*program_name) : std::string{};
    if (!clean_prog.empty() && clean_prog != clean_header)
        return clean_header.empty() ? clean_prog : (clean_header + ": " + clean_prog);
    return clean_header.empty() ? std::string{fallback_volume_name} : clean_header;
}

Json staged_item_json(const StagedConvertWithMossItem &item) {
    Json issues = Json::array();
    for (const auto &issue : item.issues) {
        issues.push_back({{"code", issue.code}, {"message", issue.message}, {"fatal", issue.fatal}});
    }
    return {
        {"stagedItemId", item.staged_item_id},
        {"sourceImageIndex", item.source_image_index},
        {"sourceFilename", item.source_filename},
        {"packageKind", std::string{wire_package_kind(item.package_kind)}},
        {"rootKind", std::string{wire_root_kind(item.root_kind)}},
        {"displayName", item.display_name},
        {"sourceVolumeName", item.source_volume_name},
        {"parentVolumeItemId", item.parent_volume_item_id ? Json(*item.parent_volume_item_id) : Json(nullptr)},
        {"objectCount", item.object_count},
        {"objectCounts",
         {{"programs", item.object_counts.programs},
          {"sampleBanks", item.object_counts.sample_banks},
          {"samples", item.object_counts.samples},
          {"waveData", item.object_counts.wave_data},
          {"sequences", item.object_counts.sequences}}},
        {"totalPayloadBytes", item.total_payload_bytes},
        {"valid", item.valid},
        {"issues", std::move(issues)},
    };
}

Result<void> index_items_from_hds(const std::filesystem::path &hds_path, std::size_t source_image_index,
                                  const OperationContext &context, std::size_t &next_volume_index,
                                  std::size_t &next_item_index, std::vector<StagedConvertWithMossItem> &all_items,
                                  std::vector<std::string> &warnings) {
    auto media = axk::open_media(hds_path, context.cancellation);
    if (!media)
        return std::unexpected(core_error(media.error()));
    if (media->kind() != axk::MediaKind::sfs) {
        warnings.push_back("Skipped non-SFS image produced by ConvertWithMoss: " +
                           axk::text::path_to_utf8(hds_path.filename()));
        return {};
    }
    auto inventory = axk::build_media_inventory(*media, axk::MediaObjectReadMode::decoded_metadata, 64U * 1024U * 1024U,
                                                context.cancellation);
    if (!inventory)
        return std::unexpected(core_error(inventory.error()));

    const auto graph = axk::build_relationship_graph(inventory->catalog);

    std::unordered_map<std::string, const axk::ObjectSnapshot *> objects_by_key;
    objects_by_key.reserve(inventory->catalog.objects.size());
    for (const auto &obj : inventory->catalog.objects)
        objects_by_key.emplace(obj.key, &obj);

    std::unordered_map<std::string, std::uint64_t> stored_sizes_by_key;
    stored_sizes_by_key.reserve(inventory->objects.size());
    for (const auto &desc : inventory->objects)
        stored_sizes_by_key.emplace(desc.key, desc.size);

    struct VolumeBucket {
        std::string volume_name;
        std::vector<const axk::ObjectSnapshot *> objects;
    };
    std::map<std::pair<std::uint8_t, std::uint32_t>, VolumeBucket> volumes;
    for (const auto &obj : inventory->catalog.objects) {
        if (!obj.placement)
            continue;
        auto &bucket = volumes[{obj.placement->partition.value, obj.placement->volume_directory.value}];
        if (bucket.volume_name.empty())
            bucket.volume_name = obj.placement->volume_name;
        bucket.objects.push_back(&obj);
    }
    if (volumes.empty()) {
        warnings.push_back("Converted image contained no A-Series volumes: " +
                           axk::text::path_to_utf8(hds_path.filename()));
        return {};
    }

    const std::string hds_stem = safe_filename_component(axk::text::path_to_utf8(hds_path.stem()), "Converted");
    const bool multi_volume = volumes.size() > 1U;

    for (const auto &[key, bucket] : volumes) {
        if (const auto checked = context.cancellation.check(); !checked)
            return std::unexpected(core_error(checked.error()));

        const std::string display_vol = safe_filename_component(bucket.volume_name, hds_stem);
        const std::string vol_item_id = "vol-" + std::to_string(next_volume_index++);

        StagedConvertWithMossObjectCounts vol_counts;
        std::uint64_t vol_payload_bytes{};
        for (const auto *obj : bucket.objects) {
            tally_object_type(obj->object.header.type, vol_counts);
            if (const auto sz_it = stored_sizes_by_key.find(obj->key); sz_it != stored_sizes_by_key.end())
                vol_payload_bytes += sz_it->second;
        }

        axk::PackageRootSelector vol_selector;
        vol_selector.kind = axk::PackageRootKind::volume;
        vol_selector.partition_index = key.first;
        vol_selector.volume_directory_id = key.second;
        vol_selector.volume_name = bucket.volume_name;

        StagedConvertWithMossItem vol_item;
        vol_item.staged_item_id = vol_item_id;
        vol_item.source_image_index = source_image_index;
        vol_item.source_filename = multi_volume ? (hds_stem + " - " + display_vol + ".axkvol") : (hds_stem + ".axkvol");
        vol_item.package_kind = axk::PackageKind::volume;
        vol_item.root_kind = axk::PackageRootKind::volume;
        vol_item.display_name = bucket.volume_name.empty() ? hds_stem : bucket.volume_name;
        vol_item.source_volume_name = vol_item.display_name;
        vol_item.selector = std::move(vol_selector);
        vol_item.object_count = bucket.objects.size();
        vol_item.object_counts = vol_counts;
        vol_item.total_payload_bytes = vol_payload_bytes;
        vol_item.valid = true;
        all_items.push_back(std::move(vol_item));

        std::set<std::string, std::less<>> owned_keys;
        const auto add_leaf_items_for_type = [&](axk::ObjectType target_type, std::string_view id_prefix) {
            std::vector<const axk::ObjectSnapshot *> candidates;
            for (const auto *obj : bucket.objects) {
                if (obj->object.header.type == target_type && !owned_keys.contains(obj->key))
                    candidates.push_back(obj);
            }
            std::ranges::sort(candidates, [](const auto *left, const auto *right) {
                const auto left_entry = left->placement ? left->placement->entry_name : std::string{};
                const auto right_entry = right->placement ? right->placement->entry_name : std::string{};
                return std::tuple{left_entry, left->object.header.name, left->key} <
                       std::tuple{right_entry, right->object.header.name, right->key};
            });
            for (const auto *obj : candidates) {
                const auto stats = compute_closure_stats({obj->key}, graph, objects_by_key, stored_sizes_by_key);
                owned_keys.insert(stats.keys.begin(), stats.keys.end());

                const auto pkg_kind = package_kind_for_object_type(target_type);
                const auto root_kind = root_kind_for_object_type(target_type);
                std::optional<std::string_view> prog_name;
                if (const auto *prog = std::get_if<axk::CurrentProg>(&obj->object.payload); prog != nullptr)
                    prog_name = prog->program_name;
                const std::string item_display =
                    format_staged_item_display_name(obj->object.header.name, prog_name, display_vol);
                const std::string ext{axk::required_package_extension(pkg_kind)};

                axk::PackageRootSelector selector;
                selector.kind = root_kind;
                selector.partition_index = key.first;
                selector.volume_directory_id = key.second;
                selector.volume_name = bucket.volume_name;
                selector.object_name = obj->object.header.name;
                selector.object_key = obj->key;

                StagedConvertWithMossItem item;
                item.staged_item_id = std::string{id_prefix} + std::to_string(next_item_index++);
                item.source_image_index = source_image_index;
                item.source_filename = safe_filename_component(item_display, "Object") + ext;
                item.package_kind = pkg_kind;
                item.root_kind = root_kind;
                item.display_name = item_display;
                item.source_volume_name = bucket.volume_name.empty() ? hds_stem : bucket.volume_name;
                item.parent_volume_item_id = vol_item_id;
                item.selector = std::move(selector);
                item.object_count = stats.keys.size();
                item.object_counts = stats.counts;
                item.total_payload_bytes = stats.total_payload_bytes;
                item.valid = true;
                all_items.push_back(std::move(item));
            }
        };

        add_leaf_items_for_type(axk::ObjectType::prog, "prog-");
        add_leaf_items_for_type(axk::ObjectType::sbac, "item-");
        add_leaf_items_for_type(axk::ObjectType::sbnk, "item-");
        add_leaf_items_for_type(axk::ObjectType::smpl, "item-");
        add_leaf_items_for_type(axk::ObjectType::sequ, "item-");
    }
    return {};
}

} // namespace axk::app::convert_with_moss_internal
