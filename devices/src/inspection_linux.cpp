#include "authorization_session.hpp"
#include "detail.hpp"
#include "linux_authorization.hpp"
#include "posix_fd.hpp"
#include "rawdisk/inspection.hpp"

#include <algorithm>
#include <cerrno>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

namespace rawdisk::detail {
namespace {
std::string line(const std::filesystem::path &path) {
    std::ifstream input(path);
    std::string value;
    if (input)
        std::getline(input, value);
    if (value.size() > 4096U)
        return {};
    return trim(value);
}
std::string mount_text(std::string_view text) {
    std::string result;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '\\' && index + 3U < text.size() &&
            std::ranges::all_of(text.substr(index + 1U, 3U), [](char c) { return c >= '0' && c <= '7'; })) {
            const auto value = (text[index + 1U] - '0') * 64 + (text[index + 2U] - '0') * 8 + text[index + 3U] - '0';
            result.push_back(static_cast<char>(value));
            index += 3U;
        } else {
            result.push_back(text[index]);
        }
    }
    return result;
}

Result<void> append_mounts(const std::filesystem::path &path, const std::set<std::string> &devices,
                           const std::set<std::string> &device_paths, DeviceInventory &result) {
    std::ifstream mounts{path};
    if (!mounts)
        return fail(Errc::device_busy);
    std::string text;
    std::size_t lines{};
    while (std::getline(mounts, text)) {
        if (++lines > 4096U || text.size() > 65536U)
            return fail(Errc::device_busy);
        std::istringstream fields{text};
        std::vector<std::string> values;
        for (std::string field; fields >> field;)
            values.push_back(std::move(field));
        const auto separator = std::ranges::find(values, "-");
        if (values.size() < 10U || separator == values.end() || values.end() - separator < 4)
            return fail(Errc::device_busy);
        const auto source_device = mount_text(*(separator + 2));
        if (devices.contains(values[2]) || device_paths.contains(source_device))
            result.mounted.push_back({source_device, mount_text(values[4]), *(separator + 1), {}});
    }
    if (!mounts.eof())
        return fail(Errc::device_busy);
    return {};
}

bool contains_mount_point(const std::vector<HostVolume> &mounted, std::string_view mount_point) {
    return std::ranges::any_of(mounted, [&](const HostVolume &entry) { return entry.mount_point == mount_point; });
}

} // namespace

Result<DevicePresentation> presentation_platform(const DeviceInfo &info) {
    const std::filesystem::path usb{info.carrier_id};
    return DevicePresentation{line(usb / "manufacturer"), line(usb / "product"), line(usb / "serial"),
                              line(usb / "idVendor"), line(usb / "idProduct")};
}

