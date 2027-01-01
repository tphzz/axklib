#include "device_format_test_support.hpp"

#include "axklib/catalog.hpp"
#include "axklib/package_archive.hpp"
#include "axklib/sfs.hpp"
#include "axklib/writer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace device_format_test {
using DeviceFormat = Fixture;

TEST_F(DeviceFormat, SelectionAndReviewAreReadOnlyAndUnknownNeverMeansBlank) {
    const auto plan = review();
    ASSERT_TRUE(plan) << plan.error().message;
    EXPECT_FALSE(plan->at("inspection").at("warnings").empty());
    EXPECT_TRUE(plan->at("inspection").at("blockedReasons").empty());
    EXPECT_EQ(provider->disk->writes, 0U);
    EXPECT_EQ(provider->disk->initialization_authorizations, 0U);
    EXPECT_EQ(provider->disk->ordinary_authorizations, 0U);
}

TEST_F(DeviceFormat, ConsentIsOwnerBoundExactSingleUseAndReservedBeforeExecution) {
    const auto plan = review();
    ASSERT_TRUE(plan);
    auto input = consent(*plan);
    input["confirmationText"] = "ERASE some other disk";
    EXPECT_FALSE(formats->admit(input, context));
    input = consent(*plan);
    auto foreign = context;
    foreign.owner_id = "foreign";
    EXPECT_FALSE(formats->admit(input, foreign));
    auto admitted = formats->admit(input, context);
    ASSERT_TRUE(admitted) << admitted.error().message;
    EXPECT_FALSE(formats->admit(input, context));
    EXPECT_FALSE(devices->close(session.session_id, context.owner_id));
    EXPECT_FALSE(devices->open_source(session.session_id, "disk", context.owner_id));
    const auto retained = devices->operations(context.owner_id);
    ASSERT_TRUE(retained);
    ASSERT_EQ(retained->size(), 1U);
    EXPECT_EQ(retained->front().kind, "format");
    EXPECT_EQ(retained->front().state, "no_write");
    admitted->reset();
    EXPECT_FALSE(formats->execute(input, context));
    EXPECT_EQ(provider->disk->writes, 0U);
    EXPECT_TRUE(devices->close(session.session_id, context.owner_id));
}

TEST_F(DeviceFormat, FormatsStrictEmptySfsAndNeverWritesTheUntouchedSuffix) {
    const auto plan = review();
    ASSERT_TRUE(plan);
    const auto input = consent(*plan);
    auto admitted = formats->admit(input, context);
    ASSERT_TRUE(admitted);
    const auto formatted = formats->execute(input, context);
    ASSERT_TRUE(formatted) << formatted.error().code << ": " << formatted.error().message;
    EXPECT_EQ(provider->disk->ordinary_authorizations, 0U);
    EXPECT_EQ(provider->disk->initialization_authorizations, 1U);
    EXPECT_GT(provider->disk->writes, 0U);
    const auto image = axk::open_image(provider->transport, {});
    ASSERT_TRUE(image) << image.error().message;
    ASSERT_EQ(image->partitions().size(), 1U);
    EXPECT_TRUE(image->backup_superblock_matches());
    const auto catalog = axk::build_object_catalog(*image);
    ASSERT_TRUE(catalog);
    EXPECT_TRUE(catalog->objects.empty());
    std::array<std::byte, 512U> suffix{};
    ASSERT_TRUE(provider->transport->read_exact_at(provider->disk->size - 512U, suffix));
    EXPECT_TRUE(std::ranges::all_of(suffix, [](auto value) { return value == std::byte{0x42}; }));
    admitted->reset();
    const auto opened = devices->open_source(session.session_id, "disk", context.owner_id);
    ASSERT_TRUE(opened) << opened.error().message;
}

