#pragma once

#include "rawdisk/block_device.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace rawdisk::detail {

// Unprivileged best-effort enumeration of Windows drive letters, mount points,
// labels, and OS-reported filesystems mapped by PhysicalDrive disk number for the
// specified target USB disks. Never triggers UAC, never queries non-target disks,
// and never pops Windows "Insert a disk" dialogs.
std::map<std::uint32_t, std::vector<HostVolumeSummary>>
win32_enumerate_host_volumes(const std::set<std::uint32_t> &target_disks);

} // namespace rawdisk::detail
