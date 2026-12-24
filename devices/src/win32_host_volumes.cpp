#include "win32_host_volumes.hpp"
#include "host_volumes_common.hpp"
#include "win32_common.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <windows.h>
#include <winioctl.h>

namespace rawdisk::detail {
namespace {

constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE;
constexpr DWORD kShareAllMetadata = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
constexpr DWORD kMaxVolumeExtents = 256U;
constexpr DWORD kMaxLayoutPartitions = 128U;

struct ThreadErrorModeGuard {
    DWORD previous = 0;
    bool active = false;
    ThreadErrorModeGuard() noexcept {
        active = ::SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previous) != FALSE;
    }
    ~ThreadErrorModeGuard() {
        if (active)
            ::SetThreadErrorMode(previous, nullptr);
    }
    ThreadErrorModeGuard(const ThreadErrorModeGuard &) = delete;
    ThreadErrorModeGuard &operator=(const ThreadErrorModeGuard &) = delete;
};

std::string wide_to_utf8(std::wstring_view value) {
    if (value.empty())
        return {};
    const auto len = static_cast<int>(value.size());
    const int needed = ::WideCharToMultiByte(CP_UTF8, 0, value.data(), len, nullptr, 0, nullptr, nullptr);
    if (needed <= 0)
        return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    if (::WideCharToMultiByte(CP_UTF8, 0, value.data(), len, out.data(), needed, nullptr, nullptr) != needed)
        return {};
    return out;
}

std::wstring utf8_to_wide(std::string_view value) {
    if (value.empty())
        return {};
    const auto len = static_cast<int>(value.size());
    const int needed = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), len, nullptr, 0);
    if (needed <= 0)
        return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), len, out.data(), needed) != needed)
        return {};
    return out;
}

std::vector<std::uint32_t> query_volume_disks(HANDLE h) {
    std::vector<std::uint32_t> disks;
    alignas(VOLUME_DISK_EXTENTS) std::byte buf[sizeof(VOLUME_DISK_EXTENTS) + 31U * sizeof(DISK_EXTENT)]{};
    DWORD returned = 0;
    if (::DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, buf, static_cast<DWORD>(sizeof buf),
                          &returned, nullptr) != FALSE &&
        returned >= offsetof(VOLUME_DISK_EXTENTS, Extents) + sizeof(DISK_EXTENT)) {
        const auto *ext = reinterpret_cast<const VOLUME_DISK_EXTENTS *>(buf);
        const DWORD returned_extents =
            static_cast<DWORD>((returned - offsetof(VOLUME_DISK_EXTENTS, Extents)) / sizeof(DISK_EXTENT));
        const DWORD max_extents =
            std::min<DWORD>(ext->NumberOfDiskExtents, std::min<DWORD>(returned_extents, static_cast<DWORD>(32U)));
        for (DWORD i = 0; i < max_extents; ++i)
            disks.push_back(static_cast<std::uint32_t>(ext->Extents[i].DiskNumber));
    } else {
        STORAGE_DEVICE_NUMBER num{};
        if (::DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &num, static_cast<DWORD>(sizeof num),
                              &returned, nullptr) != FALSE &&
            returned >= sizeof num && num.DeviceType == FILE_DEVICE_DISK) {
            disks.push_back(static_cast<std::uint32_t>(num.DeviceNumber));
        }
    }
    std::ranges::sort(disks);
    disks.erase(std::unique(disks.begin(), disks.end()), disks.end());
    return disks;
}