TEST_F(DeviceFormat, MountedIncompleteAndUnsupportedCarrierStatesCannotProducePlans) {
    for (const auto kind : {0, 1, 2}) {
        provider->disk->safety.mounted.clear();
        provider->disk->safety.complete = kind != 1;
        provider->disk->safety.non_dismounting_claim_supported = kind != 2;
        if (kind == 0)
            provider->disk->safety.mounted.push_back({"partition", "/mounted", "FAT32", "CARD"});
        const auto inspected = inspect();
        ASSERT_TRUE(inspected);
        EXPECT_FALSE(inspected->at("blockedReasons").empty());
        EXPECT_FALSE(formats->plan({{"sessionId", session.session_id},
                                    {"inspectionToken", inspected->at("inspectionToken")},
                                    {"partitionCount", 1}},
                                   context));
    }
    EXPECT_EQ(provider->disk->initialization_authorizations, 0U);
    EXPECT_EQ(provider->disk->writes, 0U);
}

TEST_F(DeviceFormat, ReviewRefreshesNativeSafetyBeforePresentingDestructiveConsent) {
    const auto inspected = inspect();
    ASSERT_TRUE(inspected);
    provider->disk->safety.mounted.push_back({"partition", "/late", "FAT32", "CARD"});
    const auto planned = formats->plan({{"sessionId", session.session_id},
                                        {"inspectionToken", inspected->at("inspectionToken")},
                                        {"partitionCount", 1}},
                                       context);
    EXPECT_FALSE(planned);
    EXPECT_EQ(provider->disk->initialization_authorizations, 0U);
    EXPECT_EQ(provider->disk->writes, 0U);
}

TEST_F(DeviceFormat, ExpiryAndCancellationAfterAuthorizationNeverWrite) {
    for (const auto expire : {false, true}) {
        connect();
        axk::CancellationSource cancellation;
        context.cancellation = cancellation.token();
        const auto plan = review();
        ASSERT_TRUE(plan);
        const auto input = consent(*plan);
        auto admitted = formats->admit(input, context);
        ASSERT_TRUE(admitted);
        provider->disk->on_authorize = [&] {
            if (expire)
                now += std::chrono::minutes{16};
            else
                cancellation.cancel();
        };
        const auto formatted = formats->execute(input, context);
        ASSERT_FALSE(formatted);
        EXPECT_EQ(provider->disk->writes, 0U);
        admitted->reset();
        provider->disk->on_authorize = {};
        context.mutation_id += "-next";
    }
}

TEST_F(DeviceFormat, ChangedReviewedBytesAndNewMountsRefuseAllWrites) {
    const auto plan = review();
    ASSERT_TRUE(plan);
    const auto input = consent(*plan);
    auto admitted = formats->admit(input, context);
    ASSERT_TRUE(admitted);
    const std::array changed{std::byte{0x11}};
    provider->disk->put(0U, changed);
    EXPECT_FALSE(formats->execute(input, context));
    EXPECT_EQ(provider->disk->writes, 0U);
    admitted->reset();
    connect();
    context.mutation_id += "-next";
    const auto second = review();
    ASSERT_TRUE(second);
    const auto second_input = consent(*second);
    auto second_admitted = formats->admit(second_input, context);
    ASSERT_TRUE(second_admitted);
    provider->disk->on_authorize = [&] {
        provider->disk->safety.mounted.push_back({"partition", "/late", "FAT32", {}});
    };
    EXPECT_FALSE(formats->execute(second_input, context));
    EXPECT_EQ(provider->disk->writes, 0U);
}

TEST_F(DeviceFormat, FailedWritesRestoreOriginalBytesWithoutOrdinaryAuthorization) {
    const auto plan = review();
    ASSERT_TRUE(plan);
    const auto input = consent(*plan);
    auto admitted = formats->admit(input, context);
    ASSERT_TRUE(admitted);
    provider->disk->fail_at = 1U;
    EXPECT_FALSE(formats->execute(input, context));
    std::vector<std::byte> restored(2U * 1024U * 1024U);
    ASSERT_TRUE(provider->transport->read_exact_at(0U, restored));
    EXPECT_TRUE(std::ranges::all_of(restored, [](auto value) { return value == std::byte{0x42}; }));
    const auto operations = devices->operations(context.owner_id);
    ASSERT_TRUE(operations);
    ASSERT_EQ(operations->size(), 1U);
    EXPECT_EQ(operations->front().state, "rolled_back");
    EXPECT_EQ(provider->disk->ordinary_authorizations, 0U);
}

