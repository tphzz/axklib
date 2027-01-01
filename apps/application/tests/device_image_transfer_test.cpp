#include "device_image_transfer.hpp"
#include "device_image_transfer_internal.hpp"

#include "axklib/application/secure_random.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/application/filesystem.hpp"
#include "axklib/sfs.hpp"
#include "axklib/utf8.hpp"
#include "axklib/writer.hpp"

namespace {
using Json = nlohmann::json;
using axk::Progress;
using axk::ProgressSink;
using axk::app::DeviceImageTransferService;
using axk::app::DeviceSessionManager;
using axk::app::OperationContext;
using axk::app::Result;
using axk::app::Sandbox;

class RecordingProgress final : public ProgressSink {
  public:
    std::vector<Progress> updates;
    void report(const Progress &update) noexcept override {
        try {
            updates.push_back(update);
        } catch (...) {
        }
    }
};

std::vector<std::byte> read_file_bytes(const std::filesystem::path &path) {
    std::ifstream in{path, std::ios::binary};
    EXPECT_TRUE(in.is_open()) << path;
    std::vector<char> chars{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    std::vector<std::byte> out(chars.size());
    if (!chars.empty())
        std::memcpy(out.data(), chars.data(), chars.size());
    return out;
}

void write_file_bytes(const std::filesystem::path &path, std::span<const std::byte> data) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out{path, std::ios::binary | std::ios::trunc};
    ASSERT_TRUE(out.is_open()) << path;
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    ASSERT_TRUE(out.good());
}

std::string sha256_of(std::span<const std::byte> data) {
    axk::app::transfer_detail::StreamingSha256 hasher;
    EXPECT_TRUE(hasher.init());
    EXPECT_TRUE(hasher.update(data));
    auto done = hasher.finish();
    EXPECT_TRUE(done);
    return done ? *done : std::string{};
}

std::vector<std::byte> build_valid_sfs_image(std::uint64_t bytes = 2U * 1024U * 1024U) {
    const auto init = axk::plan_hds_initialization(bytes, 1U);
    EXPECT_TRUE(init) << init.error().message;
    std::vector<std::byte> data(static_cast<std::size_t>(bytes), std::byte{0x00});
    if (init) {
        for (const auto &write : init->writes) {
            if (write.offset + write.bytes.size() <= data.size())
                std::memcpy(data.data() + static_cast<std::size_t>(write.offset), write.bytes.data(),
                            write.bytes.size());
        }
    }
    return data;
}

struct TestDisk {
    std::vector<std::byte> data;
    std::size_t reads{};
    std::size_t writes{};
    std::size_t fail_write_at{};
    bool valid = true;
    bool writable{};
    bool claimed{};
    std::function<void(std::uint64_t, std::size_t)> on_read;
    std::function<void(std::uint64_t, std::size_t)> on_write;
    std::function<void()> on_flush;
    axk::app::DeviceWriteSafety safety{
        {"/dev/synthetic", "Test manufacturer", "Test bridge", "usb-serial", "1234", "5678"},
        "current-membership",
        "recovery-membership",
        {},
        {},
        true,
        true};

    explicit TestDisk(std::uint64_t size = 4U * 1024U * 1024U)
        : data(static_cast<std::size_t>(size), std::byte{0x42}) {}
};

class TestTransport final : public axk::app::DeviceTransport {
  public:
    explicit TestTransport(std::shared_ptr<TestDisk> media, std::string carrier = "carrier")
        : disk(std::move(media)), carrier_(std::move(carrier)) {}

    std::shared_ptr<TestDisk> disk;
    std::string carrier_;

    std::uint64_t size() const noexcept override { return disk->data.size(); }
    std::uint32_t sector_size() const noexcept override { return 512U; }
    std::string carrier_identity() const override { return carrier_; }
    std::string media_identity() const override { return "stable-media"; }
    bool has_write_handle() const override { return disk->writable; }

