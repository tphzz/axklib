#include "axklib/capacity_admission_internal.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "axklib/package_relocation.hpp"
#include "axklib/volume_capacity_internal.hpp"
#include "package_import_support.hpp"

namespace axk::detail {
namespace {

Error capacity_plan_error(std::string message) {
    return make_error(ErrorCode::transaction_rejected, ErrorCategory::transaction, std::move(message));
}

bool has_action(const PlannedPackageObject &object, PackageImportObjectAction action) {
    return std::ranges::contains(object.actions, action);
}

Result<SfsId> find_existing_volume_directory(const Container &container, PartitionIndex partition_index,
                                             std::string_view volume_name) {
    const auto partition = std::ranges::find(container.partitions(), partition_index, &Partition::index);
    if (partition == container.partitions().end())
        return std::unexpected{
            make_error(ErrorCode::object_missing, ErrorCategory::object, "Capacity destination partition is missing")};
    const auto root_id = locate_partition_root_record(*partition);
    if (!root_id)
        return std::unexpected{root_id.error()};
    const auto root = std::ranges::find(partition->records, *root_id, &IndexRecord::sfs_id);
    if (root == partition->records.end())
        return std::unexpected{
            make_error(ErrorCode::object_missing, ErrorCategory::object, "Capacity destination root is missing")};
    const DirectoryEntry *placement{};
    for (const auto &entry : root->directory_entries) {
        if (entry.state == DirectoryEntryState::live && entry.name == volume_name) {
            if (placement)
                return std::unexpected{make_error(ErrorCode::relationship_ambiguous, ErrorCategory::relationship,
                                                  "Capacity destination has multiple physical placements")};
            placement = &entry;
        }
    }
    if (!placement || !placement->target_link_id)
        return std::unexpected{
            make_error(ErrorCode::object_missing, ErrorCategory::object, "Capacity destination volume is missing")};
    const auto volume = std::ranges::find(partition->records, placement->target_link_id, &IndexRecord::directory_id);
    if (volume == partition->records.end())
        return std::unexpected{make_error(ErrorCode::object_missing, ErrorCategory::object,
                                          "Capacity destination volume record is missing")};
    return volume->sfs_id;
}

void rebuild_program_row_metadata(CapacityObject &object) {
    object.references.clear();
    object.empty_counted_rows = 0U;
    object.inactive_row_handles.clear();
    object.canonical_row_handles = true;
    for (const auto &row : object.rows) {
        if (row.name.front() != std::byte{}) {
            object.references.push_back({row.type, row.name, row.raw_handle});
            object.canonical_row_handles &= row.raw_handle == 0U;
        } else {
            ++object.empty_counted_rows;
            if (row.raw_handle != 0U)
                object.inactive_row_handles.push_back(row.raw_handle);
        }
    }
}

Result<void> apply_existing_program_adjustments(ScannedCapacityVolume &scanned, const PackageImportPlan &plan,
                                                const std::map<std::string, SfsId, std::less<>> &sfs_id_by_key) {
    const auto prog_category = std::ranges::find(scanned.categories, std::string{"PROG"}, &ScannedCategory::name);
    for (const auto &adjustment : plan.program_assignment_adjustments) {
        if (adjustment.origin != PackageProgramAssignmentOrigin::existing_program ||
            adjustment.partition_index != scanned.volume.partition.value ||
            adjustment.volume_name != scanned.volume.name) {
            continue;
        }
        if (prog_category == scanned.categories.end())
            return std::unexpected{capacity_plan_error("planned existing Program adjustment category is unavailable")};
        ScannedCategorySlot *target_slot{};
        if (adjustment.existing_object_key) {
            if (const auto found_id = sfs_id_by_key.find(*adjustment.existing_object_key);
                found_id != sfs_id_by_key.end()) {
                for (auto &slot : prog_category->slots) {
                    if (slot.state == DirectoryEntryState::live && slot.sfs_id == found_id->second) {
                        target_slot = &slot;
                        break;
                    }
                }
            }
        }
        if (target_slot == nullptr) {
            for (auto &slot : prog_category->slots) {
                if (slot.state == DirectoryEntryState::live && slot.name == adjustment.program_slot) {
                    if (target_slot != nullptr)
                        return std::unexpected{
                            capacity_plan_error("planned existing Program adjustment owner is ambiguous")};
                    target_slot = &slot;
                }
            }
        }
        if (target_slot == nullptr || !target_slot->object)
            return std::unexpected{capacity_plan_error("planned existing Program adjustment owner is unavailable")};
        auto &object = *target_slot->object;
        if (adjustment.assignment_ordinal >= object.rows.size())
            return std::unexpected{capacity_plan_error("Program assignment adjustment row is unavailable")};
        object.rows[adjustment.assignment_ordinal] = {ObjectType::unknown, {}, 0U};
        rebuild_program_row_metadata(object);
    }
    return {};
}

Result<void> apply_planned_objects(ScannedCapacityVolume &scanned, std::span<const PortablePackage> packages,
                                   const PackageImportPlan &plan, const CancellationToken &cancellation) {
    std::set<std::uint32_t> updated_reused_sfs_ids;
    for (const auto &object : plan.objects) {
        if (const auto checked = cancellation.check(); !checked)
            return std::unexpected{checked.error()};
        if (object.partition_index != scanned.volume.partition.value || object.volume_name != scanned.volume.name)
            continue;
        const bool inserted = has_action(object, PackageImportObjectAction::insert);
        if (!inserted) {
            if (!has_action(object, PackageImportObjectAction::reuse) ||
                !has_action(object, PackageImportObjectAction::relocate)) {
                continue;
            }
            if (!object.target_sfs_id || (object.object_type != "SMPL" && object.object_type != "SBNK" &&
                                          object.object_type != "SBAC" && object.object_type != "PROG")) {
                return std::unexpected{
                    capacity_plan_error("planned reused relocation is not a supported fixed object")};
            }
            if (!updated_reused_sfs_ids.emplace(*object.target_sfs_id).second)
                continue;
            if (object.package_index >= packages.size())
                return std::unexpected{capacity_plan_error("package import action package index is invalid")};
            const auto &package = packages[object.package_index];
            const auto *node = package_import_internal::node_by_id(package, object.node_id);
            if (node == nullptr)
                return std::unexpected{capacity_plan_error("package import action node is missing")};
            auto context = package_import_internal::relocation_context(package, plan, object);
            if (!context)
                return std::unexpected{context.error()};
            auto payload = package_internal::relocate_package_node(package, *node, *context);
            if (!payload)
                return std::unexpected{payload.error()};
            auto decoded = decode_capacity_object_bytes(*payload);
            if (!decoded)
                return std::unexpected{decoded.error()};
            const auto target_id = SfsId{*object.target_sfs_id};
            bool replaced{};
            for (auto &category : scanned.categories) {
                for (auto &slot : category.slots) {
                    if (slot.state == DirectoryEntryState::live && slot.sfs_id == target_id && slot.object) {
                        decoded->filesystem_name = slot.object->filesystem_name;
                        if (capacity_type_name(decoded->type) != category.name)
                            scanned.volume.issues.push_back(
                                {"CATEGORY_TYPE_MISMATCH", "An object's type differs from its category directory."});
                        slot.object = std::move(*decoded);
                        replaced = true;
                        break;
                    }
                }
                if (replaced)
                    break;
            }
            if (!replaced)
                return std::unexpected{capacity_plan_error("planned reused object slot is absent from destination")};
            continue;
        }
        if (!object.target_sfs_id)
            return std::unexpected{capacity_plan_error("package import action SFS ID is invalid")};
        if (object.package_index >= packages.size())
            return std::unexpected{capacity_plan_error("package import action package index is invalid")};
        const auto &package = packages[object.package_index];
        const auto *node = package_import_internal::node_by_id(package, object.node_id);
        if (node == nullptr)
            return std::unexpected{capacity_plan_error("package import action node is missing")};
        auto context = package_import_internal::relocation_context(package, plan, object);
        if (!context)
            return std::unexpected{context.error()};
        auto payload = package_internal::relocate_package_node(package, *node, *context);
        if (!payload)
            return std::unexpected{payload.error()};
        auto decoded = decode_capacity_object_bytes(*payload);
        if (!decoded)
            return std::unexpected{decoded.error()};
        const auto category = std::ranges::find(scanned.categories, object.object_type, &ScannedCategory::name);
        if (category == scanned.categories.end())
            return std::unexpected{capacity_plan_error("destination volume does not contain the required category")};
        const bool duplicate_name = std::ranges::any_of(category->slots, [&](const ScannedCategorySlot &slot) {
            return slot.state == DirectoryEntryState::live && slot.name == object.destination_name;
        });
        const bool canonical = canonical_capacity_path_name(object.destination_name);
        if (duplicate_name || !canonical)
            scanned.volume.issues.push_back(
                {"AMBIGUOUS_FILENAME", "An object does not have a unique loadable filesystem name."});
        if (!canonical || object.destination_name.size() > 16U) {
            scanned.volume.issues.push_back(
                {"UNSUPPORTED_FILENAME_ENCODING",
                 category->name + "/" + object.destination_name +
                     ": the filesystem name exceeds the sampler's 16-byte object-name limit."});
        } else {
            std::array<std::byte, 16> padded;
            padded.fill(std::byte{' '});
            std::ranges::transform(object.destination_name, padded.begin(),
                                   [](char value) { return static_cast<std::byte>(value); });
            decoded->filesystem_name = padded;
        }
        if (capacity_type_name(decoded->type) != category->name)
            scanned.volume.issues.push_back(
                {"CATEGORY_TYPE_MISMATCH", "An object's type differs from its category directory."});
        // Mirror append_directory_entry's deleted-slot reuse order so replay slot ordering matches Apply.
        const auto matching_deleted = std::ranges::find_if(category->slots, [&](const ScannedCategorySlot &slot) {
            return slot.state == DirectoryEntryState::deleted && slot.name == object.destination_name;
        });
        const auto first_deleted = std::ranges::find_if(category->slots, [](const ScannedCategorySlot &slot) {
            return slot.state == DirectoryEntryState::deleted;
        });
        const auto target_slot = matching_deleted != category->slots.end() ? matching_deleted : first_deleted;
        ScannedCategorySlot placed{DirectoryEntryState::live, object.destination_name, SfsId{*object.target_sfs_id},
                                   std::move(*decoded)};
        if (target_slot != category->slots.end())
            *target_slot = std::move(placed);
        else
            category->slots.push_back(std::move(placed));
    }
    return {};
}

} // namespace

Result<VolumeCapacityAdmission>
inspect_planned_sfs_package_capacity(const Container &container, std::span<const PortablePackage> packages,
                                     const PackageImportPlan &plan,
                                     std::span<const ObjectSnapshot *const> catalog_objects,
                                     const VolumeCapacityPolicy &policy, const CancellationToken &cancellation) {
    if (!plan.valid())
        return std::unexpected{capacity_plan_error("a conflicting package import plan cannot inspect capacity")};
    if (plan.target_kind != MediaKind::sfs)
        return std::unexpected{capacity_plan_error("planned SFS capacity inspection requires an SFS target")};
    if (packages.size() != plan.package_ids.size())
        return std::unexpected{capacity_plan_error("package import inputs do not match the planned package count")};
    if (container.superblock().sector_size_bytes != 512U)
        return std::unexpected{
            capacity_plan_error("source sector size is outside the supported 512-byte alteration profile")};
    const auto geometry_diagnostic = std::ranges::find_if(container.diagnostics(), [](const Error &error) {
        return error.code == ErrorCode::container_invalid_geometry ||
               error.code == ErrorCode::container_partition_out_of_range;
    });
    if (geometry_diagnostic != container.diagnostics().end()) {
        std::string detail = geometry_diagnostic->message;
        if (geometry_diagnostic->context.partition_index && detail.find("partition ") == std::string::npos)
            detail = "partition " + std::to_string(*geometry_diagnostic->context.partition_index) + ": " + detail;
        return std::unexpected{
            capacity_plan_error("source allocation geometry cannot safely support alteration: " + detail)};
    }

    std::map<std::string, SfsId, std::less<>> sfs_id_by_key;
    for (const auto *snapshot : catalog_objects) {
        if (snapshot != nullptr)
            sfs_id_by_key.emplace(snapshot->key, snapshot->sfs_id);
    }

    VolumeCapacityAdmission result;
    result.target = policy.target;
    std::set<std::pair<std::uint8_t, std::uint32_t>> seen;
    for (const auto &destination : plan.destinations) {
        if (const auto checked = cancellation.check(); !checked)
            return std::unexpected{checked.error()};
        const auto partition_index = PartitionIndex{destination.partition_index};
        ScannedCapacityVolume scanned;
        if (destination.create) {
            if (destination.infrastructure_sfs_ids.size() != 6U)
                return std::unexpected{capacity_plan_error("new destination volume lacks planned infrastructure IDs")};
            const auto volume_id = SfsId{destination.infrastructure_sfs_ids.front()};
            if (!seen.emplace(destination.partition_index, volume_id.value).second)
                continue;
            scanned.volume = {partition_index, volume_id, destination.volume_name, {}, {}};
            if (!canonical_capacity_path_name(destination.volume_name)) {
                scanned.volume.issues.push_back(
                    {"UNSUPPORTED_DIRECTORY_NAME", "A directory name has an unsupported raw encoding."});
                scanned.volume.issues.push_back(
                    {"AMBIGUOUS_VOLUME_NAME", "The volume does not have a unique loadable filesystem name."});
            } else if (destination.volume_name.size() > 16U) {
                scanned.volume.issues.push_back(
                    {"UNSUPPORTED_DIRECTORY_NAME", "A directory name has an unsupported raw encoding."});
            }
            for (const auto *category : {"SMPL", "SBNK", "SBAC", "SEQU", "PROG"})
                scanned.categories.push_back({category, {}});
        } else {
            const auto volume_id = find_existing_volume_directory(container, partition_index, destination.volume_name);
            if (!volume_id)
                return std::unexpected{volume_id.error()};
            if (!seen.emplace(destination.partition_index, volume_id->value).second)
                continue;
            auto existing = scan_volume_capacity_volume(container, partition_index, *volume_id, cancellation);
            if (!existing)
                return std::unexpected{existing.error()};
            scanned = std::move(*existing);
        }

        if (auto adjusted = apply_existing_program_adjustments(scanned, plan, sfs_id_by_key); !adjusted)
            return std::unexpected{adjusted.error()};
        if (auto applied = apply_planned_objects(scanned, packages, plan, cancellation); !applied)
            return std::unexpected{applied.error()};

        scanned.volume.objects.clear();
        for (auto &category : scanned.categories) {
            for (auto &slot : category.slots) {
                if (slot.state == DirectoryEntryState::live && slot.object)
                    scanned.volume.objects.push_back(std::move(*slot.object));
            }
        }
        auto report = analyze_volume_capacity(scanned.volume);
        if (!report)
            return std::unexpected{report.error()};
        const auto profile = std::ranges::find(report->profiles, policy.target, &VolumeCapacityProfile::target);
        if (profile == report->profiles.end())
            return std::unexpected{
                make_error(ErrorCode::invalid_argument, ErrorCategory::manifest, "Invalid A-Series capacity target")};
        if (profile->status != VolumeCapacityStatus::fits)
            result.allowed = false;
        result.reports.push_back(std::move(*report));
    }
    return result;
}

} // namespace axk::detail
