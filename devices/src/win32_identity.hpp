#pragma once

#include "rawdisk/block_device.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <string_view>
#include <system_error>

namespace rawdisk::detail {

struct Win32UsbIdentity {
    std::string carrier_id;
    std::string connection_id;
    std::string disk_instance_id;
};

template <class Api> Result<Win32UsbIdentity> win32_node_identity(Api &api, std::uint32_t instance) {
    const auto disk_id = api.device_id(instance);
    if (!disk_id)
        return std::unexpected(disk_id.error());
    if (disk_id->empty())
        return std::unexpected(make_error_code(Errc::device_identity_unavailable));
    const auto disk_arrival = api.last_arrival(instance);
    if (!disk_arrival)
        return std::unexpected(disk_arrival.error());
    if (*disk_arrival == 0)
        return std::unexpected(make_error_code(Errc::device_identity_unavailable));
    for (std::size_t depth = 0; depth < 64; ++depth) {
        auto name = api.device_id(instance);
        if (!name)
            return std::unexpected(name.error());
        if (name->empty())
            return std::unexpected(make_error_code(Errc::device_identity_unavailable));
        if (name->starts_with("USB\\VID_") && name->find("&MI_") == std::string::npos) {
            const auto usb_arrival = api.last_arrival(instance);
            if (!usb_arrival)
                return std::unexpected(usb_arrival.error());
            if (*usb_arrival == 0)
                return std::unexpected(make_error_code(Errc::device_identity_unavailable));
            // DEVINST values are opaque handles, not identities shared with the UAC helper.
            return Win32UsbIdentity{*name,
                                    std::format("{}:{}:{}:{}:{}:{}", name->size(), *name, disk_id->size(), *disk_id,
                                                *usb_arrival, *disk_arrival),
                                    *disk_id};
        }
        auto parent = api.parent(instance);
        if (!parent)
            return std::unexpected(parent.error());
        instance = *parent;
    }
    return std::unexpected(make_error_code(Errc::device_identity_unavailable));
}

template <class Api> Result<void> win32_revalidate_identity(Api &api, const Win32UsbIdentity &bound) {
    if (bound.disk_instance_id.empty() || bound.carrier_id.empty() || bound.connection_id.empty())
        return std::unexpected(make_error_code(Errc::device_identity_unavailable));
    const auto instance = api.locate(bound.disk_instance_id);
    if (!instance)
        return std::unexpected(instance.error());
    const auto current = win32_node_identity(api, *instance);
    if (!current)
        return std::unexpected(current.error());
    if (current->carrier_id != bound.carrier_id || current->connection_id != bound.connection_id ||
        current->disk_instance_id != bound.disk_instance_id)
        return std::unexpected(make_error_code(Errc::device_connection_changed));
    return {};
}

inline std::error_code win32_identity_mismatch(const DeviceInfo &actual, const DeviceInfo &expected) noexcept {
    if (actual.path != expected.path)
        return make_error_code(Errc::device_changed);
    if (actual.carrier_id.empty() || actual.connection_id.empty() || expected.carrier_id.empty() ||
        expected.connection_id.empty())
        return make_error_code(Errc::device_identity_unavailable);
    if (actual.carrier_id != expected.carrier_id || actual.connection_id != expected.connection_id)
        return make_error_code(Errc::device_connection_changed);
    if (actual.model != expected.model || actual.serial != expected.serial || actual.removable != expected.removable)
        return make_error_code(Errc::device_descriptor_changed);
    if (actual.size_bytes != expected.size_bytes || actual.sector_size != expected.sector_size)
        return make_error_code(Errc::device_geometry_changed);
    return {};
}

// Normalizes Windows verbatim extended-length paths (for example from canonicalize)
// back to standard Win32 paths accepted by ShellExecuteExW("runas"):
// strips the extended-length local drive prefix and converts extended UNC prefixes
// to standard UNC share syntax, while leaving non-drive device namespace paths intact.
inline std::wstring normalize_win32_shell_path(std::wstring_view path) {
    if (path.size() >= 8U && path.substr(0U, 4U) == LR"(\\?\)" && (path[4U] == L'U' || path[4U] == L'u') &&
        (path[5U] == L'N' || path[5U] == L'n') && (path[6U] == L'C' || path[6U] == L'c') && path[7U] == L'\\') {
        std::wstring result{LR"(\\)"};
        result.append(path.substr(8U));
        return result;
    }
    if (path.size() >= 6U && path.substr(0U, 4U) == LR"(\\?\)" &&
        ((path[4U] >= L'A' && path[4U] <= L'Z') || (path[4U] >= L'a' && path[4U] <= L'z')) && path[5U] == L':') {
        return std::wstring{path.substr(4U)};
    }
    return std::wstring{path};
}

} // namespace rawdisk::detail