TEST_F(DeviceFormat, FailedRestorationRequiresFreshTypedRecoveryAndUsesJournalExtent) {
    const auto plan = review();
    ASSERT_TRUE(plan);
    const auto input = consent(*plan);
    auto admitted = formats->admit(input, context);
    ASSERT_TRUE(admitted);
    provider->disk->fail_at = 1U;
    provider->disk->fail_restore = true;
    const auto failed = formats->execute(input, context);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().code, "device_recovery_required");
    admitted->reset();
    provider->disk->fail_at = 0U;
    provider->disk->fail_restore = false;
    connect();
    EXPECT_FALSE(devices->recover(context.mutation_id, session.session_id, "disk", context.owner_id, true));
    EXPECT_FALSE(devices->recover(context.mutation_id, session.session_id, "disk", context.owner_id, true,
                                  "RESTORE wrong", true));
    const auto recovered = devices->recover(context.mutation_id, session.session_id, "disk", context.owner_id, true,
                                            "RESTORE /dev/synthetic", true);
    ASSERT_TRUE(recovered) << recovered.error().code << ": " << recovered.error().message;
    std::vector<std::byte> restored(2U * 1024U * 1024U);
    ASSERT_TRUE(provider->transport->read_exact_at(0U, restored));
    EXPECT_TRUE(std::ranges::all_of(restored, [](auto value) { return value == std::byte{0x42}; }));
    EXPECT_EQ(provider->disk->ordinary_authorizations, 0U);
}

TEST_F(DeviceFormat, QueuedOwnershipFencesAnotherOwnerConnectingThroughAnAlias) {
    const auto plan = review();
    ASSERT_TRUE(plan);
    auto admitted = formats->admit(consent(*plan), context);
    ASSERT_TRUE(admitted);
    auto other = context;
    other.owner_id = "another-owner";
    provider->carrier = "layout-alias";
    ASSERT_TRUE(devices->list(other.owner_id));
    const auto alias = devices->connect("candidate", other.owner_id, "raw");
    ASSERT_TRUE(alias);
    const auto inspected = formats->inspect({{"sessionId", alias->session_id}, {"targetId", "disk"}}, other);
    ASSERT_TRUE(inspected);
    EXPECT_FALSE(inspected->at("blockedReasons").empty());
    EXPECT_EQ(provider->disk->writes, 0U);
}

TEST_F(DeviceFormat, ResolvingAnUnknownRequestCannotOverflowTheGlobalLedger) {
    const auto operations = directory / "operations";
    for (std::size_t index = 0U; index < 4096U; ++index) {
        const auto retained = operations / std::to_string(index);
        ASSERT_TRUE(std::filesystem::create_directory(retained));
        std::ofstream record{retained / "operation.json"};
        record << Json{{"owner", "first-owner"}, {"operationId", std::to_string(index)},
                       {"kind", "unstarted"},    {"state", "no_write"},
                       {"fenced", true},         {"model", ""},
                       {"serial", ""},           {"targetLabel", "Unstarted request"},
                       {"targetSize", 0U},       {"identity", ""}};
        ASSERT_TRUE(record.good());
    }
    const auto resolved = devices->resolve("unknown-request", "another-owner");
    EXPECT_FALSE(resolved);
    if (!resolved)
        EXPECT_EQ(resolved.error().code, "device_operation_capacity");
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator{operations}, std::filesystem::directory_iterator{}),
              std::ptrdiff_t{4096});
    EXPECT_EQ(provider->disk->writes, 0U);
}

namespace {
void put_le32(std::vector<std::byte> &data, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4U; ++i)
        data[offset + i] = static_cast<std::byte>(value >> (i * 8U));
}

void put_ascii(std::vector<std::byte> &data, std::size_t offset, std::string_view value) {
    for (std::size_t i = 0; i < value.size(); ++i)
        data[offset + i] = static_cast<std::byte>(value[i]);
}