void query_strict_volume_disks(HANDLE h, std::vector<std::uint32_t> &disks, bool &is_harddisk_device,
                               std::uint32_t &extents_error) {
    disks.clear();
    extents_error = 0U;

    DWORD capacity = 32U;
    DWORD last_err = 0U;
    for (;;) {
        const std::size_t bytes =
            offsetof(VOLUME_DISK_EXTENTS, Extents) + static_cast<std::size_t>(capacity) * sizeof(DISK_EXTENT);
        std::vector<std::byte> buf(bytes);
        DWORD returned = 0;
        if (::DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, buf.data(),
                              static_cast<DWORD>(buf.size()), &returned, nullptr) != FALSE) {
            if (returned < offsetof(VOLUME_DISK_EXTENTS, Extents)) {
                last_err = ERROR_INVALID_DATA;
                break;
            }
            const auto *ext = reinterpret_cast<const VOLUME_DISK_EXTENTS *>(buf.data());
            if (ext->NumberOfDiskExtents > kMaxVolumeExtents) {
                extents_error = ERROR_MORE_DATA;
                return;
            }
            const DWORD available =
                static_cast<DWORD>((returned - offsetof(VOLUME_DISK_EXTENTS, Extents)) / sizeof(DISK_EXTENT));
            if (ext->NumberOfDiskExtents > available) {
                if (capacity >= kMaxVolumeExtents) {
                    extents_error = ERROR_MORE_DATA;
                    return;
                }
                capacity = std::min<DWORD>(kMaxVolumeExtents, std::max<DWORD>(capacity * 2U, ext->NumberOfDiskExtents));
                continue;
            }
            for (DWORD i = 0; i < ext->NumberOfDiskExtents; ++i)
                disks.push_back(static_cast<std::uint32_t>(ext->Extents[i].DiskNumber));
            std::ranges::sort(disks);
            disks.erase(std::unique(disks.begin(), disks.end()), disks.end());
            return;
        }
        last_err = ::GetLastError();
        if (last_err == ERROR_MORE_DATA) {
            if (capacity >= kMaxVolumeExtents) {
                extents_error = ERROR_MORE_DATA;
                return;
            }
            capacity = std::min<DWORD>(kMaxVolumeExtents, capacity * 2U);
            continue;
        }
        break;
    }

    STORAGE_DEVICE_NUMBER num{};
    DWORD returned = 0;
    if (::DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &num, static_cast<DWORD>(sizeof num),
                          &returned, nullptr) != FALSE &&
        returned >= sizeof num) {
        if (num.DeviceType != FILE_DEVICE_DISK) {
            is_harddisk_device = false;
            return;
        }
        disks.push_back(static_cast<std::uint32_t>(num.DeviceNumber));
        return;
    }
    extents_error = static_cast<std::uint32_t>(last_err != 0U ? last_err : ERROR_GEN_FAILURE);
}

Win32DiskLayoutSummary query_disk_layout_summary(HANDLE disk_handle, bool removable) {
    Win32DiskLayoutSummary summary{};
    summary.removable = removable;
    if (disk_handle == INVALID_HANDLE_VALUE || disk_handle == nullptr)
        return summary;

    DWORD capacity = 16U;
    for (;;) {
        const std::size_t bytes = offsetof(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry) +
                                  static_cast<std::size_t>(capacity) * sizeof(PARTITION_INFORMATION_EX);
        std::vector<std::byte> buf(bytes);
        DWORD returned = 0;
        if (::DeviceIoControl(disk_handle, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, nullptr, 0, buf.data(),
                              static_cast<DWORD>(buf.size()), &returned, nullptr) != FALSE) {
            if (returned < offsetof(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry))
                return summary;
            const auto *layout = reinterpret_cast<const DRIVE_LAYOUT_INFORMATION_EX *>(buf.data());
            if (layout->PartitionCount > kMaxLayoutPartitions)
                return summary;
            const DWORD available = static_cast<DWORD>(
                (returned - offsetof(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry)) / sizeof(PARTITION_INFORMATION_EX));
            if (layout->PartitionCount > available) {
                if (capacity >= kMaxLayoutPartitions)
                    return summary;
                capacity =
                    std::min<DWORD>(kMaxLayoutPartitions, std::max<DWORD>(capacity * 2U, layout->PartitionCount));
                continue;
            }
            std::size_t active = 0U;
            constexpr GUID kNullGuid{};
            constexpr GUID kMsftReservedGuid{
                0xE3C9E316u, 0x0B5Cu, 0x4DB8u, {0x81u, 0x7Du, 0xF9u, 0x2Du, 0xF0u, 0x02u, 0x15u, 0xAEu}};
            constexpr GUID kLdmMetadataGuid{
                0x5808C8AAu, 0x7E8Fu, 0x42E0u, {0x85u, 0xD2u, 0xE1u, 0xE9u, 0x04u, 0x34u, 0xCFu, 0xB3u}};
            constexpr GUID kLdmDataGuid{
                0xAF9B60A0u, 0x1431u, 0x4F62u, {0xBCu, 0x68u, 0x33u, 0x11u, 0x71u, 0x4Au, 0x69u, 0xADu}};
            constexpr GUID kStorageSpacesGuid{
                0xE75CAF8Fu, 0xF680u, 0x4CEEu, {0xAFu, 0xA3u, 0xB0u, 0x01u, 0xE5u, 0x6Eu, 0xFCu, 0x2Du}};
            for (DWORD i = 0; i < layout->PartitionCount; ++i) {
                const auto &entry = layout->PartitionEntry[i];
                if (entry.PartitionLength.QuadPart <= 0)
                    continue;
                if (layout->PartitionStyle == PARTITION_STYLE_MBR) {
                    const BYTE type = entry.Mbr.PartitionType;
                    if (type == PARTITION_ENTRY_UNUSED || type == PARTITION_EXTENDED ||
                        type == PARTITION_XINT13_EXTENDED || type == 0x85u)
                        continue;
                    if (type == PARTITION_LDM)
                        return summary; // Dynamic disk containers can expose multiple volumes per partition.
                    ++active;
                } else if (layout->PartitionStyle == PARTITION_STYLE_GPT) {
                    if (std::memcmp(&entry.Gpt.PartitionType, &kNullGuid, sizeof(GUID)) == 0 ||
                        std::memcmp(&entry.Gpt.PartitionType, &kMsftReservedGuid, sizeof(GUID)) == 0)
                        continue;
                    if (std::memcmp(&entry.Gpt.PartitionType, &kLdmMetadataGuid, sizeof(GUID)) == 0 ||
                        std::memcmp(&entry.Gpt.PartitionType, &kLdmDataGuid, sizeof(GUID)) == 0 ||
                        std::memcmp(&entry.Gpt.PartitionType, &kStorageSpacesGuid, sizeof(GUID)) == 0)
                        return summary; // Dynamic disk / Storage Spaces containers have non-1:1 volume cardinality.
                    ++active;
                }
            }
            summary.query_ok = true;
            summary.active_partition_count = active;
            return summary;
        }
        const DWORD err = ::GetLastError();
        if ((err == ERROR_INSUFFICIENT_BUFFER || err == ERROR_MORE_DATA) && capacity < kMaxLayoutPartitions) {
            capacity = std::min<DWORD>(kMaxLayoutPartitions, capacity * 2U);
            continue;
        }
        return summary;
    }
}