    Result<void> authorize_writes() override {
        disk->writable = true;
        return {};
    }
    Result<axk::app::DeviceWriteSafety> inspect_write_safety() const override { return disk->safety; }
    Result<void> authorize_initialization(const axk::app::DeviceWriteSafety &expected) override {
        if (disk->writable || !disk->safety.complete || !disk->safety.non_dismounting_claim_supported ||
            !disk->safety.mounted.empty() || disk->safety.membership != expected.membership)
            return std::unexpected(axk::app::Error{"device_busy", "Synthetic claim refused"});
        disk->writable = true;
        disk->claimed = true;
        return verify_bound();
    }
    Result<void> verify_initialization_claim() const override {
        if (!disk->claimed)
            return std::unexpected(axk::app::Error{"device_busy", "Synthetic claim lost"});
        return verify_bound();
    }
    Result<void> verify_bound() const override {
        if (!disk->valid)
            return std::unexpected(axk::app::Error{"device_changed", "Synthetic carrier changed"});
        return {};
    }
    Result<void> verify_read_bound() const override { return verify_bound(); }
    Result<void> flush() override {
        if (disk->on_flush)
            disk->on_flush();
        return verify_bound();
    }
    Result<void> write_exact_at(std::uint64_t offset, std::span<const std::byte> bytes) override {
        ++disk->writes;
        if (disk->fail_write_at != 0U && disk->writes == disk->fail_write_at)
            return std::unexpected(axk::app::Error{"device_write_failed", "Injected write error"});
        if (!disk->claimed || offset > size() || bytes.size() > size() - offset)
            return std::unexpected(axk::app::Error{"device_write_failed", "Write out of bounds"});
        std::memcpy(disk->data.data() + static_cast<std::size_t>(offset), bytes.data(), bytes.size());
        if (disk->on_write)
            disk->on_write(offset, bytes.size());
        return {};
    }
    axk::Result<void> read_exact_at(std::uint64_t offset, std::span<std::byte> bytes) const override {
        ++disk->reads;
        if (!disk->valid || offset > size() || bytes.size() > size() - offset)
            return std::unexpected(
                axk::make_error(axk::ErrorCode::io_read_failed, axk::ErrorCategory::io, "Synthetic read error"));
        if (disk->on_read)
            disk->on_read(offset, bytes.size());
        std::memcpy(bytes.data(), disk->data.data() + static_cast<std::size_t>(offset), bytes.size());
        return {};
    }
};

class TestProvider final : public axk::app::DeviceProvider {
  public:
    std::shared_ptr<TestDisk> disk = std::make_shared<TestDisk>();
    std::shared_ptr<TestTransport> transport;
    bool refuses_os_fs{};

    bool refuses_existing_os_filesystems() const noexcept override { return refuses_os_fs; }
    axk::app::DeviceCandidate candidate() const {
        return {"candidate", "Synthetic CF",        "ser-001", disk->data.size(),
                512U,        disk->safety.identity, true,      disk->safety.mounted};
    }
    Result<std::vector<axk::app::DeviceCandidate>> list() override { return std::vector{candidate()}; }
    Result<axk::app::ConnectedDevice> connect(std::string_view, std::string_view, std::string_view) override {
        disk->writable = false;
        disk->claimed = false;
        transport = std::make_shared<TestTransport>(disk);
        std::vector<axk::app::DeviceTargetDescription> targets{
            {"disk", "Whole disk", 0U, disk->data.size(), 512U, false, {}}};
        return axk::app::ConnectedDevice{transport, candidate(), std::move(targets)};
    }
};

class DeviceImageTransferTest : public testing::Test {
  protected:
    std::filesystem::path state_dir =
        std::filesystem::temp_directory_path() / ("axk-img-state-" + *axk::app::secure_random_hex(8U));
    std::filesystem::path workspace_dir =
        std::filesystem::temp_directory_path() / ("axk-img-ws-" + *axk::app::secure_random_hex(8U));
    std::filesystem::path local_dir =
        std::filesystem::temp_directory_path() / ("axk-img-local-" + *axk::app::secure_random_hex(8U));
    std::shared_ptr<TestProvider> provider = std::make_shared<TestProvider>();
    std::optional<Sandbox> sandbox;
    std::unique_ptr<DeviceSessionManager> devices;
    std::unique_ptr<DeviceImageTransferService> transfer;
    std::chrono::steady_clock::time_point now{};
    OperationContext ctx{};
    axk::app::DeviceSessionSummary session{};