void write_valid_gpt(Disk &disk, bool with_partition = true) {
    disk.changes.clear();
    const auto sectors = static_cast<std::uint32_t>(disk.size / 512U);
    std::vector<std::byte> entries(512U, std::byte{});
    if (with_partition) {
        entries[0] = std::byte{1};
        put_le32(entries, 32U, 34U);
        put_le32(entries, 40U, 100U);
    }
    disk.put(2U * 512U, entries);
    disk.put(static_cast<std::uint64_t>(sectors - 2U) * 512U, entries);
    const auto entries_crc = axk::package_internal::crc32(entries);
    for (const auto sector : {1U, sectors - 1U}) {
        std::vector<std::byte> hdr(512U, std::byte{});
        put_ascii(hdr, 0U, "EFI PART");
        put_le32(hdr, 8U, 0x00010000U);
        put_le32(hdr, 12U, 92U);
        put_le32(hdr, 24U, sector);
        put_le32(hdr, 32U, sector == 1U ? sectors - 1U : 1U);
        put_le32(hdr, 40U, 3U);
        put_le32(hdr, 48U, sectors - 3U);
        put_le32(hdr, 72U, sector == 1U ? 2U : sectors - 2U);
        put_le32(hdr, 80U, 4U);
        put_le32(hdr, 84U, 128U);
        put_le32(hdr, 88U, entries_crc);
        put_le32(hdr, 16U, axk::package_internal::crc32(std::span{hdr}.first(92U)));
        disk.put(static_cast<std::uint64_t>(sector) * 512U, hdr);
    }
}

bool any_reason_contains(const Json &reasons, std::string_view needle) {
    for (const auto &entry : reasons) {
        if (entry.get<std::string>().find(needle) != std::string::npos)
            return true;
    }
    return false;
}
} // namespace

TEST_F(DeviceFormat, GptPartitionTablesAreBlockedOnAllPlatformsWithSafeGuidance) {
    write_valid_gpt(*provider->disk);

    for (const bool windows_policy : {false, true}) {
        provider->refuses_os_filesystems = windows_policy;
        provider->custom_targets.clear();
        connect();
        const auto inspected = inspect();
        ASSERT_TRUE(inspected) << inspected.error().message;
        const auto &reasons = inspected->at("blockedReasons");
        EXPECT_FALSE(reasons.empty());
        EXPECT_TRUE(any_reason_contains(reasons, "GPT partition table"));
        if (windows_policy)
            EXPECT_TRUE(any_reason_contains(reasons, "diskpart"));
        else
            EXPECT_TRUE(any_reason_contains(reasons, "primary and backup GPT"));
        EXPECT_FALSE(formats->plan({{"sessionId", session.session_id},
                                    {"inspectionToken", inspected->at("inspectionToken")},
                                    {"partitionCount", 1}},
                                   context));

        // SCSI2SD target slice must never advise diskpart or Disk Management.
        provider->custom_targets = {{"1", "SCSI 1", 1024U * 1024U, 1024U * 1024U, 512U, false, {}}};
        connect();
        const auto slice_inspected = formats->inspect({{"sessionId", session.session_id}, {"targetId", "1"}}, context);
        ASSERT_TRUE(slice_inspected) << slice_inspected.error().message;
        const auto &slice_reasons = slice_inspected->at("blockedReasons");
        EXPECT_FALSE(slice_reasons.empty());
        EXPECT_TRUE(any_reason_contains(slice_reasons, "GPT partition table"));
        EXPECT_FALSE(any_reason_contains(slice_reasons, "diskpart"));
        EXPECT_FALSE(any_reason_contains(slice_reasons, "Disk Management"));
    }

    // Empty 0-partition GPT (after Disk Management "Delete Volume") and orphaned Backup GPT must both emit GPT
    // guidance.
    for (const bool orphaned_backup_only : {false, true}) {
        write_valid_gpt(*provider->disk, false);
        if (orphaned_backup_only)
            provider->disk->put(512U, std::vector<std::byte>(512U, std::byte{}));
        provider->refuses_os_filesystems = true;
        provider->custom_targets.clear();
        connect();
        const auto inspected = inspect();
        ASSERT_TRUE(inspected) << inspected.error().message;
        EXPECT_TRUE(any_reason_contains(inspected->at("blockedReasons"), "GPT partition table"));
        EXPECT_TRUE(any_reason_contains(inspected->at("blockedReasons"), "diskpart"));
    }
    EXPECT_EQ(provider->disk->writes, 0U);
}

