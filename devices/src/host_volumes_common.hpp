#pragma once

#include "rawdisk/block_device.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rawdisk::detail {

inline std::string ascii_lower(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    return out;
}

inline std::string ascii_upper(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    return out;
}

// Normalizes OS-reported filesystem names, distinguishing FAT12/FAT16 from FAT32 when
// version/partition-content hints are available so sampler-compatible FAT12/FAT16 media
// is not misclassified as FAT32.
inline std::string normalize_host_filesystem(std::string_view fs_type, std::string_view version_or_content = {}) {
    const std::string lower_type = ascii_lower(fs_type);
    const std::string upper_hint = ascii_upper(version_or_content);
    if (lower_type == "vfat" || lower_type == "msdos" || lower_type == "fat") {
        if (upper_hint.find("FAT32") != std::string::npos || upper_hint.find("DOS_FAT_32") != std::string::npos)
            return "FAT32";
        if (upper_hint.find("FAT16") != std::string::npos || upper_hint.find("DOS_FAT_16") != std::string::npos)
            return "FAT16";
        if (upper_hint.find("FAT12") != std::string::npos || upper_hint.find("DOS_FAT_12") != std::string::npos)
            return "FAT12";
        return lower_type == "msdos" ? "FAT" : std::string{fs_type};
    }
    if (lower_type == "ntfs" || lower_type == "ntfs3" || lower_type == "fuseblk")
        return lower_type == "fuseblk" ? std::string{fs_type} : "NTFS";
    if (lower_type == "exfat")
        return "exFAT";
    if (lower_type == "fat32")
        return "FAT32";
    if (lower_type == "fat16")
        return "FAT16";
    if (lower_type == "fat12")
        return "FAT12";
    if (lower_type == "apfs")
        return "APFS";
    if (lower_type == "hfs" || lower_type == "hfsplus")
        return "HFS+";
    if (lower_type == "refs")
        return "ReFS";
    if (lower_type == "bitlocker")
        return "BitLocker";
    return std::string{fs_type};
}

// Extracts the USB serial segment from a Windows USB device instance ID such as
// "USB\\VID_05E3&PID_0748\\000000001210". Synthetic Windows port-generated IDs
// contain '&' (for example "6&1a2b3c4&0&2") and are ignored.
inline std::string extract_win32_usb_serial(std::string_view carrier_id) {
    if (!carrier_id.starts_with("USB\\"))
        return {};
    const auto first = carrier_id.find('\\');
    if (first == std::string_view::npos)
        return {};
    const auto second = carrier_id.find('\\', first + 1U);
    if (second == std::string_view::npos || second + 1U >= carrier_id.size())
        return {};
    const auto tail = carrier_id.substr(second + 1U);
    if (tail.empty() || tail.find('&') != std::string_view::npos || tail.find('\\') != std::string_view::npos)
        return {};
    return std::string{tail};
}

inline void sort_and_dedupe_host_volumes(std::vector<HostVolumeSummary> &volumes) {
    std::ranges::sort(volumes, [](const HostVolumeSummary &a, const HostVolumeSummary &b) {
        if (a.mounted != b.mounted)
            return a.mounted > b.mounted;
        if (a.mount_point != b.mount_point)
            return a.mount_point < b.mount_point;
        if (a.device != b.device)
            return a.device < b.device;
        if (a.filesystem != b.filesystem)
            return a.filesystem < b.filesystem;
        return a.label < b.label;
    });
    volumes.erase(std::unique(volumes.begin(), volumes.end()), volumes.end());
}

// Classifies a Windows GetVolumeInformationW result for a drive letter, folder mount,
// or unlettered volume. Windows mountmgr automatically assigns drive letters to RAW
// removable media slots (including Yamaha SFS CF/SD cards) where GetVolumeInformationW
// fails with ERROR_UNRECOGNIZED_VOLUME (1005) or reports "RAW". Those slots are NOT
// OS-mounted filesystems and must not hide genuine sampler media. Conversely, locked
// BitLocker (FVE_E_LOCKED_VOLUME) or access-denied mounted drive letters fail safe as
// mounted so protected OS drives stay guarded.
inline std::optional<HostVolumeSummary> classify_win32_host_volume(std::string_view device,
                                                                   std::string_view mount_point, bool info_ok,
                                                                   std::uint32_t last_error, std::string_view raw_fs,
                                                                   std::string_view label) {
    constexpr std::uint32_t kWin32ErrorNotReady = 21U;
    constexpr std::uint32_t kWin32ErrorUnrecognizedVolume = 1005U;
    constexpr std::uint32_t kWin32ErrorNoMediaInDrive = 1112U;
    constexpr std::uint32_t kWin32ErrorDeviceNotConnected = 1167U;
    constexpr std::uint32_t kWin32FveELockedVolume = 0x80310000U;

    const bool has_mount = !mount_point.empty();
    if (info_ok) {
        const std::string normalized_fs = normalize_host_filesystem(raw_fs);
        if (ascii_lower(normalized_fs) == "raw")
            return std::nullopt;
        if (!has_mount && normalized_fs.empty() && label.empty())
            return std::nullopt;
        return HostVolumeSummary{std::string{device}, std::string{mount_point}, normalized_fs, std::string{label},
                                 has_mount};
    }

    if (last_error == kWin32ErrorUnrecognizedVolume || last_error == kWin32ErrorNotReady ||
        last_error == kWin32ErrorNoMediaInDrive || last_error == kWin32ErrorDeviceNotConnected) {
        return std::nullopt;
    }

    if (last_error == kWin32FveELockedVolume) {
        return HostVolumeSummary{std::string{device}, std::string{mount_point}, "BitLocker", {}, has_mount};
    }

    if (has_mount) {
        // Fail safe for other unexpected errors (for example ERROR_ACCESS_DENIED on a
        // mounted volume with restricted ACLs) so OS drives are not misclassified unmounted.
        return HostVolumeSummary{std::string{device}, std::string{mount_point}, {}, {}, true};
    }
    return std::nullopt;
}

} // namespace rawdisk::detail