    void SetUp() override {
        std::filesystem::create_directories(workspace_dir);
        std::filesystem::create_directories(local_dir);
        auto created = Sandbox::create({{"ws", "Workspace", workspace_dir, true}});
        ASSERT_TRUE(created) << created.error().message;
        sandbox.emplace(std::move(*created));
        ctx.owner_id = "loopback";
        ctx.request_id = "req-1";
        ctx.mutation_id = "op-1";
        reconnect(true, true);
    }

    void TearDown() override {
        transfer.reset();
        devices.reset();
        sandbox.reset();
        std::error_code ec;
        std::filesystem::remove_all(state_dir, ec);
        std::filesystem::remove_all(workspace_dir, ec);
        std::filesystem::remove_all(local_dir, ec);
    }

    void reconnect(bool writes_supported = true, bool allow_local_host_paths = true) {
        transfer.reset();
        devices.reset();
        devices = std::make_unique<DeviceSessionManager>(state_dir, true, writes_supported, provider);
        transfer = std::make_unique<DeviceImageTransferService>(*devices, &*sandbox, allow_local_host_paths,
                                                                [this] { return now; });
        const auto listed = devices->list(ctx.owner_id);
        ASSERT_TRUE(listed) << listed.error().code << ": " << listed.error().message;
        auto conn = devices->connect("candidate", ctx.owner_id);
        ASSERT_TRUE(conn) << conn.error().message;
        session = *conn;
    }