std::optional<std::string> query_volume_dos_target(std::wstring_view volume_guid) {
    constexpr std::wstring_view kPrefix = LR"(\\?\)";
    if (volume_guid.starts_with(kPrefix))
        volume_guid.remove_prefix(kPrefix.size());
    while (!volume_guid.empty() && volume_guid.back() == L'\\')
        volume_guid.remove_suffix(1U);
    if (volume_guid.empty())
        return std::nullopt;
    const std::wstring dos_name{volume_guid};
    std::array<wchar_t, 1024> target{};
    const DWORD written = ::QueryDosDeviceW(dos_name.c_str(), target.data(), static_cast<DWORD>(target.size()));
    if (written == 0U)
        return std::nullopt;
    return wide_to_utf8(target.data());
}

struct VolumeFsInfo {
    bool ok = false;
    std::uint32_t last_error = 0;
    std::string filesystem;
    std::string label;
};

VolumeFsInfo query_volume_info(const wchar_t *root_with_slash) {
    std::array<wchar_t, MAX_PATH + 1> label_buf{};
    std::array<wchar_t, MAX_PATH + 1> fs_buf{};
    if (::GetVolumeInformationW(root_with_slash, label_buf.data(), static_cast<DWORD>(label_buf.size()), nullptr,
                                nullptr, nullptr, fs_buf.data(), static_cast<DWORD>(fs_buf.size())) == FALSE) {
        return VolumeFsInfo{false, static_cast<std::uint32_t>(::GetLastError()), {}, {}};
    }
    return VolumeFsInfo{true, 0U, wide_to_utf8(fs_buf.data()), wide_to_utf8(label_buf.data())};
}

VolumeFsInfo query_volume_info_by_handle(HANDLE volume_handle) {
    std::array<wchar_t, MAX_PATH + 1> fs_buf{};
    if (::GetVolumeInformationByHandleW(volume_handle, nullptr, 0, nullptr, nullptr, nullptr, fs_buf.data(),
                                        static_cast<DWORD>(fs_buf.size())) == FALSE) {
        return VolumeFsInfo{false, static_cast<std::uint32_t>(::GetLastError()), {}, {}};
    }
    return VolumeFsInfo{true, 0U, wide_to_utf8(fs_buf.data()), {}};
}

