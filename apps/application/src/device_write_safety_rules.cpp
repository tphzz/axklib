#include "device_write_safety_rules.hpp"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace axk::app::device_detail {

Result<void> require_device_write_safe(const DeviceWriteSafety &safety, std::string_view error_code,
                                       std::string_view action_label) {
    if (!safety.complete || !safety.non_dismounting_claim_supported || !safety.mounted.empty() ||
        safety.identity.device_path.empty()) {
        return std::unexpected(
            Error{std::string{error_code}, std::format("Native carrier safety does not permit {}", action_label)});
    }
    return {};
}

WriteSafetyEvaluation evaluate_device_write_safety(const DeviceSessionManager &devices, const Connection &connection,
                                                   const DeviceTargetDescription &target,
                                                   const DeviceWriteSafety &inspected,
                                                   const ContentInspection &contents, std::string_view action_gerund,
                                                   std::string_view action_description) {
    WriteSafetyEvaluation result;
    auto &blocked = result.blocked_reasons;
    {
        const std::scoped_lock admission{devices.implementation_->operation_admission};
        if (auto clear =
                require_clear_carrier(devices.implementation_->directory / "operations", carrier_fence(connection));
            !clear)
            blocked.push_back(clear.error().message);
    }
    if (!devices.writes_supported())
        blocked.push_back("This platform is read-only for physical devices.");
    if (target.read_only || target.sector_size != 512U)
        blocked.push_back("The selected target does not support 512-byte sector writes.");
    if (!inspected.complete)
        blocked.push_back("Native device safety inspection is incomplete.");
    if (!inspected.non_dismounting_claim_supported)
        blocked.push_back("A complete non-dismounting carrier claim cannot be established.");
    const bool refuses_os_fs = devices.implementation_->provider->refuses_existing_os_filesystems();
    const bool whole_disk = target.id == "disk";
    if (!inspected.mounted.empty()) {
        if (refuses_os_fs) {
            if (whole_disk) {
                blocked.push_back(
                    std::format("Windows volumes are present on this device. {} on Windows only targets blank, RAW, or "
                                "existing Yamaha SFS cards; delete existing volumes in Disk Management or clean the "
                                "disk with diskpart first, then inspect again.",
                                action_gerund));
            } else {
                blocked.push_back(
                    std::format("Windows volumes are present on this carrier. {} this SCSI target while host volumes "
                                "exist is blocked on Windows.",
                                action_gerund));
            }
        } else {
            blocked.push_back("Unmount all volumes on this device using the operating system, then inspect again.");
        }
    }
    if (!contents.complete)
        blocked.push_back("Existing partition or filesystem inspection is incomplete.");
    if (contents.crosses_target || contents.shared_partition_metadata)
        blocked.push_back(
            "Existing structures cross the selected target boundary or share outside partition metadata.");
    const bool has_gpt = std::ranges::any_of(contents.contents, [](const auto &entry) {
        return (entry.kind == "partition-table" && (entry.type == "GPT" || entry.type == "GPT backup")) ||
               (entry.kind == "partition-table-signature" && entry.type == "GPT (inconsistent)");
    });
    if (has_gpt) {
        if (whole_disk) {
            const std::string_view overwrite_phrase =
                action_description == "Raw image writing" ? "may not overwrite" : "does not overwrite";
            if (refuses_os_fs) {
                blocked.push_back(
                    std::format("A GPT partition table was detected on this device. {} {} the backup "
                                "GPT header at the end of the disk. Clear the disk with diskpart (clean) first, then "
                                "inspect again.",
                                action_description, overwrite_phrase));
            } else {
                blocked.push_back(
                    std::format("A GPT partition table was detected on this device. {} {} the backup "
                                "GPT header at the end of the disk. Clear both primary and backup GPT headers (for "
                                "example using wipefs -a or sgdisk --zap-all on Linux, or erasing and reinitializing "
                                "without GPT on macOS), then inspect again.",
                                action_description, overwrite_phrase));
            }
        } else {
            blocked.push_back(std::format("A GPT partition table was detected on this carrier. {} this target while "
                                          "GPT metadata exists is blocked.",
                                          action_gerund));
        }
    }
    if (refuses_os_fs) {
        const bool has_carrier_mbr = std::ranges::any_of(contents.contents, [&](const auto &entry) {
            return entry.kind == "partition-table" && entry.type == "MBR" && (whole_disk || entry.offset == 0U);
        });
        if (has_carrier_mbr) {
            if (whole_disk) {
                blocked.push_back(
                    std::format("An existing MBR partition table with active partitions was detected on this device. "
                                "{} on Windows only targets blank, RAW, or existing Yamaha SFS cards; delete existing "
                                "volumes in Disk Management or clean the disk with diskpart first.",
                                action_gerund));
            } else {
                blocked.push_back(
                    std::format("An existing MBR partition table was detected at the start of this carrier. {} this "
                                "SCSI target is blocked on Windows.",
                                action_gerund));
            }
        }
        std::vector<std::string> os_filesystems;
        bool os_fs_in_target = false;
        bool os_fs_at_carrier_start = false;
        for (const auto &entry : contents.contents) {
            if (entry.kind != "filesystem-signature")
                continue;
            const bool is_always_blocked = entry.type == "NTFS" || entry.type == "exFAT" || entry.type == "FAT32" ||
                                           entry.type == "BitLocker" || entry.type == "LUKS" || entry.type == "APFS" ||
                                           entry.type == "HFS+" || entry.type == "ext-family";
            const bool is_carrier_fat =
                (whole_disk || entry.offset == 0U) && (entry.type == "FAT16" || entry.type == "FAT12");
            if (is_always_blocked || is_carrier_fat) {
                if (std::ranges::find(os_filesystems, entry.type) == os_filesystems.end())
                    os_filesystems.push_back(entry.type);
                const bool inside_target =
                    entry.offset >= target.offset && entry.offset - target.offset < target.size_bytes;
                if (inside_target)
                    os_fs_in_target = true;
                else
                    os_fs_at_carrier_start = true;
            }
        }
        if (!os_filesystems.empty()) {
            std::string joined;
            for (std::size_t i = 0U; i < os_filesystems.size(); ++i) {
                if (i != 0U)
                    joined += ", ";
                joined += os_filesystems[i];
            }
            if (whole_disk) {
                blocked.push_back(
                    std::format("An existing operating-system filesystem ({}) was detected on this device. {} on "
                                "Windows only targets blank, RAW, or existing Yamaha SFS cards; delete existing "
                                "volumes in Disk Management or clean the disk with diskpart first.",
                                joined, action_gerund));
            } else if (os_fs_at_carrier_start && !os_fs_in_target) {
                blocked.push_back(
                    std::format("An existing operating-system filesystem ({}) was detected at the start of this "
                                "carrier. {} this SCSI target is blocked on Windows.",
                                joined, action_gerund));
            } else {
                blocked.push_back(
                    std::format("An existing operating-system filesystem ({}) was detected on this SCSI target. {} "
                                "OS-formatted targets is blocked on Windows.",
                                joined, action_gerund));
            }
        }
    }
    if (inspected.identity.device_path.empty())
        blocked.push_back("The native device identifier is unavailable.");

    result.warnings = contents.warnings;
    result.warnings.insert(result.warnings.end(), inspected.notices.begin(), inspected.notices.end());
    if (connection.device.candidate.serial.empty() || inspected.identity.usb_serial.empty()) {
        result.warnings.push_back(
            "The reader may not report the inserted card's identity. Check the physical device/card; USB descriptors "
            "can identify only the reader.");
    }
    return result;
}

} // namespace axk::app::device_detail