TEST_F(DeviceFormat, WindowsPolicyBlocksOsFilesystemsAndActiveMbrAndAllowsBlankDeletedMbrAndSfs) {
    provider->refuses_os_filesystems = true;

    struct SignatureCase {
        std::size_t offset;
        std::string_view magic;
        std::string_view label;
    };
    for (const auto &sc : std::array<SignatureCase, 10>{{{3U, "NTFS    ", "NTFS"},
                                                         {3U, "EXFAT   ", "exFAT"},
                                                         {82U, "FAT32   ", "FAT32"},
                                                         {54U, "FAT16   ", "FAT16"},
                                                         {54U, "FAT12   ", "FAT12"},
                                                         {3U, "-FVE-FS-", "BitLocker"},
                                                         {0U, "LUKS\xba\xbe", "LUKS"},
                                                         {32U, "NXSB", "APFS"},
                                                         {1024U, "H+", "HFS+"},
                                                         {1080U, "\x53\xef", "ext-family"}}}) {
        provider->disk->changes.clear();
        std::vector<std::byte> head(4096U, std::byte{});
        put_ascii(head, sc.offset, sc.magic);
        provider->disk->put(0U, head);
        connect();
        const auto inspected = inspect();
        ASSERT_TRUE(inspected) << sc.label;
        const auto &reasons = inspected->at("blockedReasons");
        EXPECT_FALSE(reasons.empty()) << sc.label;
        EXPECT_TRUE(any_reason_contains(reasons, sc.label)) << sc.label;
    }

    // Active MBR partition with an unrecognized OS filesystem (e.g. Linux/ReFS/VeraCrypt) must be blocked.
    provider->disk->changes.clear();
    std::vector<std::byte> mbr_active(512U, std::byte{});
    mbr_active[510] = std::byte{0x55};
    mbr_active[511] = std::byte{0xaa};
    mbr_active[0x1c2] = std::byte{0x83};
    put_le32(mbr_active, 0x1c6, 1024U);
    put_le32(mbr_active, 0x1ca, 1024U);
    provider->disk->put(0U, mbr_active);
    connect();
    const auto mbr_inspected = inspect();
    ASSERT_TRUE(mbr_inspected);
    EXPECT_TRUE(any_reason_contains(mbr_inspected->at("blockedReasons"), "MBR partition table"));

    // Empty post-"Delete Volume" MBR (0x55 0xAA present, all four partition slots zeroed) must be allowed.
    provider->disk->changes.clear();
    std::vector<std::byte> mbr_deleted(512U, std::byte{});
    mbr_deleted[510] = std::byte{0x55};
    mbr_deleted[511] = std::byte{0xaa};
    provider->disk->put(0U, mbr_deleted);
    connect();
    const auto deleted_mbr = review();
    ASSERT_TRUE(deleted_mbr) << deleted_mbr.error().message;
    EXPECT_TRUE(deleted_mbr->at("inspection").at("blockedReasons").empty());

    // Formatting into Yamaha SFS succeeds, and the resulting Yamaha SFS card can be inspected & reformatted.
    const auto input = consent(*deleted_mbr);
    auto admitted = formats->admit(input, context);
    ASSERT_TRUE(admitted) << admitted.error().message;
    const auto formatted = formats->execute(input, context);
    ASSERT_TRUE(formatted) << formatted.error().message;
    admitted->reset();

    connect();
    const auto sfs_reformat = review();
    ASSERT_TRUE(sfs_reformat) << sfs_reformat.error().message;
    EXPECT_TRUE(sfs_reformat->at("inspection").at("blockedReasons").empty());

    // Non-zero SCSI2SD slice: FAT16 inside slice is permitted while NTFS inside slice is blocked with slice-safe copy.
    provider->disk->changes.clear();
    provider->disk->put(0U, std::vector<std::byte>(4096U, std::byte{}));
    std::vector<std::byte> fat16_slice(4096U, std::byte{});
    put_ascii(fat16_slice, 54U, "FAT16   ");
    provider->disk->put(1024U * 1024U, fat16_slice);
    provider->custom_targets = {{"1", "SCSI 1", 1024U * 1024U, 1024U * 1024U, 512U, false, {}}};
    connect();
    const auto slice_fat16 = formats->inspect({{"sessionId", session.session_id}, {"targetId", "1"}}, context);
    ASSERT_TRUE(slice_fat16) << slice_fat16.error().message;
    EXPECT_TRUE(slice_fat16->at("blockedReasons").empty());

    std::vector<std::byte> ntfs_slice(4096U, std::byte{});
    put_ascii(ntfs_slice, 3U, "NTFS    ");
    provider->disk->put(1024U * 1024U, ntfs_slice);
    connect();
    const auto slice_ntfs = formats->inspect({{"sessionId", session.session_id}, {"targetId", "1"}}, context);
    ASSERT_TRUE(slice_ntfs) << slice_ntfs.error().message;
    const auto &ntfs_reasons = slice_ntfs->at("blockedReasons");
    EXPECT_TRUE(any_reason_contains(ntfs_reasons, "NTFS"));
    EXPECT_FALSE(any_reason_contains(ntfs_reasons, "diskpart"));
    EXPECT_FALSE(any_reason_contains(ntfs_reasons, "Disk Management"));

    // Carrier-start FAT16 on blank SCSI Target 1 is blocked with carrier-start wording (not blaming the blank slice).
    provider->disk->changes.clear();
    std::vector<std::byte> carrier_fat16(4096U, std::byte{});
    put_ascii(carrier_fat16, 54U, "FAT16   ");
    provider->disk->put(0U, carrier_fat16);
    provider->disk->put(1024U * 1024U, std::vector<std::byte>(4096U, std::byte{}));
    connect();
    const auto slice_carrier_fat16 = formats->inspect({{"sessionId", session.session_id}, {"targetId", "1"}}, context);
    ASSERT_TRUE(slice_carrier_fat16) << slice_carrier_fat16.error().message;
    const auto &carrier_fat_reasons = slice_carrier_fat16->at("blockedReasons");
    EXPECT_TRUE(any_reason_contains(carrier_fat_reasons, "FAT16"));
    EXPECT_TRUE(any_reason_contains(carrier_fat_reasons, "at the start of this carrier"));
    EXPECT_FALSE(any_reason_contains(carrier_fat_reasons, "diskpart"));
    EXPECT_FALSE(any_reason_contains(carrier_fat_reasons, "Disk Management"));
}

