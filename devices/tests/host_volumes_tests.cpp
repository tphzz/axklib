#include "host_volumes_common.hpp"
#include "test_util.hpp"

#if defined(__linux__)
#include "linux_host_volumes.hpp"
#endif

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace rawdisk;
using namespace rawdisk::detail;

namespace {

void filesystem_normalization_distinguishes_fat_variants() {
    CHECK(normalize_host_filesystem("vfat", "FAT32") == "FAT32");
    CHECK(normalize_host_filesystem("vfat", "FAT16") == "FAT16");
    CHECK(normalize_host_filesystem("vfat", "FAT12") == "FAT12");
    CHECK(normalize_host_filesystem("msdos", "DOS_FAT_32") == "FAT32");
    CHECK(normalize_host_filesystem("msdos", "DOS_FAT_16") == "FAT16");
    CHECK(normalize_host_filesystem("exfat") == "exFAT");
    CHECK(normalize_host_filesystem("ntfs3") == "NTFS");
    CHECK(normalize_host_filesystem("apfs") == "APFS");
    CHECK(normalize_host_filesystem("hfsplus") == "HFS+");
    CHECK(normalize_host_filesystem("ext4") == "ext4");
}

void win32_usb_serial_extraction_filters_synthetic_ids() {
    CHECK(extract_win32_usb_serial(R"(USB\VID_05E3&PID_0748\000000001210)") == "000000001210");
    CHECK(extract_win32_usb_serial(R"(USB\VID_090C&PID_1000\AA00000000000489)") == "AA00000000000489");
    CHECK(extract_win32_usb_serial(R"(USB\VID_05E3&PID_0748\6&1a2b3c4&0&2)").empty());
    CHECK(extract_win32_usb_serial(R"(PCI\VEN_8086&DEV_1234\1234)").empty());
    CHECK(extract_win32_usb_serial("").empty());
}

void win32_volume_classification_excludes_raw_and_keeps_protected_drives() {
    const auto dev_drive = [](char letter) { return std::string{"\\\\.\\"} + letter + ':'; };
    const auto mount_root = [](char letter) { return std::string{letter} + ":\\"; };
    const auto volume_guid = [](std::string_view tag) {
        return std::string{"\\\\?\\Volume{"} + std::string{tag} + "}";
    };

    // Raw Yamaha SFS CF/SD card with an OS-assigned drive letter returning ERROR_UNRECOGNIZED_VOLUME (1005)
    CHECK(!classify_win32_host_volume(dev_drive('E'), mount_root('E'), false, 1005U, "", "").has_value());
    // Raw drive letter reporting "RAW"
    CHECK(!classify_win32_host_volume(dev_drive('E'), mount_root('E'), true, 0U, "RAW", "").has_value());
    // Unlettered RAW volume
    CHECK(!classify_win32_host_volume(volume_guid("abc"), "", true, 0U, "RAW", "").has_value());
    // Empty card reader / not ready
    CHECK(!classify_win32_host_volume(dev_drive('F'), mount_root('F'), false, 21U, "", "").has_value());
    // BitLocker-locked drive letter must stay classified as mounted BitLocker
    const auto bitlocker = classify_win32_host_volume(dev_drive('G'), mount_root('G'), false, 0x80310000U, "", "");
    CHECK(bitlocker.has_value());
    if (bitlocker) {
        CHECK(bitlocker->mounted);
        CHECK(bitlocker->filesystem == "BitLocker");
        CHECK(bitlocker->mount_point == mount_root('G'));
    }
    // Access-denied mounted drive fails safe as mounted
    const auto denied = classify_win32_host_volume(dev_drive('H'), mount_root('H'), false, 5U, "", "");
    CHECK(denied.has_value());
    if (denied)
        CHECK(denied->mounted);
    // Genuine mounted exFAT and FAT16 drives
    const auto exfat = classify_win32_host_volume(dev_drive('I'), mount_root('I'), true, 0U, "exFAT", "BACKUP");
    CHECK(exfat.has_value());
    if (exfat) {
        CHECK(exfat->mounted);
        CHECK(exfat->filesystem == "exFAT");
        CHECK(exfat->label == "BACKUP");
    }
    // Unlettered NTFS partition
    const auto unlettered = classify_win32_host_volume(volume_guid("xyz"), "", true, 0U, "NTFS", "DATA");
    CHECK(unlettered.has_value());
    if (unlettered) {
        CHECK(!unlettered->mounted);
        CHECK(unlettered->filesystem == "NTFS");
    }
}

void volume_sorting_and_deduplication_is_deterministic() {
    std::vector<HostVolumeSummary> list{
        {"/dev/sdb2", {}, "exFAT", "CARD", false},
        {"/dev/sdb1", "/media/USB", "FAT32", "USB", true},
        {"/dev/sdb1", "/media/USB", "FAT32", "USB", true},
    };
    sort_and_dedupe_host_volumes(list);
    CHECK(list.size() == 2U);
    CHECK(list[0].mounted);
    CHECK(list[0].mount_point == "/media/USB");
    CHECK(!list[1].mounted);
    CHECK(list[1].filesystem == "exFAT");
}

#if defined(__linux__)
void linux_parsers_and_attachment() {
    std::istringstream mountinfo("42 29 8:17 / /media/user/USB\\040BACKUP rw,nosuid - exfat /dev/sdb1 rw\n"
                                 "43 29 8:33 / /media/work rw - ntfs3 /dev/sdc1 rw\n"
                                 "44 29 0:55 / /media/btrfs rw - btrfs /dev/sdd1 rw\n");
    const auto mounts = parse_linux_mountinfo(mountinfo);
    CHECK(mounts.size() == 3U);
    CHECK(mounts.at("8:17").front().mount_point == "/media/user/USB BACKUP");
    CHECK(mounts.at("8:17").front().filesystem == "exFAT");
    CHECK(mounts.at("8:33").front().filesystem == "NTFS");

    std::istringstream udev(R"(E:ID_FS_TYPE=vfat
E:ID_FS_VERSION=FAT32
E:ID_FS_LABEL_ENC=MY\x20CARD
)");
    const auto udev_info = parse_linux_udev_data(udev);
    CHECK(udev_info.filesystem == "FAT32");
    CHECK(udev_info.label == "MY CARD");

    std::istringstream swaps("Filename\tType\tSize\tUsed\tPriority\n/dev/sdc2 partition 1024 0 -2\n");
    const auto swap_list = parse_linux_swaps(swaps);
    CHECK(swap_list.size() == 1U);
    CHECK(swap_list.front() == "/dev/sdc2");

    // Synthetic sysfs + udev + mountinfo + udisks2 merge test
    const auto root = std::filesystem::temp_directory_path() / "rawdisk_host_volumes_test";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / "sys/block/sdb/sdb1");
    std::filesystem::create_directories(root / "sys/block/sdc/sdc1");
    std::filesystem::create_directories(root / "sys/block/sdc/sdc2");
    std::filesystem::create_directories(root / "sys/block/sdd/sdd1");
    std::filesystem::create_directories(root / "udev");
    {
        std::ofstream(root / "sys/block/sdb/dev") << "8:16\n";
        std::ofstream(root / "sys/block/sdb/sdb1/partition") << "1\n";
        std::ofstream(root / "sys/block/sdb/sdb1/dev") << "8:17\n";
        std::ofstream(root / "sys/block/sdc/dev") << "8:32\n";
        std::ofstream(root / "sys/block/sdc/sdc1/partition") << "1\n";
        std::ofstream(root / "sys/block/sdc/sdc1/dev") << "8:33\n";
        std::ofstream(root / "sys/block/sdc/sdc2/partition") << "2\n";
        std::ofstream(root / "sys/block/sdc/sdc2/dev") << "8:34\n";
        std::ofstream(root / "sys/block/sdd/dev") << "8:48\n";
        std::ofstream(root / "sys/block/sdd/sdd1/partition") << "1\n";
        std::ofstream(root / "sys/block/sdd/sdd1/dev") << "8:49\n";
        std::ofstream(root / "udev/b8:17") << R"(E:ID_FS_TYPE=exfat
E:ID_FS_LABEL_ENC=USB\x20BACKUP
)";
        std::ofstream(root / "udev/b8:34") << "E:ID_FS_TYPE=swap\n";
    }

    std::map<std::string, LinuxUdisksVolume> udisks;
    udisks["8:33"] = {"/dev/sdc1", "NTFS", "WORK_SSD", {"/media/work"}};

    std::vector<DeviceInfo> devices;
    DeviceInfo flash;
    flash.path = "/dev/sdb";
    flash.model = "Flash";
    flash.size_bytes = 4096;
    flash.sector_size = 512;
    devices.push_back(std::move(flash));
    DeviceInfo ssd;
    ssd.path = "/dev/sdc";
    ssd.model = "SSD";
    ssd.size_bytes = 4096;
    ssd.sector_size = 512;
    devices.push_back(std::move(ssd));
    DeviceInfo btrfs_disk;
    btrfs_disk.path = "/dev/sdd";
    btrfs_disk.model = "Btrfs";
    btrfs_disk.size_bytes = 4096;
    btrfs_disk.sector_size = 512;
    devices.push_back(std::move(btrfs_disk));

    linux_attach_host_volumes_from_sources(devices, root / "sys", udisks, mounts, root / "udev", swap_list);
    CHECK(devices[0].host_volumes.size() == 1U);
    CHECK(devices[0].host_volumes[0].mounted);
    CHECK(devices[0].host_volumes[0].mount_point == "/media/user/USB BACKUP");
    CHECK(devices[0].host_volumes[0].filesystem == "exFAT");
    CHECK(devices[0].host_volumes[0].label == "USB BACKUP");

    CHECK(devices[1].host_volumes.size() == 2U);
    CHECK(devices[1].host_volumes[0].mount_point == "/media/work");
    CHECK(devices[1].host_volumes[0].filesystem == "NTFS");
    CHECK(devices[1].host_volumes[0].label == "WORK_SSD");
    CHECK(devices[1].host_volumes[1].filesystem == "swap");
    CHECK(devices[1].host_volumes[1].mounted);

    // Btrfs mount with anonymous 0:55 st_dev matches by /dev/sdd1 device path
    CHECK(devices[2].host_volumes.size() == 1U);
    CHECK(devices[2].host_volumes[0].mounted);
    CHECK(devices[2].host_volumes[0].mount_point == "/media/btrfs");
    CHECK(devices[2].host_volumes[0].filesystem == "btrfs");

    std::filesystem::remove_all(root, ec);
}
#endif

} // namespace

int main() {
    filesystem_normalization_distinguishes_fat_variants();
    win32_usb_serial_extraction_filters_synthetic_ids();
    win32_volume_classification_excludes_raw_and_keeps_protected_drives();
    volume_sorting_and_deduplication_is_deterministic();
#if defined(__linux__)
    linux_parsers_and_attachment();
#endif
    return finish_tests();
}
