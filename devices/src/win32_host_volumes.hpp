#pragma once

#include "rawdisk/block_device.hpp"
#include "win32_common.hpp"
#include "win32_format_safety.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace rawdisk::detail {

struct Win32LockedVolume {
    Handle handle;
    std::string canonical_guid;
};

// Unprivileged best-effort enumeration of Windows drive letters, mount points,
// labels, and OS-reported filesystems mapped by PhysicalDrive disk number for the
// specified target USB disks. Never triggers UAC, never queries non-target disks,
// and never pops Windows "Insert a disk" dialogs.
std::map<std::uint32_t, std::vector<HostVolumeSummary>>
win32_enumerate_host_volumes(const std::set<std::uint32_t> &target_disks);

// Fail-closed strict volume inspection for non-dismounting formatting on Windows.
// Inspects lettered, folder-mounted, and unlettered Windows volumes without ever
// dismounting any volume, skipping owned locked RAW volume GUIDs before opening.
Win32StrictVolumeReport win32_inspect_strict_volumes(std::uint32_t target_disk, HANDLE target_disk_handle,
                                                     bool removable,
                                                     const std::set<std::string> &owned_locked_raw_guids = {});

// Locks RAW volumes on `target_disk` via FSCTL_LOCK_VOLUME without ever calling
// FSCTL_DISMOUNT_VOLUME. Re-verifies disk membership and RAW state before locking.
Result<std::vector<Win32LockedVolume>>
win32_lock_raw_volumes_without_dismount(std::uint32_t target_disk,
                                        const std::vector<Win32RawVolumeTarget> &raw_volumes);

// Re-verifies that a held locked volume handle still maps to `target_disk`.
bool win32_volume_handle_belongs_to_disk(HANDLE volume_handle, std::uint32_t target_disk);

} // namespace rawdisk::detail