TEST_F(DeviceFormat, SameConnectionReformatClearsContentWriteBlockWithoutPoisoningFormat) {
    // Format once, reconnect fresh, then mark the target read-only via content-level SFS inconsistency on the fresh
    // connection. Verify DeviceFormatService is NOT poisoned by content-level write blocks, can reformat on the same
    // connection, and clears the stale write-block state on commit.
    const auto initial_plan = review();
    ASSERT_TRUE(initial_plan) << initial_plan.error().message;
    const auto initial_input = consent(*initial_plan);
    {
        auto admitted = formats->admit(initial_input, context);
        ASSERT_TRUE(admitted) << admitted.error().message;
        const auto formatted = formats->execute(initial_input, context);
        ASSERT_TRUE(formatted) << formatted.error().message;
    }

    connect();
    {
        auto opened = devices->open_source(session.session_id, "disk", context.owner_id);
        ASSERT_TRUE(opened) << opened.error().message;
        ASSERT_TRUE(opened->mark_read_only);
        opened->mark_read_only("Read-only: Partition 0 has SFS allocation bitmap inconsistencies.");
    }

    const auto blocked_status = devices->status(session.session_id, context.owner_id);
    ASSERT_TRUE(blocked_status) << blocked_status.error().message;
    EXPECT_TRUE(blocked_status->targets.front().read_only);
    EXPECT_FALSE(devices->authorize_writes(session.session_id, "disk", context.owner_id, true));

    // Structural target.read_only is untouched, so formatting on the same connection is NOT poisoned.
    auto second_context = context;
    second_context.mutation_id = "format-op-2";
    const auto reformat_plan = review();
    ASSERT_TRUE(reformat_plan) << reformat_plan.error().message;
    EXPECT_TRUE(reformat_plan->at("inspection").at("blockedReasons").empty());
    const auto reformat_input = consent(*reformat_plan);
    {
        auto admitted = formats->admit(reformat_input, second_context);
        ASSERT_TRUE(admitted) << admitted.error().message;
        const auto formatted = formats->execute(reformat_input, second_context);
        ASSERT_TRUE(formatted) << formatted.error().message;
    }

    const auto cleared_status = devices->status(session.session_id, context.owner_id);
    ASSERT_TRUE(cleared_status) << cleared_status.error().message;
    EXPECT_FALSE(cleared_status->targets.front().read_only);
    EXPECT_TRUE(cleared_status->targets.front().notices.empty());
}

