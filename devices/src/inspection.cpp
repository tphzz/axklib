#include "rawdisk/inspection.hpp"
#include "detail.hpp"

#include <algorithm>

namespace rawdisk {
Result<DevicePresentation> describe_usb_device(const DeviceInfo &expected) noexcept {
    return detail::guard([&] { return detail::presentation_platform(expected); });
}

Result<DeviceInventory> inspect_usb_device(const DeviceInfo &expected, BlockDevice *retained_claim,
                                           AuthorizationSession *authorization) noexcept {
    return detail::guard([&]() -> Result<DeviceInventory> {
        if (expected.carrier_id.empty() || expected.connection_id.empty())
            return detail::fail(Errc::device_identity_unavailable);
        auto devices = list_usb_devices();
        if (!devices)
            return detail::fail(devices.error());
        const auto match_count = std::ranges::count_if(
            *devices, [&](const auto &device) { return detail::same_identity(device, expected); });
        if (match_count != 1)
            return detail::fail(Errc::device_changed);
        const auto target =
            std::ranges::find_if(*devices, [&](const auto &device) { return detail::same_identity(device, expected); });
        if (retained_claim) {
            if (auto claimed = retained_claim->verify_non_dismounting_claim(expected); !claimed)
                return detail::fail(claimed.error());
        }
        DeviceInventory inventory;
        if (auto presentation = detail::presentation_platform(expected); presentation)
            inventory.presentation = std::move(*presentation);
        auto member = detail::inventory_platform(*target, retained_claim, authorization);
        if (!member)
            return detail::fail(member.error());
        inventory.members.push_back(*target);
        inventory.complete = member->complete;
        inventory.non_dismounting_claim_supported = member->non_dismounting_claim_supported;
        inventory.mounted = std::move(member->mounted);
        inventory.notices = std::move(member->notices);
        const bool has_sibling_lun = std::ranges::any_of(*devices, [&](const auto &device) {
            return device.carrier_id == expected.carrier_id && !detail::same_identity(device, expected);
        });
        if (has_sibling_lun) {
            inventory.notices.push_back("Another card or disk is active on the same USB reader; verify the device "
                                        "path and capacity before formatting.");
        }
        return inventory;
    });
}
} // namespace rawdisk
