#include "axklib/application/device_sessions.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "axklib/media.hpp"
#include "axklib/sfs.hpp"
#include "device_content_inspection.hpp"
#include "device_sessions_internal.hpp"
#include "device_sfs_validation.hpp"
#include "device_text.hpp"

namespace axk::app {
namespace {

constexpr std::size_t max_inspected_partitions = 8U;
constexpr std::size_t max_inspected_volume_names = 16U;

std::string inspected_media_label(MediaKind kind) {
    switch (kind) {
    case MediaKind::sfs:
        return "Yamaha SFS";
    case MediaKind::fat12_floppy:
        return "FAT12 Floppy";
    case MediaKind::ex5_disk:
        return "Yamaha EX5 Disk";
    case MediaKind::fat16_disk:
        return "FAT16 Disk";
    case MediaKind::fat12_floppy_set:
        return "FAT12 Floppy Set";
    case MediaKind::iso9660:
        return "ISO9660 CD-ROM";
    case MediaKind::a3k_archive:
        return "A3000 Archive";
    case MediaKind::standalone_object:
        return "Yamaha Sampler Object";
    case MediaKind::axk_object_directory:
        return "Yamaha Object Directory";
    }
    return "Yamaha Media";
}

Result<void> require_inspectable_target(const device_detail::Connection &connection,
                                        const DeviceTargetDescription *target) {
    if (connection.invalidated)
        return std::unexpected(Error{"device_disconnected", "device session is invalidated; select it again"});
    if (!target)
        return std::unexpected(Error{"device_target_missing", "device target is unavailable"});
    const auto sector_size = connection.device.transport->sector_size();
    if (target->size_bytes == 0U || target->offset > connection.device.transport->size() ||
        target->size_bytes > connection.device.transport->size() - target->offset ||
        target->offset % sector_size != 0U || target->size_bytes % sector_size != 0U)
        return std::unexpected(Error{"device_layout_invalid", "device target geometry is invalid"});
    return device_detail::verify_read_bound(connection);
}

std::string build_sfs_content_summary(const std::vector<DeviceContentPartition> &partitions) {
    const auto count = partitions.size();
    std::string text = std::format("Yamaha SFS \xC2\xB7 {} {}", count, count == 1U ? "partition" : "partitions");
    if (partitions.empty())
        return text;
    text += ": ";
    for (std::size_t i = 0U; i < partitions.size(); ++i) {
        if (i > 0U)
            text += ", ";
        const auto &part = partitions[i];
        const auto display_name = part.name.empty() ? std::format("Partition {}", part.index + 1U) : part.name;
        text +=
            std::format("{} ({} {})", display_name, part.volume_count, part.volume_count == 1U ? "volume" : "volumes");
    }
    return text;
}

} // namespace

Result<DeviceContentInspection> DeviceSessionManager::inspect_target_contents(std::string_view session_id,
                                                                              std::string_view target_id,
                                                                              std::string_view owner,
                                                                              const CancellationToken &cancellation) {
    auto connection = implementation_->owned(session_id, owner);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock lock{(*connection)->io};
    const auto *target = device_detail::find_target(**connection, target_id);
    if (auto checked = require_inspectable_target(**connection, target); !checked)
        return std::unexpected(checked.error());
    if (!(*connection)->initialization_operation.empty() || (*connection)->backup_active)
        return std::unexpected(Error{"device_busy", "Another device operation owns this carrier"});
    if (const auto active = cancellation.check(); !active)
        return std::unexpected(Error{"operation_cancelled", active.error().message});

    auto prepared = device_detail::prepare_source(*connection, *target, cancellation);
    if (!prepared) {
        if (prepared.error().code == "device_read_failed" || prepared.error().code == "operation_cancelled")
            return std::unexpected(prepared.error());
        if (prepared.error().code == "device_sfs_damaged") {
            return DeviceContentInspection{std::string{session_id}, std::string{target_id},   false, false,
                                           "Damaged Yamaha SFS",    prepared.error().message, {},    {}};
        }
        auto raw_source = std::make_shared<device_detail::Source>(*connection, *target);
        const auto fs = device_detail::detect_non_sampler_filesystem(*raw_source);
        return DeviceContentInspection{std::string{session_id},    std::string{target_id},   false, false,
                                       fs.value_or("Unsupported"), prepared.error().message, {},    {}};
    }
    auto source = std::move(prepared->source);
    auto prefix_write_block = std::move(prepared->write_block_reason);

    auto media = open_media(source, {}, cancellation);
    if (!media) {
        if (media.error().code == ErrorCode::operation_cancelled)
            return std::unexpected(Error{"operation_cancelled", media.error().message});
        if (media.error().category == ErrorCategory::io)
            return std::unexpected(Error{"device_read_failed", media.error().message});
        if (media.error().code == ErrorCode::container_invalid_geometry && source->size() >= 11U) {
            std::array<std::byte, 11U> head{};
            if (source->read_exact_at(0U, head) && std::memcmp(head.data(), "YAMAHA_dev3", 11U) == 0) {
                return DeviceContentInspection{
                    std::string{session_id},
                    std::string{target_id},
                    false,
                    false,
                    "Damaged Yamaha SFS",
                    std::format("Yamaha SFS header was detected, but its metadata is damaged or inconsistent ({}).",
                                media.error().message),
                    {},
                    {}};
            }
        }
        if (const auto fs = device_detail::detect_non_sampler_filesystem(*source)) {
            return DeviceContentInspection{
                std::string{session_id},
                std::string{target_id},
                false,
                false,
                *fs,
                std::format("Detected {} filesystem, which is not a supported Yamaha sampler "
                            "filesystem.",
                            *fs),
                {},
                {}};
        }
        return DeviceContentInspection{
            std::string{session_id},
            std::string{target_id},
            false,
            false,
            "Unrecognized",
            "No supported Yamaha sampler filesystem (SFS, FAT12/FAT16, or ISO9660) was detected on this target.",
            {},
            {}};
    }

    if (media->kind() == MediaKind::sfs) {
        const auto &container = std::get<Container>(media->storage());
        const auto consistency = device_detail::inspect_sfs_consistency(container);
        auto warnings = consistency.all_warnings();
        bool writable =
            consistency.writable() && !target->read_only && !(*connection)->write_block_reasons.contains(target->id);
        if (prefix_write_block && !prefix_write_block->empty()) {
            writable = false;
            std::string_view detail = *prefix_write_block;
            constexpr std::string_view ro_prefix{"Read-only: "};
            if (detail.starts_with(ro_prefix))
                detail.remove_prefix(ro_prefix.size());
            device_detail::append_unique_message(warnings,
                                                 device_detail::sentence_case_diagnostic(std::string{detail}));
        }
        if (container.partitions().empty()) {
            if (warnings.size() > 1U) {
                std::erase(warnings, "No readable Yamaha SFS partitions were found on this target.");
            }
            return DeviceContentInspection{
                std::string{session_id},
                std::string{target_id},
                false,
                false,
                "Damaged Yamaha SFS",
                "Yamaha SFS header was detected, but no readable partitions were found on this target.",
                {},
                std::move(warnings)};
        }
        std::vector<DeviceContentPartition> partitions;
        const auto limit = std::min(container.partitions().size(), max_inspected_partitions);
        partitions.reserve(limit);
        for (std::size_t idx = 0U; idx < limit; ++idx) {
            const auto &partition = container.partitions()[idx];
            DeviceContentPartition entry;
            entry.index = static_cast<std::uint32_t>(partition.index.value);
            entry.name = device_detail::device_text(partition.name);

            std::unordered_map<std::uint32_t, const IndexRecord *> directories;
            for (const auto &record : partition.records) {
                if (record.directory_id)
                    directories.emplace(record.directory_id->value, &record);
            }
            if (const auto located_root = locate_partition_root_record(partition)) {
                const auto root_record = std::ranges::find(partition.records, *located_root, &IndexRecord::sfs_id);
                if (root_record != partition.records.end() && root_record->directory_id) {
                    const auto root_dir_id = root_record->directory_id->value;
                    for (const auto &vol_entry : root_record->directory_entries) {
                        if (vol_entry.state != DirectoryEntryState::live || !vol_entry.target_link_id ||
                            vol_entry.name == "." || vol_entry.name == ".." ||
                            is_partition_support_root_entry(vol_entry.name)) {
                            continue;
                        }
                        const auto dir_found = directories.find(vol_entry.target_link_id->value);
                        if (dir_found == directories.end() || !dir_found->second->parent_directory_id ||
                            dir_found->second->parent_directory_id->value != root_dir_id) {
                            continue;
                        }
                        ++entry.volume_count;
                        if (entry.volume_names.size() < max_inspected_volume_names)
                            entry.volume_names.push_back(device_detail::device_text(vol_entry.name));
                    }
                }
            }
            partitions.push_back(std::move(entry));
        }
        auto summary_text = build_sfs_content_summary(partitions);
        return DeviceContentInspection{
            std::string{session_id}, std::string{target_id}, true, writable, "Yamaha SFS", std::move(summary_text),
            std::move(partitions),   std::move(warnings)};
    }

    const auto label = inspected_media_label(media->kind());
    return DeviceContentInspection{std::string{session_id},
                                   std::string{target_id},
                                   true,
                                   false,
                                   label,
                                   std::format("Detected {} sampler media.", label),
                                   {},
                                   {}};
}

} // namespace axk::app
