#pragma once

#include "rawdisk/block_device.hpp"

#include <filesystem>
#include <istream>
#include <map>
#include <string>
#include <vector>

namespace rawdisk::detail {

struct LinuxMountEntry {
    std::string device;
    std::string mount_point;
    std::string filesystem;
};

struct LinuxUdevFsInfo {
    std::string filesystem;
    std::string label;
};

struct LinuxUdisksVolume {
    std::string device;
    std::string filesystem;
    std::string label;
    std::vector<std::string> mount_points;
};

// Pure testable parsers (used both by live Linux enumeration and unit tests).
std::map<std::string, std::vector<LinuxMountEntry>> parse_linux_mountinfo(std::istream &input);
LinuxUdevFsInfo parse_linux_udev_data(std::istream &input);
std::vector<std::string> parse_linux_swaps(std::istream &input);

// Attaches advisory unprivileged host_volumes to devices using sysfs partition children,
// optional UDisks2 data, mountinfo, udev database files, and active swaps.
void linux_attach_host_volumes_from_sources(std::vector<DeviceInfo> &devices, const std::filesystem::path &sysfs,
                                            const std::map<std::string, LinuxUdisksVolume> &udisks,
                                            const std::map<std::string, std::vector<LinuxMountEntry>> &mounts,
                                            const std::filesystem::path &udev_data_dir,
                                            const std::vector<std::string> &swaps);

void linux_attach_host_volumes(std::vector<DeviceInfo> &devices);

} // namespace rawdisk::detail