Result<DeviceInventory> inventory_platform(const DeviceInfo &info, BlockDevice *retained_claim,
                                           AuthorizationSession *authorization) {
    DeviceInventory result;
    const auto name = std::filesystem::path{info.path}.filename();
    const auto root = sysfs_root() / "block" / name;
    std::set<std::string> devices;
    std::set<std::string> device_paths{info.path};
    const auto whole = line(root / "dev");
    if (whole.empty())
        return fail(Errc::device_identity_unavailable);
    devices.insert(whole);
    std::vector<std::filesystem::path> block_nodes{root};
    std::error_code error;
    for (std::filesystem::directory_iterator at{root, error}, end; !error && at != end; at.increment(error)) {
        if (std::filesystem::exists(at->path() / "partition", error)) {
            const auto device = line(at->path() / "dev");
            if (device.empty())
                return fail(Errc::device_identity_unavailable);
            devices.insert(device);
            device_paths.insert("/dev/" + at->path().filename().string());
            block_nodes.push_back(at->path());
        }
        if (devices.size() > 129U)
            return fail(Errc::device_busy);
    }
    if (error)
        return fail(error);
    for (const auto &node : block_nodes) {
        std::filesystem::directory_iterator holders{node / "holders", error};
        if (error || holders != std::filesystem::directory_iterator{}) {
            result.notices.push_back(
                "Device or partition is used by another kernel storage layer; formatting is blocked.");
            return result;
        }
    }
    if (auto loaded = append_mounts("/proc/self/mountinfo", devices, device_paths, result); !loaded)
        return fail(loaded.error());
    std::string text;
    std::ifstream swaps{"/proc/swaps"};
    if (!swaps || !std::getline(swaps, text))
        return fail(Errc::device_busy);
    while (std::getline(swaps, text)) {
        std::istringstream fields{text};
        std::string path;
        if (!(fields >> path))
            return fail(Errc::device_busy);
        path = mount_text(path);
        if (path == info.path || (path.starts_with(info.path) && path.size() > info.path.size() &&
                                  path[info.path.size()] >= '0' && path[info.path.size()] <= '9'))
            result.mounted.push_back({path, "[active swap]", "swap", {}});
    }
    if (!swaps.eof())
        return fail(Errc::device_busy);

    // Surface any mounts observed via host-volume enumeration (e.g. UDisks2 in another namespace).
    for (const auto &volume : info.host_volumes) {
        if (volume.mounted && !volume.mount_point.empty() && !contains_mount_point(result.mounted, volume.mount_point))
            result.mounted.push_back({volume.device, volume.mount_point, volume.filesystem, volume.label});
    }
    if (!result.mounted.empty())
        return result;

    // Linux whole-disk O_EXCL (bd_prepare_to_claim) is enforced kernel-wide across every
    // mount namespace, partition, active swap, and dm/md holder without crawling foreign
    // /proc/<pid>/ns/mnt symlinks (which always fail EACCES for non-root desktop users).
    if (!retained_claim) {
        std::optional<PosixFd> claim;
        PosixFd direct{::open(info.path.c_str(), O_RDONLY | O_EXCL | O_CLOEXEC | O_NOCTTY)};
        const int open_errno = direct.valid() ? 0 : errno;
        if (direct.valid()) {
            claim.emplace(std::move(direct));
        } else if ((open_errno == EACCES || open_errno == EPERM) && authorization &&
                   AuthorizationSessionAccess::options(*authorization).allow) {
            auto authorized = linux_authorized_open_exclusive_readonly(info.path, *authorization);
            if (authorized) {
                claim.emplace(std::move(*authorized));
            } else {
                const auto err = authorized.error();
                if (err == make_error_code(Errc::device_busy)) {
                    result.notices.push_back(
                        "Device or a partition is currently mounted or in use by the system; formatting is blocked.");
                } else if (err == make_error_code(Errc::elevation_cancelled)) {
                    result.notices.push_back(
                        "Permission prompt was cancelled; exclusive device claim could not be verified.");
                } else {
                    result.notices.push_back(
                        "Administrator authorization failed while verifying that the disk is unmounted; formatting is "
                        "blocked.");
                }
                return result;
            }
        }
        struct stat opened{};
        if (!claim || !claim->valid()) {
            if (open_errno == EBUSY) {
                result.notices.push_back(
                    "Device or a partition is currently mounted or in use by the system; formatting is blocked.");
            } else if (open_errno == EACCES || open_errno == EPERM) {
                result.notices.push_back(
                    "Permission denied while acquiring a read-only exclusive kernel claim; formatting is blocked.");
            } else {
                result.notices.push_back("A read-only exclusive kernel claim could not establish that the disk is "
                                         "unmounted; formatting is blocked.");
            }
            return result;
        }
        if (::fstat(claim->get(), &opened) != 0 || !S_ISBLK(opened.st_mode) ||
            std::to_string(major(opened.st_rdev)) + ':' + std::to_string(minor(opened.st_rdev)) != whole) {
            result.notices.push_back("A read-only exclusive kernel claim could not establish that the disk is "
                                     "unmounted; formatting is blocked.");
            return result;
        }
    }
    result.complete = true;
    result.non_dismounting_claim_supported = true;
    return result;
}
} // namespace rawdisk::detail