std::vector<std::uint32_t> filter_target_disks(const std::vector<std::uint32_t> &disks,
                                               const std::set<std::uint32_t> &target_disks) {
    std::vector<std::uint32_t> matched;
    for (const std::uint32_t disk : disks) {
        if (target_disks.contains(disk))
            matched.push_back(disk);
    }
    return matched;
}

std::vector<std::wstring> query_volume_mount_paths(const wchar_t *volume_guid_with_slash) {
    std::vector<std::wstring> paths;
    DWORD needed = 0;
    (void)::GetVolumePathNamesForVolumeNameW(volume_guid_with_slash, nullptr, 0, &needed);
    if (needed == 0 || needed > 32768U)
        return paths;
    std::vector<wchar_t> buf(needed, L'\0');
    DWORD written = 0;
    if (::GetVolumePathNamesForVolumeNameW(volume_guid_with_slash, buf.data(), needed, &written) == FALSE)
        return paths;
    for (const wchar_t *p = buf.data(); *p != L'\0'; p += std::wcslen(p) + 1U)
        paths.emplace_back(p);
    return paths;
}

} // namespace

std::map<std::uint32_t, std::vector<HostVolumeSummary>>
win32_enumerate_host_volumes(const std::set<std::uint32_t> &target_disks) {
    std::map<std::uint32_t, std::vector<HostVolumeSummary>> result;
    if (target_disks.empty())
        return result;
    ThreadErrorModeGuard error_mode;
    std::set<std::string> seen_mounts;

    // Pass 1: Drive letters (always accessible unprivileged by opening the volume device with access = 0).
    const DWORD chars = ::GetLogicalDriveStringsW(0, nullptr);
    if (chars > 0 && chars <= 4096U) {
        std::vector<wchar_t> drives(static_cast<std::size_t>(chars) + 1U, L'\0');
        const DWORD written = ::GetLogicalDriveStringsW(chars, drives.data());
        if (written > 0 && written <= chars) {
            for (const wchar_t *root = drives.data(); *root != L'\0'; root += std::wcslen(root) + 1U) {
                const UINT type = ::GetDriveTypeW(root);
                if (type == DRIVE_REMOTE || type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN || type == DRIVE_CDROM)
                    continue;
                std::wstring root_str{root};
                if (root_str.size() < 2U || root_str[1] != L':')
                    continue;
                const std::wstring device_path = std::wstring{LR"(\\.\)"} + root_str.substr(0, 2U);
                Handle h{::CreateFileW(device_path.c_str(), 0, kShareAllMetadata, nullptr, OPEN_EXISTING, 0, nullptr)};
                if (!h.valid())
                    continue;
                const auto disks = filter_target_disks(query_volume_disks(h.h), target_disks);
                if (disks.empty())
                    continue;
                const std::string mount_utf8 = wide_to_utf8(root_str);
                const std::string dev_utf8 = wide_to_utf8(device_path);
                // Record the drive letter even when RAW/unrecognized so Pass 2 does not re-emit it.
                seen_mounts.insert(ascii_lower(mount_utf8));
                const auto info = query_volume_info(root_str.c_str());
                if (const auto summary = classify_win32_host_volume(dev_utf8, mount_utf8, info.ok, info.last_error,
                                                                    info.filesystem, info.label)) {
                    for (const std::uint32_t disk : disks)
                        result[disk].push_back(*summary);
                }
            }
        }
    }

    // Pass 2: Best-effort volume GUID scan for folder mount points or unlettered OS volumes.
    std::array<wchar_t, MAX_PATH + 1> guid{};
    const HANDLE find = ::FindFirstVolumeW(guid.data(), static_cast<DWORD>(guid.size()));
    if (find != INVALID_HANDLE_VALUE) {
        struct FindCloser {
            HANDLE handle;
            ~FindCloser() { ::FindVolumeClose(handle); }
        } closer{find};

        do {
            std::wstring with_slash{guid.data()};
            std::wstring no_slash = with_slash;
            if (!no_slash.empty() && no_slash.back() == L'\\')
                no_slash.pop_back();
            Handle h{::CreateFileW(no_slash.c_str(), 0, kShareAllMetadata, nullptr, OPEN_EXISTING, 0, nullptr)};
            if (!h.valid())
                continue;
            const auto disks = filter_target_disks(query_volume_disks(h.h), target_disks);
            if (disks.empty())
                continue;
            const auto mount_paths = query_volume_mount_paths(with_slash.c_str());
            std::vector<std::string> unseen_mounts;
            for (const auto &mp : mount_paths) {
                const std::string utf8 = wide_to_utf8(mp);
                if (!utf8.empty() && !seen_mounts.contains(ascii_lower(utf8)))
                    unseen_mounts.push_back(utf8);
            }
            if (!mount_paths.empty() && unseen_mounts.empty())
                continue; // already covered in Pass 1
            const auto info = query_volume_info(with_slash.c_str());
            const std::string dev_utf8 = wide_to_utf8(no_slash);
            if (!unseen_mounts.empty()) {
                for (const auto &mp : unseen_mounts) {
                    seen_mounts.insert(ascii_lower(mp));
                    if (const auto summary = classify_win32_host_volume(dev_utf8, mp, info.ok, info.last_error,
                                                                        info.filesystem, info.label)) {
                        for (const std::uint32_t disk : disks)
                            result[disk].push_back(*summary);
                    }
                }
            } else if (const auto summary = classify_win32_host_volume(dev_utf8, {}, info.ok, info.last_error,
                                                                       info.filesystem, info.label)) {
                for (const std::uint32_t disk : disks)
                    result[disk].push_back(*summary);
            }
        } while (::FindNextVolumeW(find, guid.data(), static_cast<DWORD>(guid.size())) != FALSE);
    }

    for (auto &[disk, volumes] : result)
        sort_and_dedupe_host_volumes(volumes);
    return result;
}

