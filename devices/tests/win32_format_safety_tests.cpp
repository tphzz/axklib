#include "test_util.hpp"
#include "win32_format_safety.hpp"

#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace rawdisk;
using namespace rawdisk::detail;

namespace {

std::string volume_guid(std::string_view tag, bool trailing_slash = false) {
    std::string out = std::string{"\\\\?\\Volume{"} + std::string{tag} + "}";
    if (trailing_slash)
        out.push_back('\\');
    return out;
}

std::string mount_root(char letter) { return std::string{letter} + ":\\"; }

Win32VolumeRecord make_volume(std::string_view tag, std::vector<std::uint32_t> disks = {},
                              std::vector<std::string> mounts = {}, bool harddisk = true) {
    Win32VolumeRecord rec;
    const std::string g = volume_guid(tag);
    rec.canonical_guid = canonicalize_win32_volume_guid(g);
    rec.device_path = g;
    rec.mount_points = std::move(mounts);
    rec.is_harddisk_device = harddisk;
    rec.disks = std::move(disks);
    return rec;
}

void guid_and_dos_target_helpers() {
    CHECK(canonicalize_win32_volume_guid(volume_guid("ABCD-1234", true)) == std::string{"\\\\?\\volume{abcd-1234}"});
    CHECK(canonicalize_win32_volume_guid(volume_guid("abcd-1234", false)) == std::string{"\\\\?\\volume{abcd-1234}"});

    CHECK(is_win32_harddisk_dos_target(R"(\Device\HarddiskVolume5)"));
    CHECK(is_win32_harddisk_dos_target(R"(\Device\Harddisk2\DR2)"));
    CHECK(is_win32_harddisk_dos_target(R"(\device\harddisk0\dp(1)0-0+1)"));
    CHECK(!is_win32_harddisk_dos_target(R"(\Device\HarddiskVolumeShadowCopy1)"));
    CHECK(!is_win32_harddisk_dos_target(R"(\Device\CdRom0)"));
    CHECK(!is_win32_harddisk_dos_target(R"(\Device\Floppy0)"));
    CHECK(!is_win32_harddisk_dos_target(R"(\Device\VeraCryptVolume1)"));
    CHECK(!is_win32_harddisk_dos_target(R"(\Device\ImDisk0)"));
}

void blank_and_raw_sfs_cards_are_eligible() {
    const Win32DiskLayoutSummary blank_layout{true, true, 0U};
    const auto blank = classify_win32_strict_volumes(2U, blank_layout, {}, {}, true);
    CHECK(blank.complete);
    CHECK(blank.mounted.empty());
    CHECK(blank.raw_volumes.empty());

    auto rec_a = make_volume("1111", {2U}, {mount_root('E')});
    rec_a.info_error = 1005U;
    auto rec_b = make_volume("2222", {2U});
    rec_b.info_ok = true;
    rec_b.filesystem = "RAW";

    const auto raw = classify_win32_strict_volumes(2U, blank_layout, {rec_a, rec_b}, {}, true);
    CHECK(raw.complete);
    CHECK(raw.mounted.empty());
    CHECK(raw.raw_volumes.size() == 2U);
    if (raw.raw_volumes.size() == 2U) {
        CHECK(raw.raw_volumes[0].canonical_guid == rec_a.canonical_guid);
        CHECK(raw.raw_volumes[0].device_path == rec_a.device_path);
        CHECK(raw.raw_volumes[1].canonical_guid == rec_b.canonical_guid);
    }
}

void lettered_unlettered_and_bitlocker_os_volumes_are_blocked() {
    const Win32DiskLayoutSummary layout{true, true, 1U};
    for (const std::string_view fs : {"FAT32", "exFAT", "NTFS", "FAT16", "ReFS"}) {
        auto rec = make_volume("os-vol", {2U}, {mount_root('F')});
        rec.info_ok = true;
        rec.filesystem = std::string{fs};
        rec.label = "DATA";
        const auto rep = classify_win32_strict_volumes(2U, layout, {rec}, {}, true);
        CHECK(rep.complete);
        CHECK(rep.raw_volumes.empty());
        CHECK(rep.mounted.size() == 1U);
        if (rep.mounted.size() == 1U) {
            CHECK(rep.mounted[0].mount_point == mount_root('F'));
            CHECK(rep.mounted[0].filesystem == fs);
        }
    }

    // Unlettered NTFS volume (drive letter removed in Disk Management) must still block.
    auto unlettered_rec = make_volume("unlettered", {2U});
    unlettered_rec.info_ok = true;
    unlettered_rec.filesystem = "NTFS";
    unlettered_rec.label = "RECOVERY";
    const auto unlettered = classify_win32_strict_volumes(2U, layout, {unlettered_rec}, {}, true);
    CHECK(unlettered.complete);
    CHECK(unlettered.mounted.size() == 1U);
    if (unlettered.mounted.size() == 1U) {
        CHECK(unlettered.mounted[0].mount_point == "(unlettered Windows volume)");
        CHECK(unlettered.mounted[0].filesystem == "NTFS");
    }

    // Locked BitLocker volume must block.
    auto bitlocker_rec = make_volume("bitlocker", {2U}, {mount_root('G')});
    bitlocker_rec.info_error = 0x80310000U;
    const auto bitlocker = classify_win32_strict_volumes(2U, layout, {bitlocker_rec}, {}, true);
    CHECK(bitlocker.complete);
    CHECK(bitlocker.mounted.size() == 1U);
    if (bitlocker.mounted.size() == 1U)
        CHECK(bitlocker.mounted[0].filesystem == "BitLocker");
}

void unrelated_volumes_empty_slots_and_layout_cross_check() {
    auto virtual_vol = make_volume("virtual", {}, {}, false);
    virtual_vol.open_error = 5U;

    auto gone_vol = make_volume("gone");
    gone_vol.open_error = 1167U;

    auto sibling_sd = make_volume("sibling-sd", {3U}, {mount_root('H')});
    sibling_sd.info_ok = true;
    sibling_sd.filesystem = "FAT32";

    auto disk0_locked = make_volume("disk0-locked");
    disk0_locked.open_error = 5U;

    auto target_raw = make_volume("target-raw", {2U}, {mount_root('E')});
    target_raw.info_error = 1005U;

    const std::vector<Win32VolumeRecord> mixed{virtual_vol, gone_vol, sibling_sd, disk0_locked, target_raw};

    // Target disk has 1 active partition and 1 accounted volume -> unrelated Disk 0 lock does NOT false-block.
    const auto accounted = classify_win32_strict_volumes(2U, {true, true, 1U}, mixed, {}, true);
    CHECK(accounted.complete);
    CHECK(accounted.mounted.empty());
    CHECK(accounted.raw_volumes.size() == 1U);

    // If target layout query failed or had more partitions than accounted volumes -> fail closed.
    const auto layout_failed = classify_win32_strict_volumes(2U, {false, true, 1U}, mixed, {}, true);
    CHECK(!layout_failed.complete);
    const auto unaccounted_part = classify_win32_strict_volumes(2U, {true, true, 2U}, mixed, {}, true);
    CHECK(!unaccounted_part.complete);

    // Removable disk with 0 accounted volumes + inaccessible harddisk volume could be a hidden superfloppy -> fail
    // closed.
    const auto removable_unaccounted = classify_win32_strict_volumes(2U, {true, true, 0U}, {disk0_locked}, {}, true);
    CHECK(!removable_unaccounted.complete);

    // Non-removable disk with 0 partitions and 0 accounted volumes + unrelated Disk 0 lock -> all target partitions
    // accounted.
    const auto fixed_zero = classify_win32_strict_volumes(2U, {true, false, 0U}, {disk0_locked}, {}, true);
    CHECK(fixed_zero.complete);
}

void failure_modes_and_retained_owned_locks() {
    const Win32DiskLayoutSummary layout{true, true, 0U};
    // Incomplete volume enumeration always fails closed.
    CHECK(!classify_win32_strict_volumes(2U, layout, {}, {}, false).complete);

    // ERROR_NOT_READY on a volume mapped to our present target disk (e.g. automount disabled) fails closed.
    auto not_ready_rec = make_volume("automount-off", {2U});
    not_ready_rec.info_error = 21U;
    const auto not_ready = classify_win32_strict_volumes(2U, layout, {not_ready_rec}, {}, true);
    CHECK(!not_ready.complete);
    CHECK(!not_ready.notices.empty());

    // Retained claim: owned locked RAW GUID is skipped cleanly without needing info_ok.
    const auto owned_rec = make_volume("owned-raw", {2U});
    const std::set<std::string> owned_set{owned_rec.canonical_guid};
    const auto retained_ok = classify_win32_strict_volumes(2U, layout, {owned_rec}, owned_set, true);
    CHECK(retained_ok.complete);
    CHECK(retained_ok.mounted.empty());
    CHECK(retained_ok.raw_volumes.empty());

    // Owned locked RAW GUID disappeared -> fail closed.
    const auto retained_missing = classify_win32_strict_volumes(2U, layout, {}, owned_set, true);
    CHECK(!retained_missing.complete);

    // Late-appearing new OS or RAW volume alongside owned GUID is caught.
    auto late_os_rec = make_volume("late-vol", {2U}, {mount_root('J')});
    late_os_rec.info_ok = true;
    late_os_rec.filesystem = "FAT32";
    const auto late_os = classify_win32_strict_volumes(2U, layout, {owned_rec, late_os_rec}, owned_set, true);
    CHECK(late_os.complete);
    CHECK(late_os.mounted.size() == 1U);

    auto late_raw_rec = make_volume("late-vol", {2U});
    late_raw_rec.info_error = 1005U;
    const auto late_raw = classify_win32_strict_volumes(2U, layout, {owned_rec, late_raw_rec}, owned_set, true);
    CHECK(late_raw.complete);
    CHECK(late_raw.raw_volumes.size() == 1U);
}

void raw_volume_info_and_transient_lock_error_helpers() {
    CHECK(is_win32_raw_volume_info(true, 0U, "RAW"));
    CHECK(is_win32_raw_volume_info(true, 0U, "raw"));
    CHECK(is_win32_raw_volume_info(false, 1005U, ""));
    CHECK(!is_win32_raw_volume_info(true, 0U, "NTFS"));
    CHECK(!is_win32_raw_volume_info(true, 0U, "FAT32"));
    CHECK(!is_win32_raw_volume_info(false, 87U, ""));
    CHECK(!is_win32_raw_volume_info(false, 32U, ""));
    CHECK(!is_win32_raw_volume_info(false, 0x80310000U, ""));

    CHECK(is_win32_transient_lock_error(5U));
    CHECK(is_win32_transient_lock_error(32U));
    CHECK(is_win32_transient_lock_error(33U));
    CHECK(is_win32_transient_lock_error(170U));
    CHECK(!is_win32_transient_lock_error(1U));
    CHECK(!is_win32_transient_lock_error(87U));
    CHECK(!is_win32_transient_lock_error(50U));
}

} // namespace

int main() {
    guid_and_dos_target_helpers();
    raw_volume_info_and_transient_lock_error_helpers();
    blank_and_raw_sfs_cards_are_eligible();
    lettered_unlettered_and_bitlocker_os_volumes_are_blocked();
    unrelated_volumes_empty_slots_and_layout_cross_check();
    failure_modes_and_retained_owned_locks();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