TEST_F(DeviceFormat, FormatsScsiSliceContainingShrunkDamagedSfsWithoutTouchingPreviousSlice) {
    const auto valid_slice0 = axk::plan_hds_initialization(1024U * 1024U, 1U);
    ASSERT_TRUE(valid_slice0);
    const auto shrunk_slice1 = axk::plan_hds_initialization(2U * 1024U * 1024U, 2U);
    ASSERT_TRUE(shrunk_slice1);

    provider->disk->changes.clear();
    for (const auto &write : valid_slice0->writes)
        provider->disk->put(write.offset, write.bytes);
    for (const auto &write : shrunk_slice1->writes) {
        if (write.offset + write.bytes.size() <= 1024U * 1024U)
            provider->disk->put(1024U * 1024U + write.offset, write.bytes);
    }
    provider->custom_targets = {{"0", "SCSI 0", 0U, 1024U * 1024U, 512U, false, {}},
                                {"1", "SCSI 1", 1024U * 1024U, 1024U * 1024U, 512U, false, {}}};
    connect();

    const auto inspected = formats->inspect({{"sessionId", session.session_id}, {"targetId", "1"}}, context);
    ASSERT_TRUE(inspected) << inspected.error().message;
    EXPECT_TRUE(inspected->at("complete").get<bool>());
    EXPECT_TRUE(inspected->at("blockedReasons").empty()) << inspected->at("blockedReasons").dump();

    const auto plan = formats->plan({{"sessionId", session.session_id},
                                     {"inspectionToken", inspected->at("inspectionToken")},
                                     {"partitionCount", 1}},
                                    context);
    ASSERT_TRUE(plan) << plan.error().message;
    const auto input = consent(*plan);
    {
        auto admitted = formats->admit(input, context);
        ASSERT_TRUE(admitted) << admitted.error().message;
        const auto formatted = formats->execute(input, context);
        ASSERT_TRUE(formatted) << formatted.error().message;
    }

    // SCSI 1 is now a valid 1 MiB SFS and SCSI 0 remains completely valid and intact.
    const auto slice1_source = devices->open_source(session.session_id, "1", context.owner_id);
    ASSERT_TRUE(slice1_source) << slice1_source.error().message;
    const auto slice1_image = axk::open_image(slice1_source->reader, {});
    ASSERT_TRUE(slice1_image) << slice1_image.error().message;
    EXPECT_EQ(slice1_image->partitions().size(), 1U);
    EXPECT_TRUE(slice1_image->diagnostics().empty());

    const auto slice0_source = devices->open_source(session.session_id, "0", context.owner_id);
    ASSERT_TRUE(slice0_source) << slice0_source.error().message;
    const auto slice0_image = axk::open_image(slice0_source->reader, {});
    ASSERT_TRUE(slice0_image) << slice0_image.error().message;
    EXPECT_EQ(slice0_image->partitions().size(), 1U);
    EXPECT_TRUE(slice0_image->diagnostics().empty());
}
} // namespace device_format_test