Win32StrictVolumeReport win32_inspect_strict_volumes(std::uint32_t target_disk, HANDLE target_disk_handle,
                                                     bool removable,
                                                     const std::set<std::string> &owned_locked_raw_guids) {
    ThreadErrorModeGuard error_mode;
    const Win32DiskLayoutSummary layout = query_disk_layout_summary(target_disk_handle, removable);
    std::vector<Win32VolumeRecord> records;
    std::set<std::string> seen_guids;
    std::set<std::string> seen_mount_roots;
    std::set<std::string> seen_dos_targets;
    bool enumeration_complete = true;

    // Pass 1: Enumerate all Windows volume GUIDs (lettered, folder-mounted, and unlettered).
    std::array<wchar_t, MAX_PATH + 1> guid{};
    const HANDLE find = ::FindFirstVolumeW(guid.data(), static_cast<DWORD>(guid.size()));
    if (find == INVALID_HANDLE_VALUE) {
        if (::GetLastError() != ERROR_NO_MORE_FILES)
            enumeration_complete = false;
    } else {
        struct FindCloser {
            HANDLE handle;
            ~FindCloser() { ::FindVolumeClose(handle); }
        } closer{find};

        do {
            const std::wstring with_slash{guid.data()};
            std::wstring no_slash = with_slash;
            while (!no_slash.empty() && no_slash.back() == L'\\')
                no_slash.pop_back();
            const std::string dev_utf8 = wide_to_utf8(no_slash);
            const std::string canonical = canonicalize_win32_volume_guid(dev_utf8);
            if (!canonical.empty())
                seen_guids.insert(canonical);

            Win32VolumeRecord record;
            record.canonical_guid = canonical;
            record.device_path = dev_utf8;

            const auto dos_target = query_volume_dos_target(with_slash);
            if (dos_target && !dos_target->empty())
                seen_dos_targets.insert(ascii_lower(*dos_target));

            // Skip opening handles to RAW volumes already locked by this process.
            if (!canonical.empty() && owned_locked_raw_guids.contains(canonical)) {
                record.is_harddisk_device = true;
                record.disks.push_back(target_disk);
                records.push_back(std::move(record));
                continue;
            }

            if (dos_target && !is_win32_harddisk_dos_target(*dos_target)) {
                record.is_harddisk_device = false;
                records.push_back(std::move(record));
                continue;
            }

            Handle h{::CreateFileW(no_slash.c_str(), 0, kShareAllMetadata, nullptr, OPEN_EXISTING, 0, nullptr)};
            if (!h.valid()) {
                record.open_error = static_cast<std::uint32_t>(::GetLastError());
                records.push_back(std::move(record));
                continue;
            }

            query_strict_volume_disks(h.h, record.disks, record.is_harddisk_device, record.extents_error);
            if (record.is_harddisk_device && std::ranges::find(record.disks, target_disk) != record.disks.end()) {
                for (const auto &mp : query_volume_mount_paths(with_slash.c_str())) {
                    const std::string utf8 = wide_to_utf8(mp);
                    if (!utf8.empty()) {
                        seen_mount_roots.insert(ascii_lower(utf8));
                        record.mount_points.push_back(utf8);
                    }
                }
                const auto info = query_volume_info(with_slash.c_str());
                record.info_ok = info.ok;
                record.info_error = info.last_error;
                record.filesystem = info.filesystem;
                record.label = info.label;
            }
            records.push_back(std::move(record));
        } while (::FindNextVolumeW(find, guid.data(), static_cast<DWORD>(guid.size())) != FALSE);

        if (::GetLastError() != ERROR_NO_MORE_FILES)
            enumeration_complete = false;
    }

    // Pass 2: Cross-check logical drive letters without opening already-covered or locked VPBs.
    const DWORD chars = ::GetLogicalDriveStringsW(0, nullptr);
    if (chars == 0U || chars > 4096U) {
        enumeration_complete = false;
    } else {
        std::vector<wchar_t> drives(static_cast<std::size_t>(chars) + 1U, L'\0');
        const DWORD written = ::GetLogicalDriveStringsW(chars, drives.data());
        if (written == 0U || written > chars) {
            enumeration_complete = false;
        } else {
            for (const wchar_t *root = drives.data(); *root != L'\0'; root += std::wcslen(root) + 1U) {
                const UINT type = ::GetDriveTypeW(root);
                if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE)
                    continue;
                const std::wstring root_str{root};
                if (root_str.size() < 2U || root_str[1] != L':')
                    continue;
                const std::string mount_utf8 = wide_to_utf8(root_str);
                if (seen_mount_roots.contains(ascii_lower(mount_utf8)))
                    continue;

                // Pure Object Manager lookup (no handle/VPB open) catches non-harddisk virtual drives
                // and volumes already accounted for (including our own locked RAW volumes).
                const std::wstring drive_name = root_str.substr(0, 2U);
                if (const auto drive_dos_target = query_volume_dos_target(drive_name); drive_dos_target) {
                    if (!is_win32_harddisk_dos_target(*drive_dos_target))
                        continue;
                    if (seen_dos_targets.contains(ascii_lower(*drive_dos_target)))
                        continue;
                }

                // MountMgr query does not open the VPB, avoiding collisions with our locked RAW handles.
                std::array<wchar_t, MAX_PATH + 1> mapped_guid{};
                std::string mapped_canonical;
                std::string mapped_device_path;
                if (::GetVolumeNameForVolumeMountPointW(root_str.c_str(), mapped_guid.data(),
                                                        static_cast<DWORD>(mapped_guid.size())) != FALSE) {
                    std::wstring mapped_no_slash{mapped_guid.data()};
                    while (!mapped_no_slash.empty() && mapped_no_slash.back() == L'\\')
                        mapped_no_slash.pop_back();
                    mapped_device_path = wide_to_utf8(mapped_no_slash);
                    mapped_canonical = canonicalize_win32_volume_guid(mapped_device_path);
                    if (!mapped_canonical.empty()) {
                        if (seen_guids.contains(mapped_canonical))
                            continue;
                        if (owned_locked_raw_guids.contains(mapped_canonical)) {
                            Win32VolumeRecord owned_record;
                            owned_record.canonical_guid = mapped_canonical;
                            owned_record.device_path = mapped_device_path;
                            owned_record.is_harddisk_device = true;
                            owned_record.disks.push_back(target_disk);
                            records.push_back(std::move(owned_record));
                            seen_guids.insert(mapped_canonical);
                            continue;
                        }
                    }
                }

                const std::wstring device_path = std::wstring{LR"(\\.\)"} + drive_name;
                Win32VolumeRecord record;
                record.canonical_guid = mapped_canonical;
                record.device_path = !mapped_device_path.empty() ? mapped_device_path : wide_to_utf8(device_path);
                record.mount_points.push_back(mount_utf8);
                Handle h{::CreateFileW(device_path.c_str(), 0, kShareAllMetadata, nullptr, OPEN_EXISTING, 0, nullptr)};
                if (!h.valid()) {
                    record.open_error = static_cast<std::uint32_t>(::GetLastError());
                    records.push_back(std::move(record));
                    continue;
                }
                query_strict_volume_disks(h.h, record.disks, record.is_harddisk_device, record.extents_error);
                if (record.is_harddisk_device && std::ranges::find(record.disks, target_disk) != record.disks.end()) {
                    const auto info = query_volume_info(root_str.c_str());
                    record.info_ok = info.ok;
                    record.info_error = info.last_error;
                    record.filesystem = info.filesystem;
                    record.label = info.label;
                }
                records.push_back(std::move(record));
            }
        }
    }

    return classify_win32_strict_volumes(target_disk, layout, records, owned_locked_raw_guids, enumeration_complete);
}

