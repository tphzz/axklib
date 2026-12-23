#include "linux_host_volumes.hpp"
#include "detail.hpp"
#include "host_volumes_common.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <dbus/dbus.h>
#include <sys/sysmacros.h>
#include <sys/types.h>

namespace rawdisk::detail {
namespace {

namespace fs = std::filesystem;

std::string read_sysfs_line(const fs::path &path) {
    std::ifstream f(path);
    std::string s;
    if (f)
        std::getline(f, s);
    return trim(s);
}

std::string unescape_octal(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 3U < text.size() &&
            std::ranges::all_of(text.substr(i + 1U, 3U), [](char c) { return c >= '0' && c <= '7'; })) {
            const int v = (text[i + 1U] - '0') * 64 + (text[i + 2U] - '0') * 8 + (text[i + 3U] - '0');
            out.push_back(static_cast<char>(v));
            i += 3U;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F')
        return 10 + (c - 'A');
    return -1;
}

std::string unescape_udev_hex(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 3U < text.size() && text[i + 1U] == 'x') {
            const int hi = hex_nibble(text[i + 2U]);
            const int lo = hex_nibble(text[i + 3U]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 3U;
                continue;
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

std::string read_byte_array(DBusMessageIter &iter) {
    if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY ||
        dbus_message_iter_get_element_type(&iter) != DBUS_TYPE_BYTE) {
        return {};
    }
    DBusMessageIter sub{};
    dbus_message_iter_recurse(&iter, &sub);
    const char *raw = nullptr;
    int count = 0;
    dbus_message_iter_get_fixed_array(&sub, &raw, &count);
    if (!raw || count <= 0)
        return {};
    std::size_t len = static_cast<std::size_t>(count);
    while (len > 0 && raw[len - 1U] == '\0')
        --len;
    return std::string(raw, len);
}

std::map<std::string, LinuxUdisksVolume> query_udisks2_host_volumes() {
    std::map<std::string, LinuxUdisksVolume> result;
    static const bool threads_ok = dbus_threads_init_default() != FALSE;
    if (!threads_ok)
        return result;

    struct BusError {
        DBusError value{};
        BusError() { dbus_error_init(&value); }
        ~BusError() { dbus_error_free(&value); }
    } err;

    struct ConnDeleter {
        void operator()(DBusConnection *c) const noexcept {
            dbus_connection_close(c);
            dbus_connection_unref(c);
        }
    };
    struct MsgDeleter {
        void operator()(DBusMessage *m) const noexcept { dbus_message_unref(m); }
    };

    std::unique_ptr<DBusConnection, ConnDeleter> conn{dbus_bus_get_private(DBUS_BUS_SYSTEM, &err.value)};
    if (!conn)
        return result;
    dbus_connection_set_exit_on_disconnect(conn.get(), FALSE);

    std::unique_ptr<DBusMessage, MsgDeleter> req{
        dbus_message_new_method_call("org.freedesktop.UDisks2", "/org/freedesktop/UDisks2",
                                     "org.freedesktop.DBus.ObjectManager", "GetManagedObjects")};
    if (!req)
        return result;

    std::unique_ptr<DBusMessage, MsgDeleter> reply{
        dbus_connection_send_with_reply_and_block(conn.get(), req.get(), 1500, &err.value)};
    if (!reply)
        return result;

    DBusMessageIter root{};
    if (!dbus_message_iter_init(reply.get(), &root) || dbus_message_iter_get_arg_type(&root) != DBUS_TYPE_ARRAY)
        return result;

    DBusMessageIter obj_entry{};
    dbus_message_iter_recurse(&root, &obj_entry);
    while (dbus_message_iter_get_arg_type(&obj_entry) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter obj_kv{};
        dbus_message_iter_recurse(&obj_entry, &obj_kv);
        if (dbus_message_iter_get_arg_type(&obj_kv) == DBUS_TYPE_OBJECT_PATH) {
            dbus_message_iter_next(&obj_kv);
            if (dbus_message_iter_get_arg_type(&obj_kv) == DBUS_TYPE_ARRAY) {
                std::string dev_key;
                std::string device_path;
                std::string id_type;
                std::string id_version;
                std::string id_label;
                std::vector<std::string> mount_points;

                DBusMessageIter iface_entry{};
                dbus_message_iter_recurse(&obj_kv, &iface_entry);
                while (dbus_message_iter_get_arg_type(&iface_entry) == DBUS_TYPE_DICT_ENTRY) {
                    DBusMessageIter iface_kv{};
                    dbus_message_iter_recurse(&iface_entry, &iface_kv);
                    const char *iface_name = nullptr;
                    if (dbus_message_iter_get_arg_type(&iface_kv) == DBUS_TYPE_STRING) {
                        dbus_message_iter_get_basic(&iface_kv, &iface_name);
                        dbus_message_iter_next(&iface_kv);
                    }
                    const std::string_view iface = iface_name ? std::string_view{iface_name} : std::string_view{};
                    if ((iface == "org.freedesktop.UDisks2.Block" || iface == "org.freedesktop.UDisks2.Filesystem") &&
                        dbus_message_iter_get_arg_type(&iface_kv) == DBUS_TYPE_ARRAY) {
                        DBusMessageIter prop_entry{};
                        dbus_message_iter_recurse(&iface_kv, &prop_entry);
                        while (dbus_message_iter_get_arg_type(&prop_entry) == DBUS_TYPE_DICT_ENTRY) {
                            DBusMessageIter prop_kv{};
                            dbus_message_iter_recurse(&prop_entry, &prop_kv);
                            const char *prop_name = nullptr;
                            if (dbus_message_iter_get_arg_type(&prop_kv) == DBUS_TYPE_STRING) {
                                dbus_message_iter_get_basic(&prop_kv, &prop_name);
                                dbus_message_iter_next(&prop_kv);
                            }
                            const std::string_view prop = prop_name ? std::string_view{prop_name} : std::string_view{};
                            if (dbus_message_iter_get_arg_type(&prop_kv) == DBUS_TYPE_VARIANT) {
                                DBusMessageIter var{};
                                dbus_message_iter_recurse(&prop_kv, &var);
                                if (iface == "org.freedesktop.UDisks2.Block") {
                                    if (prop == "DeviceNumber" &&
                                        dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_UINT64) {
                                        dbus_uint64_t devnum = 0;
                                        dbus_message_iter_get_basic(&var, &devnum);
                                        if (devnum != 0) {
                                            dev_key = std::to_string(major(static_cast<dev_t>(devnum))) + ':' +
                                                      std::to_string(minor(static_cast<dev_t>(devnum)));
                                        }
                                    } else if (prop == "Device") {
                                        device_path = read_byte_array(var);
                                    } else if (prop == "IdType" &&
                                               dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING) {
                                        const char *v = nullptr;
                                        dbus_message_iter_get_basic(&var, &v);
                                        if (v)
                                            id_type = v;
                                    } else if (prop == "IdVersion" &&
                                               dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING) {
                                        const char *v = nullptr;
                                        dbus_message_iter_get_basic(&var, &v);
                                        if (v)
                                            id_version = v;
                                    } else if (prop == "IdLabel" &&
                                               dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING) {
                                        const char *v = nullptr;
                                        dbus_message_iter_get_basic(&var, &v);
                                        if (v)
                                            id_label = v;
                                    }
                                } else if (iface == "org.freedesktop.UDisks2.Filesystem" && prop == "MountPoints" &&
                                           dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
                                    DBusMessageIter mp_it{};
                                    dbus_message_iter_recurse(&var, &mp_it);
                                    while (dbus_message_iter_get_arg_type(&mp_it) == DBUS_TYPE_ARRAY) {
                                        if (auto mp = read_byte_array(mp_it); !mp.empty())
                                            mount_points.push_back(std::move(mp));
                                        dbus_message_iter_next(&mp_it);
                                    }
                                }
                            }
                            dbus_message_iter_next(&prop_entry);
                        }
                    }
                    dbus_message_iter_next(&iface_entry);
                }

                if (!dev_key.empty()) {
                    LinuxUdisksVolume vol;
                    vol.device = std::move(device_path);
                    vol.filesystem = normalize_host_filesystem(id_type, id_version);
                    vol.label = std::move(id_label);
                    vol.mount_points = std::move(mount_points);
                    if (!vol.filesystem.empty() || !vol.label.empty() || !vol.mount_points.empty())
                        result.insert_or_assign(std::move(dev_key), std::move(vol));
                }
            }
        }
        dbus_message_iter_next(&obj_entry);
    }
    return result;
}

} // namespace

std::map<std::string, std::vector<LinuxMountEntry>> parse_linux_mountinfo(std::istream &input) {
    std::map<std::string, std::vector<LinuxMountEntry>> result;
    std::string line;
    std::size_t count = 0;
    while (std::getline(input, line)) {
        if (++count > 8192U || line.size() > 65536U)
            break;
        std::istringstream iss{line};
        std::vector<std::string> fields;
        for (std::string tok; iss >> tok;)
            fields.push_back(std::move(tok));
        const auto sep = std::ranges::find(fields, "-");
        if (fields.size() < 10U || sep == fields.end() || fields.end() - sep < 4)
            continue;
        result[fields[2]].push_back(LinuxMountEntry{unescape_octal(*(sep + 2)), unescape_octal(fields[4]),
                                                    normalize_host_filesystem(*(sep + 1))});
    }
    return result;
}

LinuxUdevFsInfo parse_linux_udev_data(std::istream &input) {
    std::string fs_type;
    std::string fs_version;
    std::string fs_label;
    std::string line;
    std::size_t count = 0;
    while (std::getline(input, line)) {
        if (++count > 4096U || line.size() > 8192U)
            break;
        if (!line.starts_with("E:"))
            continue;
        const std::string_view kv = std::string_view{line}.substr(2U);
        if (kv.starts_with("ID_FS_TYPE="))
            fs_type = std::string{kv.substr(11U)};
        else if (kv.starts_with("ID_FS_VERSION="))
            fs_version = std::string{kv.substr(14U)};
        else if (kv.starts_with("ID_FS_LABEL_ENC="))
            fs_label = unescape_udev_hex(kv.substr(16U));
        else if (fs_label.empty() && kv.starts_with("ID_FS_LABEL="))
            fs_label = std::string{kv.substr(12U)};
    }
    return LinuxUdevFsInfo{normalize_host_filesystem(fs_type, fs_version), std::move(fs_label)};
}

std::vector<std::string> parse_linux_swaps(std::istream &input) {
    std::vector<std::string> result;
    std::string line;
    if (!std::getline(input, line))
        return result; // header
    std::size_t count = 0;
    while (std::getline(input, line)) {
        if (++count > 512U)
            break;
        std::istringstream iss{line};
        std::string dev;
        if (iss >> dev)
            result.push_back(unescape_octal(dev));
    }
    return result;
}

void linux_attach_host_volumes_from_sources(std::vector<DeviceInfo> &devices, const fs::path &sysfs,
                                            const std::map<std::string, LinuxUdisksVolume> &udisks,
                                            const std::map<std::string, std::vector<LinuxMountEntry>> &mounts,
                                            const fs::path &udev_data_dir, const std::vector<std::string> &swaps) {
    // Also index mountinfo entries by device path so filesystems with anonymous st_dev
    // numbers (such as Btrfs reporting 0:NN in mountinfo) are still matched accurately.
    std::map<std::string, std::vector<LinuxMountEntry>> mounts_by_device;
    for (const auto &[key, entries] : mounts) {
        (void)key;
        for (const auto &entry : entries) {
            if (!entry.device.empty() && entry.device.starts_with('/'))
                mounts_by_device[entry.device].push_back(entry);
        }
    }

    for (auto &info : devices) {
        const auto name = fs::path{info.path}.filename();
        const auto block_root = sysfs / "block" / name;
        struct NodeEntry {
            std::string dev_key;
            std::string dev_path;
        };
        std::vector<NodeEntry> nodes;
        if (const auto whole_dev = read_sysfs_line(block_root / "dev"); !whole_dev.empty())
            nodes.push_back({whole_dev, info.path});

        std::error_code ec;
        for (fs::directory_iterator it{block_root, ec}, end; !ec && it != end; it.increment(ec)) {
            std::error_code exists_ec;
            if (fs::exists(it->path() / "partition", exists_ec)) {
                const auto part_dev = read_sysfs_line(it->path() / "dev");
                if (!part_dev.empty())
                    nodes.push_back({part_dev, "/dev/" + it->path().filename().string()});
            }
            if (nodes.size() >= 129U)
                break;
        }

        const std::set<std::string> swap_set(swaps.begin(), swaps.end());
        std::set<std::string> matched_swaps;
        std::vector<HostVolumeSummary> collected;
        for (const auto &node : nodes) {
            std::string fs_name;
            std::string label;
            std::string dev_name = node.dev_path;
            std::set<std::string> mount_points;

            if (const auto u = udisks.find(node.dev_key); u != udisks.end()) {
                if (!u->second.device.empty())
                    dev_name = u->second.device;
                fs_name = u->second.filesystem;
                label = u->second.label;
                for (const auto &mp : u->second.mount_points)
                    mount_points.insert(mp);
            }

            if (!udev_data_dir.empty() && (fs_name.empty() || label.empty())) {
                std::ifstream udev_file(udev_data_dir / ("b" + node.dev_key));
                if (udev_file) {
                    const auto parsed = parse_linux_udev_data(udev_file);
                    if (fs_name.empty())
                        fs_name = parsed.filesystem;
                    if (label.empty())
                        label = parsed.label;
                }
            }

            const auto merge_mounts = [&](const std::vector<LinuxMountEntry> &entries) {
                for (const auto &entry : entries) {
                    if (!entry.mount_point.empty())
                        mount_points.insert(entry.mount_point);
                    if (fs_name.empty() || fs_name == "fuseblk")
                        fs_name = entry.filesystem;
                    if (dev_name.empty())
                        dev_name = entry.device;
                }
            };
            if (const auto m = mounts.find(node.dev_key); m != mounts.end())
                merge_mounts(m->second);
            if (const auto m = mounts_by_device.find(node.dev_path); m != mounts_by_device.end())
                merge_mounts(m->second);

            if (swap_set.contains(node.dev_path) || swap_set.contains(dev_name)) {
                mount_points.insert("[active swap]");
                if (fs_name.empty())
                    fs_name = "swap";
                matched_swaps.insert(node.dev_path);
                matched_swaps.insert(dev_name);
            }

            if (!mount_points.empty()) {
                for (const auto &mp : mount_points)
                    collected.push_back(HostVolumeSummary{dev_name, mp, fs_name, label, true});
            } else if (!fs_name.empty() || !label.empty()) {
                collected.push_back(HostVolumeSummary{dev_name, {}, fs_name, label, false});
            }
        }

        for (const auto &swap_dev : swaps) {
            if (matched_swaps.contains(swap_dev))
                continue;
            if (swap_dev == info.path || (swap_dev.starts_with(info.path) && swap_dev.size() > info.path.size() &&
                                          swap_dev[info.path.size()] >= '0' && swap_dev[info.path.size()] <= '9')) {
                collected.push_back(HostVolumeSummary{swap_dev, "[active swap]", "swap", {}, true});
            }
        }

        sort_and_dedupe_host_volumes(collected);
        info.host_volumes = std::move(collected);
    }
}

void linux_attach_host_volumes(std::vector<DeviceInfo> &devices) {
    const fs::path root = sysfs_root();
    if (devices.empty() || root != "/sys")
        return; // keep synthetic sysfs tests hermetic
    std::map<std::string, std::vector<LinuxMountEntry>> mounts;
    if (std::ifstream mountinfo{"/proc/self/mountinfo"})
        mounts = parse_linux_mountinfo(mountinfo);
    std::vector<std::string> swaps;
    if (std::ifstream swapfile{"/proc/swaps"})
        swaps = parse_linux_swaps(swapfile);
    // Prefer sub-millisecond local kernel + udev reads; only open a D-Bus connection to
    // UDisks2 when /run/udev/data is unavailable or unreadable.
    std::error_code udev_ec;
    const bool udev_readable = fs::is_directory("/run/udev/data", udev_ec) && !udev_ec &&
                               (fs::directory_iterator{"/run/udev/data", udev_ec}, !udev_ec);
    const auto udisks = udev_readable ? std::map<std::string, LinuxUdisksVolume>{} : query_udisks2_host_volumes();
    linux_attach_host_volumes_from_sources(devices, root, udisks, mounts, "/run/udev/data", swaps);
}

} // namespace rawdisk::detail