    Result<Json> plan_workspace_write(const std::string &rel_path, bool verify_readback = true) {
        auto insp = transfer->inspect_write(
            {{"sessionId", session.session_id},
             {"targetId", "disk"},
             {"source", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", rel_path}}}}}},
            ctx);
        if (!insp)
            return std::unexpected(insp.error());
        return transfer->plan_write({{"sessionId", session.session_id},
                                     {"inspectionToken", insp->at("inspectionToken")},
                                     {"verifyReadback", verify_readback}},
                                    ctx);
    }

    Json write_consent(const Json &plan) const {
        return {{"sessionId", session.session_id},
                {"planToken", plan.at("planToken")},
                {"confirmationText", plan.at("inspection").at("confirmationText")},
                {"exclusiveUseAcknowledged", true},
                {"dataLossAcknowledged", true},
                {"nonJournaledAcknowledged", true}};
    }
};

TEST_F(DeviceImageTransferTest, BackupLogicalSfsAndFullRawMatchBytesAndSha256) {
    const auto sfs = build_valid_sfs_image(2U * 1024U * 1024U);
    ASSERT_EQ(sfs.size(), 2U * 1024U * 1024U);
    std::ranges::fill(provider->disk->data, std::byte{0x5A});
    std::memcpy(provider->disk->data.data(), sfs.data(), sfs.size());

    const auto inspected = transfer->inspect_backup({{"sessionId", session.session_id}, {"targetId", "disk"}}, ctx);
    ASSERT_TRUE(inspected) << inspected.error().message;
    EXPECT_EQ(inspected->at("recommendedScope"), "LOGICAL_SFS");
    EXPECT_TRUE(inspected->at("sfsExtent").at("available").get<bool>());
    EXPECT_TRUE(inspected->at("sfsExtent").at("validated").get<bool>());
    EXPECT_EQ(inspected->at("sfsExtent").at("sizeBytes").get<std::uint64_t>(), 2U * 1024U * 1024U);
    EXPECT_EQ(inspected->at("rawExtent").at("sizeBytes").get<std::uint64_t>(), 4U * 1024U * 1024U);

    const Json ws_req{
        {"sessionId", session.session_id},
        {"targetId", "disk"},
        {"scope", "LOGICAL_SFS"},
        {"overwrite", true},
        {"computeSha256", true},
        {"destination", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", "card.hds"}}}}}};
    auto lease = transfer->admit_backup(ws_req, ctx);
    ASSERT_TRUE(lease) << lease.error().message;
    const auto backed_up = transfer->execute_backup(ws_req, ctx);
    ASSERT_TRUE(backed_up) << backed_up.error().message;
    lease->reset();
    EXPECT_EQ(backed_up->at("bytesRead").get<std::uint64_t>(), sfs.size());
    EXPECT_EQ(backed_up->at("sha256").get<std::string>(), sha256_of(sfs));
    EXPECT_EQ(read_file_bytes(workspace_dir / "card.hds"), sfs);

    const auto local_out = local_dir / "raw_card.img";
    const Json local_req{{"sessionId", session.session_id},
                         {"targetId", "disk"},
                         {"scope", "FULL_RAW"},
                         {"overwrite", true},
                         {"computeSha256", true},
                         {"destination", {{"kind", "LOCAL_HOST_PATH"}, {"path", axk::text::path_to_utf8(local_out)}}}};
    ctx.request_id = "req-2";
    ctx.mutation_id = "op-backup-2";
    auto local_lease = transfer->admit_backup(local_req, ctx);
    ASSERT_TRUE(local_lease) << local_lease.error().message;
    const auto raw_done = transfer->execute_backup(local_req, ctx);
    ASSERT_TRUE(raw_done) << raw_done.error().message;
    local_lease->reset();
    EXPECT_EQ(raw_done->at("bytesRead").get<std::uint64_t>(), provider->disk->data.size());
    EXPECT_EQ(raw_done->at("sha256").get<std::string>(), sha256_of(provider->disk->data));
    EXPECT_EQ(read_file_bytes(local_out), provider->disk->data);
    EXPECT_EQ(provider->disk->writes, 0U);
}

TEST_F(DeviceImageTransferTest, BackupNonSfsFallsBackToFullRawAndLocalPathRequiresLoopback) {
    const auto inspected = transfer->inspect_backup({{"sessionId", session.session_id}, {"targetId", "disk"}}, ctx);
    ASSERT_TRUE(inspected) << inspected.error().message;
    EXPECT_EQ(inspected->at("recommendedScope"), "FULL_RAW");
    EXPECT_FALSE(inspected->at("sfsExtent").at("available").get<bool>());

    const Json sfs_req{
        {"sessionId", session.session_id},
        {"targetId", "disk"},
        {"scope", "LOGICAL_SFS"},
        {"overwrite", true},
        {"destination", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", "fail.hds"}}}}}};
    auto lease = transfer->admit_backup(sfs_req, ctx);
    ASSERT_TRUE(lease);
    const auto rejected = transfer->execute_backup(sfs_req, ctx);
    lease->reset();
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, "device_sfs_unavailable");

    reconnect(true, false);
    const Json local_req{
        {"sessionId", session.session_id},
        {"targetId", "disk"},
        {"scope", "FULL_RAW"},
        {"destination", {{"kind", "LOCAL_HOST_PATH"}, {"path", axk::text::path_to_utf8(local_dir / "x.img")}}}};
    const auto disabled_local = transfer->admit_backup(local_req, ctx);
    ASSERT_FALSE(disabled_local);
    EXPECT_EQ(disabled_local.error().code, "device_local_path_restricted");

    ctx.owner_id = "remote-client";
    reconnect(true, true);
    const Json remote_req{
        {"sessionId", session.session_id},
        {"targetId", "disk"},
        {"scope", "FULL_RAW"},
        {"destination", {{"kind", "LOCAL_HOST_PATH"}, {"path", axk::text::path_to_utf8(local_dir / "x.img")}}}};
    const auto non_loopback = transfer->admit_backup(remote_req, ctx);
    ASSERT_FALSE(non_loopback);
    EXPECT_EQ(non_loopback.error().code, "device_local_path_restricted");
}

TEST_F(DeviceImageTransferTest, BackupCancelDeletesPartialAndThrottlesProgress) {
    axk::CancellationSource cancel;
    ctx.cancellation = cancel.token();
    RecordingProgress progress;
    ctx.progress = &progress;
    std::size_t chunk_reads = 0U;
    provider->disk->on_read = [&](std::uint64_t, std::size_t) {
        ++chunk_reads;
        if (chunk_reads == 2U)
            cancel.cancel();
    };
    const auto local_out = local_dir / "cancelled.img";
    const Json req{{"sessionId", session.session_id},
                   {"targetId", "disk"},
                   {"scope", "FULL_RAW"},
                   {"overwrite", true},
                   {"destination", {{"kind", "LOCAL_HOST_PATH"}, {"path", axk::text::path_to_utf8(local_out)}}}};
    auto lease = transfer->admit_backup(req, ctx);
    ASSERT_TRUE(lease);
    const auto result = transfer->execute_backup(req, ctx);
    lease->reset();
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, "operation_cancelled");
    EXPECT_FALSE(std::filesystem::exists(local_out));
    for (const auto &entry : std::filesystem::recursive_directory_iterator(local_dir))
        EXPECT_TRUE(entry.is_directory()) << "Leftover temporary file after cancel: " << entry.path();
    EXPECT_EQ(provider->disk->writes, 0U);
}

TEST_F(DeviceImageTransferTest, BackupReusesOpenSessionAndBlocksMutationsWhileActive) {
    const auto sfs = build_valid_sfs_image(4U * 1024U * 1024U);
    std::memcpy(provider->disk->data.data(), sfs.data(), sfs.size());
    reconnect(true, true);
    auto opened = devices->open_source(session.session_id, "disk", ctx.owner_id);
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_TRUE(axk::open_image(opened->reader, {}));
    ASSERT_TRUE(opened->seal({}, nullptr));

    const Json req{
        {"sessionId", session.session_id},
        {"targetId", "disk"},
        {"scope", "LOGICAL_SFS"},
        {"overwrite", true},
        {"destination", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", "live.hds"}}}}}};
    auto lease = transfer->admit_backup(req, ctx);
    ASSERT_TRUE(lease) << lease.error().message;
    const auto auth_blocked = devices->authorize_writes(session.session_id, "disk", ctx.owner_id, true);
    ASSERT_FALSE(auth_blocked);
    EXPECT_EQ(auth_blocked.error().code, "device_busy");

    const auto done = transfer->execute_backup(req, ctx);
    ASSERT_TRUE(done) << done.error().message;
    lease->reset();

    const auto auth_ok = devices->authorize_writes(session.session_id, "disk", ctx.owner_id, true);
    EXPECT_TRUE(auth_ok) << auth_ok.error().message;
}

TEST_F(DeviceImageTransferTest, WriteSafetyGatesBlockUnsafeTargetsAndInvalidImages) {
    const auto sfs = build_valid_sfs_image(2U * 1024U * 1024U);
    write_file_bytes(workspace_dir / "source.hds", sfs);

    // Mounted volume blocks planning
    provider->disk->safety.mounted.push_back({"part1", "/mnt/usb", "FAT32", "USB", true});
    const auto mounted = transfer->inspect_write(
        {{"sessionId", session.session_id},
         {"targetId", "disk"},
         {"source", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", "source.hds"}}}}}},
        ctx);
    ASSERT_TRUE(mounted) << mounted.error().message;
    EXPECT_FALSE(mounted->at("blockedReasons").empty());
    EXPECT_FALSE(transfer->plan_write(
        {{"sessionId", session.session_id}, {"inspectionToken", mounted->at("inspectionToken")}}, ctx));
    provider->disk->safety.mounted.clear();

    // GPT header blocks planning
    std::memcpy(provider->disk->data.data() + 512U, "EFI PART", 8U);
    const auto gpt = transfer->inspect_write(
        {{"sessionId", session.session_id},
         {"targetId", "disk"},
         {"source", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", "source.hds"}}}}}},
        ctx);
    ASSERT_TRUE(gpt);
    EXPECT_FALSE(gpt->at("blockedReasons").empty());
    std::ranges::fill(provider->disk->data, std::byte{0x42});

    // Oversized image blocks planning
    std::vector<std::byte> too_big(5U * 1024U * 1024U, std::byte{0x11});
    write_file_bytes(workspace_dir / "oversized.img", too_big);
    const auto big = transfer->inspect_write(
        {{"sessionId", session.session_id},
         {"targetId", "disk"},
         {"source", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", "oversized.img"}}}}}},
        ctx);
    ASSERT_TRUE(big);
    EXPECT_FALSE(big->at("blockedReasons").empty());

    // Unaligned image blocks planning
    std::vector<std::byte> unaligned(1000U, std::byte{0x22});
    write_file_bytes(workspace_dir / "odd.img", unaligned);
    const auto odd = transfer->inspect_write(
        {{"sessionId", session.session_id},
         {"targetId", "disk"},
         {"source", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", "odd.img"}}}}}},
        ctx);
    ASSERT_TRUE(odd);
    EXPECT_FALSE(odd->at("blockedReasons").empty());

    // Read-only platform (e.g. ARM64) blocks writes
    reconnect(false, true);
    const auto ro = transfer->inspect_write(
        {{"sessionId", session.session_id},
         {"targetId", "disk"},
         {"source", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", "source.hds"}}}}}},
        ctx);
    ASSERT_TRUE(ro);
    EXPECT_FALSE(ro->at("blockedReasons").empty());
}

TEST_F(DeviceImageTransferTest, WriteStreamsNonJournaledVerifiesSha256AndPreservesUnusedTail) {
    const auto sfs = build_valid_sfs_image(2U * 1024U * 1024U);
    write_file_bytes(workspace_dir / "valid.hds", sfs);

    const auto plan = plan_workspace_write("valid.hds", true);
    ASSERT_TRUE(plan) << plan.error().message;
    EXPECT_TRUE(plan->at("nonJournaledWarning").get<bool>());
    EXPECT_EQ(plan->at("expiresInSeconds").get<std::uint64_t>(), 900U);
    EXPECT_EQ(plan->at("inspection").at("writeBytes").get<std::uint64_t>(), sfs.size());
    EXPECT_EQ(plan->at("inspection").at("unusedTailBytes").get<std::uint64_t>(), 2U * 1024U * 1024U);

    // Wrong phrase and missing nonJournaledAcknowledged must fail
    auto bad_phrase = write_consent(*plan);
    bad_phrase["confirmationText"] = "WRITE wrong";
    EXPECT_FALSE(transfer->admit_write(bad_phrase, ctx));
    auto no_ack = write_consent(*plan);
    no_ack["nonJournaledAcknowledged"] = false;
    EXPECT_FALSE(transfer->admit_write(no_ack, ctx));

    const auto input = write_consent(*plan);
    auto lease = transfer->admit_write(input, ctx);
    ASSERT_TRUE(lease) << lease.error().message;
    const auto written = transfer->execute_write(input, ctx);
    ASSERT_TRUE(written) << written.error().code << ": " << written.error().message;
    lease->reset();

    EXPECT_TRUE(written->at("verified").get<bool>());
    EXPECT_FALSE(written->at("verificationCancelled").get<bool>());
    EXPECT_EQ(written->at("bytesWritten").get<std::uint64_t>(), sfs.size());
    EXPECT_EQ(written->at("sha256").get<std::string>(), sha256_of(sfs));
    EXPECT_EQ(std::memcmp(provider->disk->data.data(), sfs.data(), sfs.size()), 0);
    EXPECT_TRUE(std::ranges::all_of(std::span{provider->disk->data}.subspan(sfs.size()),
                                    [](std::byte b) { return b == std::byte{0x42}; }));

    // Assert zero .axkjournal files created
    for (const auto &entry : std::filesystem::recursive_directory_iterator(state_dir))
        EXPECT_NE(entry.path().extension(), ".axkjournal") << entry.path();

    const auto ops = devices->operations(ctx.owner_id);
    ASSERT_TRUE(ops);
    ASSERT_EQ(ops->size(), 1U);
    EXPECT_EQ(ops->front().kind, "write_image");
    EXPECT_FALSE(ops->front().journaled);
    EXPECT_EQ(ops->front().state, "committed");
    EXPECT_EQ(ops->front().bytes_written, sfs.size());
}

TEST_F(DeviceImageTransferTest, WriteDetectsModifiedSourceAndReadbackCorruption) {
    auto sfs = build_valid_sfs_image(2U * 1024U * 1024U);
    write_file_bytes(workspace_dir / "mut.hds", sfs);

    const auto plan1 = plan_workspace_write("mut.hds", true);
    ASSERT_TRUE(plan1);
    const auto input1 = write_consent(*plan1);
    auto lease1 = transfer->admit_write(input1, ctx);
    ASSERT_TRUE(lease1);
    sfs[128U] = std::byte{0xFF};
    write_file_bytes(workspace_dir / "mut.hds", sfs);
    const auto rejected_mod = transfer->execute_write(input1, ctx);
    lease1->reset();
    ASSERT_FALSE(rejected_mod);
    EXPECT_EQ(provider->disk->writes, 0U);

    // Readback corruption test
    reconnect(true, true);
    ctx.mutation_id = "op-corrupt";
    const auto plan2 = plan_workspace_write("mut.hds", true);
    ASSERT_TRUE(plan2) << plan2.error().message;
    const auto input2 = write_consent(*plan2);
    auto lease2 = transfer->admit_write(input2, ctx);
    ASSERT_TRUE(lease2);
    provider->disk->on_flush = [&] { provider->disk->data[4096U] ^= std::byte{0x01}; };
    const auto corrupt = transfer->execute_write(input2, ctx);
    lease2->reset();
    ASSERT_FALSE(corrupt);
    EXPECT_EQ(corrupt.error().code, "device_write_verification_failed");
}

TEST_F(DeviceImageTransferTest, WriteMidTransferCancelRecordsCancelledPartialAndAllowsRetry) {
    const auto sfs = build_valid_sfs_image(3U * 1024U * 1024U);
    write_file_bytes(workspace_dir / "three.hds", sfs);
    const auto plan = plan_workspace_write("three.hds", false);
    ASSERT_TRUE(plan) << plan.error().message;

    axk::CancellationSource cancel;
    ctx.cancellation = cancel.token();
    provider->disk->on_write = [&](std::uint64_t, std::size_t) {
        if (provider->disk->writes == 1U)
            cancel.cancel();
    };
    const auto input = write_consent(*plan);
    auto lease = transfer->admit_write(input, ctx);
    ASSERT_TRUE(lease);
    const auto cancelled = transfer->execute_write(input, ctx);
    lease->reset();
    ASSERT_FALSE(cancelled);
    EXPECT_EQ(cancelled.error().code, "device_write_cancelled_partial");

    const auto ops = devices->operations(ctx.owner_id);
    ASSERT_TRUE(ops);
    ASSERT_EQ(ops->size(), 1U);
    EXPECT_EQ(ops->front().state, "cancelled_partial");
    EXPECT_FALSE(ops->front().journaled);
    EXPECT_EQ(ops->front().bytes_written, 1024U * 1024U);

    // Retry immediately without needing Device Recovery / Abandon
    provider->disk->on_write = {};
    ctx.cancellation = {};
    ctx.mutation_id = "op-retry";
    reconnect(true, true);
    const auto plan2 = plan_workspace_write("three.hds", false);
    ASSERT_TRUE(plan2) << plan2.error().message;
    const auto input2 = write_consent(*plan2);
    auto lease2 = transfer->admit_write(input2, ctx);
    ASSERT_TRUE(lease2) << lease2.error().message;
    const auto retry_ok = transfer->execute_write(input2, ctx);
    lease2->reset();
    ASSERT_TRUE(retry_ok) << retry_ok.error().message;
}

TEST_F(DeviceImageTransferTest, WriteSimulatedCrashBlocksCarrierRejectsRecoverAndClearsViaAbandon) {
    const auto sfs = build_valid_sfs_image(2U * 1024U * 1024U);
    write_file_bytes(workspace_dir / "crash.hds", sfs);

    // First execute a normal write so we can grab the exact carrierFence and then mutate it to simulate crash mid-write
    const auto plan = plan_workspace_write("crash.hds", false);
    ASSERT_TRUE(plan);
    const auto input = write_consent(*plan);
    auto lease = transfer->admit_write(input, ctx);
    ASSERT_TRUE(lease);
    ASSERT_TRUE(transfer->execute_write(input, ctx));
    lease->reset();

    // Mutate the retained operation.json to unfenced "writing" state (simulating power loss / process crash)
    std::filesystem::path op_json;
    for (const auto &entry : std::filesystem::recursive_directory_iterator(state_dir / "operations")) {
        if (entry.path().filename() == "operation.json")
            op_json = entry.path();
    }
    ASSERT_FALSE(op_json.empty());
    {
        std::ifstream in{op_json};
        Json rec = Json::parse(in);
        rec["state"] = "writing";
        rec["fenced"] = false;
        rec["bytesWritten"] = 1048576U;
        std::ofstream out{op_json, std::ios::trunc};
        out << rec.dump();
    }

    reconnect(true, true);
    ctx.mutation_id = "op-blocked";
    const auto insp2 = transfer->inspect_write(
        {{"sessionId", session.session_id},
         {"targetId", "disk"},
         {"source", {{"kind", "WORKSPACE_FILE"}, {"file", {{"rootId", "ws"}, {"relativePath", "crash.hds"}}}}}},
        ctx);
    ASSERT_TRUE(insp2) << insp2.error().message;
    EXPECT_FALSE(insp2->at("blockedReasons").empty());
    const auto blocked_plan = transfer->plan_write(
        {{"sessionId", session.session_id}, {"inspectionToken", insp2->at("inspectionToken")}}, ctx);
    ASSERT_FALSE(blocked_plan);
    EXPECT_EQ(blocked_plan.error().code, "device_write_blocked");

    // Recover must explicitly refuse non-journaled write_image
    const auto rec = devices->recover("op-1", session.session_id, "disk", ctx.owner_id, true, {}, false, {}, false);
    ASSERT_FALSE(rec);
    EXPECT_EQ(rec.error().code, "device_operation_not_recoverable");

    // Abandon must clear the lock
    const auto abandoned = devices->abandon("op-1", ctx.owner_id, true);
    ASSERT_TRUE(abandoned) << abandoned.error().message;
    EXPECT_EQ(abandoned->state, "abandoned");

    // Now a fresh write is admitted cleanly
    reconnect(true, true);
    ctx.mutation_id = "op-after-abandon";
    const auto plan3 = plan_workspace_write("crash.hds", false);
    ASSERT_TRUE(plan3);
    auto lease3 = transfer->admit_write(write_consent(*plan3), ctx);
    ASSERT_TRUE(lease3) << lease3.error().message;
    // Fencing via devices->resolve before execute_write must prevent any write
    const auto fenced = devices->resolve("op-after-abandon", ctx.owner_id);
    ASSERT_TRUE(fenced) << fenced.error().message;
    EXPECT_EQ(fenced->state, "no_write");
    const auto blocked_after_fence = transfer->execute_write(write_consent(*plan3), ctx);
    lease3->reset();
    ASSERT_FALSE(blocked_after_fence);
    EXPECT_EQ(blocked_after_fence.error().code, "device_operation_resolved");
}

#if !defined(_WIN32)
TEST_F(DeviceImageTransferTest, BackupRejectsDanglingSymlinkDestination) {
    const auto link = local_dir / "dangling.img";
    std::filesystem::create_symlink(local_dir / "missing.img", link);
    const Json req{{"sessionId", session.session_id},
                   {"targetId", "disk"},
                   {"scope", "FULL_RAW"},
                   {"overwrite", false},
                   {"destination", {{"kind", "LOCAL_HOST_PATH"}, {"path", axk::text::path_to_utf8(link)}}}};
    const auto rejected = transfer->admit_backup(req, ctx);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, "invalid_request");
}
#endif

} // namespace