Result<std::vector<Win32LockedVolume>>
win32_lock_raw_volumes_without_dismount(std::uint32_t target_disk,
                                        const std::vector<Win32RawVolumeTarget> &raw_volumes) {
    ThreadErrorModeGuard error_mode;
    std::vector<Win32LockedVolume> locked;
    locked.reserve(raw_volumes.size());
    for (const auto &target : raw_volumes) {
        if (target.canonical_guid.empty() || target.device_path.empty())
            return fail(Errc::device_busy);
        std::wstring no_slash = utf8_to_wide(target.device_path);
        while (!no_slash.empty() && no_slash.back() == L'\\')
            no_slash.pop_back();
        if (no_slash.empty())
            return fail(Errc::device_busy);

        Handle v{::CreateFileW(no_slash.c_str(), GENERIC_READ | GENERIC_WRITE, kShareAll, nullptr, OPEN_EXISTING, 0,
                               nullptr)};
        if (!v.valid()) {
            const DWORD err = ::GetLastError();
            if (err == 0 || err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION)
                return fail(Errc::device_busy);
            return fail(win_error(err));
        }

        if (!win32_volume_handle_belongs_to_disk(v.h, target_disk))
            return fail(Errc::device_changed);

        // Query the filesystem directly on the open DASD handle rather than reopening
        // `\\?\Volume{...}\` by path: opening `v` mounts \FileSystem\RAW on the VPB, and a
        // concurrent path-based GetVolumeInformationW(L"\\?\Volume{...}\") sends
        // FILE_DIRECTORY_FILE with FileName="\" into RawCreate, which fails with
        // ERROR_INVALID_PARAMETER / ERROR_SHARING_VIOLATION instead of ERROR_UNRECOGNIZED_VOLUME.
        const auto info = query_volume_info_by_handle(v.h);
        if (!is_win32_raw_volume_info(info.ok, info.last_error, info.filesystem)) {
            constexpr std::uint32_t kFveELockedVolume = 0x80310000U;
            if (info.ok || info.last_error == 0U || info.last_error == kFveELockedVolume)
                return fail(Errc::device_busy);
            return fail(win_error(static_cast<DWORD>(info.last_error)));
        }

        DWORD returned = 0;
        bool is_locked = false;
        for (int attempt = 0; attempt < 20 && !is_locked; ++attempt) {
            is_locked = ::DeviceIoControl(v.h, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &returned, nullptr) != FALSE;
            if (!is_locked) {
                const DWORD lock_err = ::GetLastError();
                if (lock_err == ERROR_ACCESS_DENIED && !detail::is_elevated())
                    return fail(win_error(lock_err));
                if (lock_err != 0 && !is_win32_transient_lock_error(static_cast<std::uint32_t>(lock_err)))
                    return fail(win_error(lock_err));
                if (attempt + 1 < 20)
                    ::Sleep(100);
            }
        }
        if (!is_locked)
            return fail(Errc::device_busy);
        locked.push_back(Win32LockedVolume{std::move(v), target.canonical_guid});
    }
    return locked;
}

bool win32_volume_handle_belongs_to_disk(HANDLE volume_handle, std::uint32_t target_disk) {
    if (volume_handle == INVALID_HANDLE_VALUE || volume_handle == nullptr)
        return false;
    std::vector<std::uint32_t> disks;
    bool is_harddisk = true;
    std::uint32_t extents_error = 0U;
    query_strict_volume_disks(volume_handle, disks, is_harddisk, extents_error);
    return is_harddisk && extents_error == 0U && std::ranges::find(disks, target_disk) != disks.end();
}

} // namespace rawdisk::detail
