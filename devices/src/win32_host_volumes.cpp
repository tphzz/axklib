#include "win32_host_volumes.hpp"
#include "host_volumes_common.hpp"
#include "win32_common.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <map>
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
                Handle h{::CreateFileW(device_path.c_str(), 0, kShareAll, nullptr, OPEN_EXISTING, 0, nullptr)};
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
            Handle h{::CreateFileW(no_slash.c_str(), 0, kShareAll, nullptr, OPEN_EXISTING, 0, nullptr)};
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

} // namespace rawdisk::detail
