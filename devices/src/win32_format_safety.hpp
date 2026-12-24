#pragma once

#include "host_volumes_common.hpp"
#include "rawdisk/inspection.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rawdisk::detail {

struct Win32VolumeRecord {
    std::string canonical_guid{};
    std::string device_path{};
    std::vector<std::string> mount_points{};
    bool is_harddisk_device = true;
    std::vector<std::uint32_t> disks{};
    std::uint32_t open_error = 0;
    std::uint32_t extents_error = 0;
    bool info_ok = false;
    std::uint32_t info_error = 0;
    std::string filesystem{};
    std::string label{};
};

struct Win32DiskLayoutSummary {
    bool query_ok = false;
    bool removable = false;
    std::size_t active_partition_count = 0;
};

struct Win32RawVolumeTarget {
    std::string canonical_guid;
    std::string device_path;

    friend bool operator==(const Win32RawVolumeTarget &, const Win32RawVolumeTarget &) = default;
};

struct Win32StrictVolumeReport {
    std::vector<HostVolume> mounted;
    std::vector<Win32RawVolumeTarget> raw_volumes;
    std::vector<std::string> notices;
    bool complete = false;
};

inline std::string canonicalize_win32_volume_guid(std::string_view guid) {
    while (!guid.empty() && guid.back() == '\\')
        guid.remove_suffix(1U);
    return ascii_lower(guid);
}

inline bool is_win32_harddisk_dos_target(std::string_view target) {
    const std::string lower = ascii_lower(target);
    if (!lower.starts_with(R"(\device\harddisk)"))
        return false;
    return !lower.starts_with(R"(\device\harddiskvolumeshadowcopy)");
}

inline bool is_win32_absent_volume_error(std::uint32_t err) noexcept {
    constexpr std::uint32_t kErrorFileNotFound = 2U;
    constexpr std::uint32_t kErrorPathNotFound = 3U;
    constexpr std::uint32_t kErrorInvalidDrive = 15U;
    constexpr std::uint32_t kErrorBadUnit = 20U;
    constexpr std::uint32_t kErrorDevNotExist = 55U;
    constexpr std::uint32_t kErrorNoSuchDevice = 433U;
    constexpr std::uint32_t kErrorDeviceNotConnected = 1167U;
    return err == kErrorFileNotFound || err == kErrorPathNotFound || err == kErrorInvalidDrive ||
           err == kErrorBadUnit || err == kErrorDevNotExist || err == kErrorNoSuchDevice ||
           err == kErrorDeviceNotConnected;
}

inline bool is_win32_raw_volume_info(bool info_ok, std::uint32_t info_error, std::string_view filesystem) {
    constexpr std::uint32_t kErrorUnrecognizedVolume = 1005U;
    if (info_ok)
        return ascii_lower(normalize_host_filesystem(filesystem)) == "raw";
    return info_error == kErrorUnrecognizedVolume;
}

inline bool is_win32_transient_lock_error(std::uint32_t err) noexcept {
    constexpr std::uint32_t kErrorAccessDenied = 5U;
    constexpr std::uint32_t kErrorSharingViolation = 32U;
    constexpr std::uint32_t kErrorLockViolation = 33U;
    constexpr std::uint32_t kErrorBusy = 170U;
    return err == kErrorAccessDenied || err == kErrorSharingViolation || err == kErrorLockViolation ||
           err == kErrorBusy;
}

inline Win32StrictVolumeReport classify_win32_strict_volumes(std::uint32_t target_disk,
                                                             const Win32DiskLayoutSummary &layout,
                                                             const std::vector<Win32VolumeRecord> &volumes,
                                                             const std::set<std::string> &owned_locked_raw_guids,
                                                             bool enumeration_complete) {
    constexpr std::uint32_t kErrorNotReady = 21U;
    constexpr std::uint32_t kErrorUnrecognizedVolume = 1005U;
    constexpr std::uint32_t kErrorNoMediaInDrive = 1112U;
    constexpr std::uint32_t kErrorDeviceNotConnected = 1167U;
    constexpr std::uint32_t kFveELockedVolume = 0x80310000U;

    Win32StrictVolumeReport report;
    auto add_notice = [&](std::string text) {
        if (std::ranges::find(report.notices, text) == report.notices.end())
            report.notices.push_back(std::move(text));
    };

    if (!enumeration_complete) {
        add_notice("Windows host volume enumeration could not be completed; formatting is blocked.");
        return report;
    }

    bool complete = true;
    std::set<std::string> seen_owned_guids;
    std::set<std::string> seen_raw_guids;
    std::size_t inaccessible_harddisk_volumes = 0U;
    std::size_t matched_target_volumes = 0U;

    for (const auto &record : volumes) {
        const std::string canonical = canonicalize_win32_volume_guid(record.canonical_guid);
        if (!canonical.empty() && owned_locked_raw_guids.contains(canonical)) {
            seen_owned_guids.insert(canonical);
            continue;
        }
        if (!record.is_harddisk_device)
            continue;
        if (record.open_error != 0U) {
            if (is_win32_absent_volume_error(record.open_error))
                continue;
            ++inaccessible_harddisk_volumes;
            continue;
        }
        if (record.extents_error != 0U && record.disks.empty()) {
            if (is_win32_absent_volume_error(record.extents_error))
                continue;
            ++inaccessible_harddisk_volumes;
            continue;
        }
        if (std::ranges::find(record.disks, target_disk) == record.disks.end())
            continue;

        ++matched_target_volumes;
        const std::string display_device = !record.device_path.empty() ? record.device_path : record.canonical_guid;
        const std::string display_mount =
            !record.mount_points.empty() ? record.mount_points.front() : "(unlettered Windows volume)";

        if (record.info_ok) {
            const std::string normalized_fs = normalize_host_filesystem(record.filesystem);
            if (ascii_lower(normalized_fs) == "raw") {
                if (!canonical.empty()) {
                    if (seen_raw_guids.insert(canonical).second)
                        report.raw_volumes.push_back({canonical, display_device});
                } else {
                    complete = false;
                    add_notice("A RAW Windows volume on the target disk lacks a volume GUID and cannot be locked.");
                }
            } else {
                report.mounted.push_back({display_device, display_mount, normalized_fs, record.label});
            }
            continue;
        }

        if (record.info_error == kErrorUnrecognizedVolume) {
            if (!canonical.empty()) {
                if (seen_raw_guids.insert(canonical).second)
                    report.raw_volumes.push_back({canonical, display_device});
            } else {
                complete = false;
                add_notice("A RAW Windows volume on the target disk lacks a volume GUID and cannot be locked.");
            }
            continue;
        }

        if (record.info_error == kFveELockedVolume) {
            report.mounted.push_back({display_device, display_mount, "BitLocker", record.label});
            continue;
        }

        if (record.info_error == kErrorNotReady || record.info_error == kErrorNoMediaInDrive ||
            record.info_error == kErrorDeviceNotConnected) {
            complete = false;
            add_notice("A Windows volume on the target disk is not ready (for example due to automount being "
                       "disabled or media transition); formatting is blocked.");
            continue;
        }

        complete = false;
        add_notice("A Windows volume on the target disk could not be queried for filesystem state; formatting is "
                   "blocked.");
        if (!record.mount_points.empty())
            report.mounted.push_back({display_device, display_mount, {}, record.label});
    }

    if (inaccessible_harddisk_volumes > 0U) {
        const std::size_t total_accounted = matched_target_volumes + seen_owned_guids.size();
        if (!layout.query_ok || total_accounted < layout.active_partition_count ||
            (layout.removable && total_accounted == 0U)) {
            complete = false;
            add_notice("One or more Windows harddisk volumes could not be inspected while checking the target disk; "
                       "formatting is blocked.");
        }
    }

    if (!owned_locked_raw_guids.empty() && seen_owned_guids.size() != owned_locked_raw_guids.size()) {
        complete = false;
        add_notice("A previously locked RAW volume on the target disk changed or disappeared; formatting is blocked.");
    }

    report.complete = complete;
    return report;
}

} // namespace rawdisk::detail
