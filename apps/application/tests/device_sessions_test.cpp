#include "axklib/application/device_sessions.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "axklib/application/device_xml.hpp"
#include "axklib/application/download_archives.hpp"
#include "axklib/application/image_sessions.hpp"
#include "axklib/application/operation_registry.hpp"
#include "axklib/application/package_operations.hpp"
#include "axklib/application/secure_random.hpp"
#include "axklib/application/write_operations.hpp"
#include "axklib/audio.hpp"
#include "axklib/package.hpp"
#include "axklib/sfs.hpp"
#include "axklib/writer.hpp"
#include "device_read_metrics.hpp"
#include "read_diagnostics.hpp"

namespace {
using namespace axk::app;

struct Storage {
    std::vector<std::byte> bytes = std::vector<std::byte>(1024U * 1024U, std::byte{0x42});
    std::size_t reads{};
    std::size_t bytes_read{};
    std::optional<std::pair<std::uint64_t, std::uint64_t>> pcm_region;
    std::uint64_t pcm_bytes_read{};
    std::size_t writes{};
    std::size_t upgrades{};
    std::size_t binding_checks{};
    std::size_t read_binding_checks{};
    std::chrono::milliseconds io_delay{};
    std::function<void(std::uint64_t, std::size_t)> before_read;
    std::function<void()> on_authorize_writes;
    bool fail_writes{};
    bool fail_flush_once{};
    bool disconnected{};
};

class FakeTransport final : public DeviceTransport {
  public:
    explicit FakeTransport(std::shared_ptr<Storage> storage) : storage_(std::move(storage)) {}
    std::uint64_t size() const noexcept override { return storage_->bytes.size(); }
    std::uint32_t sector_size() const noexcept override { return 512U; }
    std::string carrier_identity() const override { return "fake-usb-carrier"; }
    std::string media_identity() const override { return "fake-card-1"; }
    Result<void> authorize_writes() override {
        ++storage_->upgrades;
        if (storage_->on_authorize_writes)
            storage_->on_authorize_writes();
        return {};
    }
    Result<void> verify_bound() const override {
        ++storage_->binding_checks;
        std::this_thread::sleep_for(storage_->io_delay);
        if (storage_->disconnected)
            return std::unexpected(Error{"device_changed", "test device disconnected"});
        return {};
    }
    Result<void> verify_read_bound() const override {
        ++storage_->read_binding_checks;
        if (storage_->disconnected)
            return std::unexpected(Error{"device_changed", "test device disconnected"});
        return {};
    }
    axk::Result<void> read_exact_at(std::uint64_t offset, std::span<std::byte> bytes) const override {
        ++storage_->reads;
        storage_->bytes_read += bytes.size();
        if (offset > size() || bytes.size() > size() - offset || storage_->disconnected)
            return std::unexpected(
                axk::make_error(axk::ErrorCode::io_read_failed, axk::ErrorCategory::io, "test read failed"));
        if (storage_->before_read)
            storage_->before_read(offset, bytes.size());
        if (storage_->pcm_region) {
            const auto first = std::max(offset, storage_->pcm_region->first);
            const auto last = std::min(offset + bytes.size(), storage_->pcm_region->second);
            if (first < last)
                storage_->pcm_bytes_read += last - first;
        }
        std::copy_n(storage_->bytes.begin() + static_cast<std::ptrdiff_t>(offset), bytes.size(), bytes.begin());
        return {};
    }
    Result<void> write_exact_at(std::uint64_t offset, std::span<const std::byte> bytes) override {
        std::this_thread::sleep_for(storage_->io_delay);
        ++storage_->writes;
        if (storage_->fail_writes)
            return std::unexpected(Error{"test_write_failed", "simulated write and restoration failure"});
        if (offset % 512U != 0U || bytes.size() % 512U != 0U || offset > size() || bytes.size() > size() - offset)
            return std::unexpected(Error{"test_alignment", "unaligned write"});
        std::copy(bytes.begin(), bytes.end(), storage_->bytes.begin() + static_cast<std::ptrdiff_t>(offset));
        return {};
    }
    Result<void> flush() override {
        std::this_thread::sleep_for(storage_->io_delay);
        if (storage_->fail_flush_once) {
            storage_->fail_flush_once = false;
            return std::unexpected(Error{"test_flush_failed", "simulated commit flush failure"});
        }
        return {};
    }

  private:
    std::shared_ptr<Storage> storage_;
};

class FakeProvider final : public DeviceProvider {
  public:
    std::shared_ptr<Storage> storage = std::make_shared<Storage>();
    std::size_t lists{};
    std::size_t connects{};
    std::uint64_t offset{};
    std::optional<DeviceScsiTarget> scsi;
    bool removable{};
    std::vector<DeviceHostVolume> host_volumes;
    Result<std::vector<DeviceCandidate>> list() override {
        ++lists;
        return std::vector<DeviceCandidate>{
            {"candidate", "Fake card", "serial-1", storage->bytes.size(), 512U, {}, removable, host_volumes}};
    }
    Result<ConnectedDevice> connect(std::string_view, std::string_view, std::string_view) override {
        ++connects;
        return ConnectedDevice{
            std::make_shared<FakeTransport>(storage),
            {"candidate", "Fake card", "serial-1", storage->bytes.size(), 512U, {}, removable, host_volumes},
            {{"disk", "Test target", offset, storage->bytes.size() - offset, 512U, false, {}, scsi}}};
    }
};

class RecordedProgress final : public axk::ProgressSink {
  public:
    std::vector<axk::Progress> events;
    void report(const axk::Progress &value) noexcept override { events.push_back(value); }
};

class DeviceSessions : public testing::Test {
  protected:
    std::filesystem::path directory;
    std::shared_ptr<FakeProvider> provider = std::make_shared<FakeProvider>();
    void SetUp() override {
        auto random = secure_random_hex(8U);
        ASSERT_TRUE(random);
        directory = std::filesystem::temp_directory_path() / ("axk-device-tests-" + *random);
    }
    void TearDown() override {
        std::error_code error;
        std::filesystem::remove_all(directory, error);
    }
    std::string open(DeviceSessionManager &manager) {
        EXPECT_TRUE(manager.list("owner"));
        auto session = manager.connect("candidate", "owner");
        EXPECT_TRUE(session);
        return session ? session->session_id : std::string{};
    }
    void read_and_authorize(DeviceSessionManager &manager, const std::string &id) {
        auto source = manager.open_source(id, "disk", "owner");
        ASSERT_TRUE(source);
        std::vector<std::byte> metadata(512U);
        ASSERT_TRUE(source->reader->read_exact_at(0U, metadata));
        ASSERT_TRUE(source->seal({}, nullptr));
        ASSERT_TRUE(manager.authorize_writes(id, "disk", "owner", true));
    }
    void load_sfs(std::size_t frames) {
        std::filesystem::create_directories(directory);
        axk::Waveform waveform;
        waveform.format = {1U, 2U, 44'100U};
        waveform.frame_count = frames;
        waveform.pcm.resize(frames * 2U, std::byte{0x12});
        const auto audio_path = directory / "tone.wav";
        ASSERT_TRUE(axk::write_wav_atomic(audio_path, waveform, true));
        axk::VolumeSpec volume;
        volume.name = "Original";
        volume.waveforms.push_back({"wave", "Tone", audio_path, 60U, {}});
        axk::SampleSpec sample;
        sample.name = "Sample";
        sample.waveform_id = "wave";
        volume.samples.push_back(sample);
        const axk::HdsBuildManifest manifest{"1.0", 4U * 1024U * 1024U, {{"disk", {volume}}}};
        const auto path = directory / "fixture.hds";
        ASSERT_TRUE(axk::write_hds_image(manifest, path, true));
        const auto file = axk::FileReader::open(path);
        ASSERT_TRUE(file);
        provider->storage->bytes.resize(static_cast<std::size_t>((*file)->size()));
        ASSERT_TRUE((*file)->read_exact_at(0U, provider->storage->bytes));
    }
};

TEST_F(DeviceSessions, TargetWireMetadataPreservesExactOffsetsAndScsiIdentity) {
    provider->offset = 512U;
    provider->scsi = DeviceScsiTarget{2U, 2U, "codesrc", "CD-ROM", "6.0", "target-2"};
    DeviceSessionManager manager{directory, true, true, provider};
    auto registry = make_operation_registry();
    ASSERT_TRUE(bind_device_operations(registry, manager));
    OperationContext context{};
    context.owner_id = "owner";
    ASSERT_TRUE(registry.invoke("devices.list", nlohmann::json::object(), context));
    const auto connected =
        registry.invoke("devices.connect", {{"candidateId", "candidate"}, {"layout", "scsi2sd-v6"}}, context);
    ASSERT_TRUE(connected) << connected.error().message;
    const auto &target = connected->at("targets").at(0);
    EXPECT_EQ(target.at("offsetBytes").get<std::uint64_t>(), 512U);
    EXPECT_EQ(target.at("sizeBytes").get<std::uint64_t>(), provider->storage->bytes.size() - 512U);
    EXPECT_EQ(target.at("scsi"), (nlohmann::json{{"id", 2U},
                                                 {"deviceType", "OPTICAL"},
                                                 {"vendor", "codesrc"},
                                                 {"product", "CD-ROM"},
                                                 {"revision", "6.0"},
                                                 {"serial", "target-2"}}));
    EXPECT_EQ(provider->storage->writes, 0U);
    EXPECT_EQ(provider->storage->upgrades, 0U);
}

TEST_F(DeviceSessions, ConstructionDoesNotEnumerateOpenOrRecoverDevices) {
    DeviceSessionManager manager{directory, true, true, provider};
    EXPECT_EQ(provider->lists, 0U);
    EXPECT_EQ(provider->connects, 0U);
    EXPECT_EQ(provider->storage->reads, 0U);
    EXPECT_EQ(provider->storage->writes, 0U);
    EXPECT_FALSE(manager.connect("candidate", "owner"));
}

TEST_F(DeviceSessions, ReadVerificationAndMetadataSnapshotsDoNotPerformFullWriteAdmissionChecks) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    const auto source = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(source);
    provider->storage->binding_checks = 0U;
    provider->storage->read_binding_checks = 0U;
    ASSERT_TRUE(source->verify_unchanged());
    EXPECT_EQ(provider->storage->read_binding_checks, 1U);
    EXPECT_EQ(provider->storage->binding_checks, 0U);
    ASSERT_TRUE(manager.status_snapshot(id, "owner"));
    EXPECT_EQ(provider->storage->read_binding_checks, 1U);
    ASSERT_TRUE(manager.status(id, "owner"));
    EXPECT_EQ(provider->storage->read_binding_checks, 2U);
    EXPECT_FALSE(manager.status_snapshot(id, "other"));
    provider->storage->disconnected = true;
    EXPECT_FALSE(source->verify_unchanged());
    EXPECT_TRUE(manager.status_snapshot(id, "owner")->invalidated);
}

TEST_F(DeviceSessions, XmlInspectionDoesNotEnumerateConnectReadOrWrite) {
    DeviceSessionManager manager{directory, true, true, provider};
    auto registry = make_operation_registry();
    ASSERT_TRUE(bind_device_operations(registry, manager));
    const std::string xml =
        "<SCSI2SD><BoardConfig><selectionDelay>255</selectionDelay></BoardConfig>"
        "<SCSITarget id='0'><enabled>true</enabled><sdSectorStart>2048</sdSectorStart>"
        "<scsiSectors>1000</scsiSectors><bytesPerSector>512</bytesPerSector></SCSITarget>"
        "<SCSITarget id='2'><enabled>true</enabled><sdSectorStart>4096</sdSectorStart>"
        "<scsiSectors>100</scsiSectors><bytesPerSector>2048</bytesPerSector><deviceType>2</deviceType>"
        "</SCSITarget><SCSITarget id='3'><enabled>false</enabled></SCSITarget></SCSI2SD>";
    auto result = registry.invoke("devices.xml.inspect", {{"xml", xml}}, OperationContext{});
    if (native_device_provider()->available()) {
        ASSERT_TRUE(result);
        ASSERT_EQ(result->at("targets").size(), 3U);
        EXPECT_TRUE(result->at("targets").at(0).at("eligible").get<bool>());
        EXPECT_TRUE(result->at("targets").at(1).at("readOnly").get<bool>());
        EXPECT_FALSE(result->at("targets").at(2).at("eligible").get<bool>());
        EXPECT_FALSE(inspect_scsi2sd_xml("<SCSI2SD/>"));
    } else {
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, "devices_unavailable");
    }
    EXPECT_EQ(provider->lists, 0U);
    EXPECT_EQ(provider->connects, 0U);
    EXPECT_EQ(provider->storage->reads, 0U);
    EXPECT_EQ(provider->storage->writes, 0U);
}

TEST_F(DeviceSessions, XmlInspectionMarksOverlappingTargetsReadOnly) {
    const auto result = inspect_scsi2sd_xml(
        "<SCSI2SD><BoardConfig/>"
        "<SCSITarget id='0'><enabled>true</enabled><sdSectorStart>2048</sdSectorStart>"
        "<scsiSectors>1000</scsiSectors><bytesPerSector>512</bytesPerSector></SCSITarget>"
        "<SCSITarget id='1'><enabled>true</enabled><sdSectorStart>2500</sdSectorStart>"
        "<scsiSectors>1000</scsiSectors><bytesPerSector>512</bytesPerSector></SCSITarget></SCSI2SD>");
    if (!native_device_provider()->available()) {
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, "devices_unavailable");
        return;
    }
    ASSERT_TRUE(result);
    ASSERT_EQ(result->size(), 2U);
    for (const auto &target : *result) {
        EXPECT_TRUE(target.eligible);
        EXPECT_TRUE(target.read_only);
        EXPECT_TRUE(std::ranges::any_of(target.notices, [](const std::string &notice) {
            return notice.find("overlaps SCSI ID") != std::string::npos;
        }));
    }
}

TEST_F(DeviceSessions, OwnershipAndAuthorizationAreExplicit) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    EXPECT_FALSE(manager.status(id, "another-owner"));
    EXPECT_FALSE(manager.authorize_writes(id, "disk", "owner", true));
    EXPECT_FALSE(manager.begin_mutation(id, "disk", "owner", "operation-1"));
    read_and_authorize(manager, id);
    EXPECT_FALSE(manager.authorize_writes(id, "disk", "owner", false));
    EXPECT_FALSE(manager.begin_mutation(id, "disk", "owner", ""));
    EXPECT_EQ(provider->storage->writes, 0U);
    EXPECT_TRUE(manager.close(id, "owner"));
}

TEST_F(DeviceSessions, MetadataChangePreventsWriteUpgrade) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    auto source = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(source);
    std::vector<std::byte> metadata(512U);
    ASSERT_TRUE(source->reader->read_exact_at(0U, metadata));
    ASSERT_TRUE(source->seal({}, nullptr));
    provider->storage->bytes[25U] = std::byte{0x44};
    EXPECT_FALSE(manager.authorize_writes(id, "disk", "owner", true));
    EXPECT_EQ(provider->storage->upgrades, 0U);
    EXPECT_EQ(provider->storage->writes, 0U);
}

TEST_F(DeviceSessions, SparseByteEditsPreserveCompleteSectorNeighborsAndDurableStatus) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    read_and_authorize(manager, id);
    const auto before = provider->storage->bytes;
    auto mutation = manager.begin_mutation(id, "disk", "owner", "operation-1");
    ASSERT_TRUE(mutation);
    std::vector<AlterationJournalPatch> patches{
        {510U, std::vector<std::byte>(4U, std::byte{0x42}), std::vector<std::byte>(4U, std::byte{0x77})},
        {520U, {std::byte{0x42}}, {std::byte{0x11}}}};
    ASSERT_TRUE(manager.apply(*mutation, patches, {}, {}, {}, {}));
    auto expected = before;
    std::fill_n(expected.begin() + 510, 4U, std::byte{0x77});
    expected[520U] = std::byte{0x11};
    EXPECT_EQ(provider->storage->bytes, expected);
    EXPECT_EQ(provider->storage->writes, 1U);
    auto operations = manager.operations("owner");
    ASSERT_TRUE(operations);
    ASSERT_EQ(operations->size(), 1U);
    EXPECT_EQ(operations->front().operation_id, "operation-1");
    EXPECT_EQ(operations->front().state, "committed");
    mutation->reset();
    EXPECT_FALSE(manager.begin_mutation(id, "disk", "owner", "operation-1"));
}

TEST_F(DeviceSessions, AdmissionAndJournalBoundariesEachVerifyMetadataOnce) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    read_and_authorize(manager, id);
    auto mutation = manager.begin_mutation(id, "disk", "owner", "checkpoint-budget");
    ASSERT_TRUE(mutation);
    EXPECT_EQ(device_detail::device_read_metrics(mutation->get()).at("verificationPasses").get<std::uint64_t>(), 1U);
    const std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
    bool admitted{};
    provider->storage->io_delay = std::chrono::milliseconds{1};
    ASSERT_TRUE(manager.apply(*mutation, patches, {}, {}, {}, [&](auto preview) -> Result<void> {
        std::array<std::byte, 1U> byte{};
        if (auto read = preview->read_exact_at(8192U, byte); !read)
            return std::unexpected(Error{"test_read_failed", read.error().message});
        admitted = true;
        return {};
    }));
    EXPECT_TRUE(admitted);
    const auto metrics = device_detail::device_read_metrics(mutation->get());
    ASSERT_TRUE(metrics.contains("bindingChecks"));
    EXPECT_GT(metrics.at("bindingChecks").get<std::uint64_t>(), 0U);
    EXPECT_GE(metrics.at("bindingTimeUs").get<std::uint64_t>(), 1000U);
    EXPECT_EQ(metrics.at("physicalWrites").get<std::uint64_t>(), 1U);
    EXPECT_EQ(metrics.at("writtenBytes").get<std::uint64_t>(), 512U);
    EXPECT_GE(metrics.at("writeTimeUs").get<std::uint64_t>(), 1000U);
    EXPECT_EQ(metrics.at("flushes").get<std::uint64_t>(), 1U);
    EXPECT_GE(metrics.at("flushTimeUs").get<std::uint64_t>(), 1000U);
    EXPECT_EQ(metrics.at("journalPublications").get<std::uint64_t>(), 2U);
    EXPECT_GT(metrics.at("journalPublicationTimeUs").get<std::uint64_t>(), 0U);
    EXPECT_GE(metrics.at("statePublications").get<std::uint64_t>(), 3U);
    EXPECT_GT(metrics.at("statePublicationTimeUs").get<std::uint64_t>(), 0U);
    EXPECT_EQ(metrics.at("verificationPasses").get<std::uint64_t>(), 4U);
    // The final pass must also verify the new sector observed by frozen admission.
    EXPECT_EQ(metrics.at("verifiedBytes").get<std::uint64_t>(), 5U * 512U);
    EXPECT_EQ(provider->storage->writes, 1U);
}

TEST_F(DeviceSessions, MetadataChangesAtEveryRetainedBoundaryPreventAllWrites) {
    for (unsigned boundary = 0U; boundary < 4U; ++boundary) {
        SCOPED_TRACE(boundary);
        provider->storage = std::make_shared<Storage>();
        DeviceSessionManager manager{directory / std::to_string(boundary), true, true, provider};
        const auto id = open(manager);
        read_and_authorize(manager, id);
        if (boundary == 0U)
            provider->storage->bytes[0U] = std::byte{0x99};
        auto mutation = manager.begin_mutation(id, "disk", "owner", "changed-metadata");
        if (boundary == 0U) {
            EXPECT_FALSE(mutation);
            EXPECT_EQ(provider->storage->writes, 0U);
            continue;
        }
        ASSERT_TRUE(mutation);
        bool injected{};
        bool frozen_admitted{};
        provider->storage->before_read = [&](std::uint64_t offset, std::size_t size) {
            if (injected || offset != 4096U)
                return;
            bool published{};
            if (boundary == 2U) {
                for (const auto &entry : std::filesystem::recursive_directory_iterator{directory})
                    published = published || entry.path().extension() == ".axkjournal";
            }
            if ((boundary == 1U && size == 1U) || published) {
                provider->storage->bytes[0U] = std::byte{0x99};
                injected = true;
            }
        };
        const std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
        const auto applied = manager.apply(*mutation, patches, {}, {}, {}, [&](auto preview) -> Result<void> {
            frozen_admitted = true;
            std::array<std::byte, 1U> byte{};
            if (auto read = preview->read_exact_at(8192U, byte); !read)
                return std::unexpected(Error{"test_read_failed", read.error().message});
            if (boundary == 3U) {
                provider->storage->bytes[8192U] = std::byte{0x99};
                injected = true;
            }
            return {};
        });
        provider->storage->before_read = {};
        ASSERT_FALSE(applied);
        EXPECT_TRUE(injected);
        EXPECT_EQ(frozen_admitted, boundary == 3U);
        EXPECT_EQ(provider->storage->writes, 0U);
        EXPECT_EQ(provider->storage->bytes[4096U], std::byte{0x42});
        const auto operations = manager.operations("owner");
        ASSERT_TRUE(operations);
        ASSERT_EQ(operations->size(), 1U);
        EXPECT_EQ(operations->front().state, "no_write");
    }
}

TEST_F(DeviceSessions, FailedRestorationRetainsJournalWithoutAutomaticDeviceRecovery) {
    {
        DeviceSessionManager manager{directory, true, true, provider};
        const auto id = open(manager);
        read_and_authorize(manager, id);
        auto mutation = manager.begin_mutation(id, "disk", "owner", "operation-2");
        ASSERT_TRUE(mutation);
        provider->storage->fail_writes = true;
        std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
        auto result = manager.apply(*mutation, patches, {}, {}, {}, {});
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, "device_recovery_required");
    }
    const auto writes = provider->storage->writes;
    DeviceSessionManager reopened{directory, true, true, provider};
    auto operations = reopened.operations("owner");
    ASSERT_TRUE(operations);
    ASSERT_EQ(operations->size(), 1U);
    EXPECT_EQ(operations->front().state, "recovery_required");
    EXPECT_EQ(provider->storage->writes, writes);
    provider->storage->fail_writes = false;
    const auto id = open(reopened);
    EXPECT_FALSE(reopened.recover("operation-2", id, "disk", "owner", false));
    ASSERT_TRUE(reopened.recover("operation-2", id, "disk", "owner", true));
    auto recovered = reopened.operations("owner");
    ASSERT_TRUE(recovered);
    EXPECT_EQ(recovered->front().state, "rolled_back");
}

TEST_F(DeviceSessions, RecoveryRefusesUnexpectedBytesAndInvalidatesTheOwnedSession) {
    {
        DeviceSessionManager manager{directory, true, true, provider};
        const auto id = open(manager);
        read_and_authorize(manager, id);
        auto mutation = manager.begin_mutation(id, "disk", "owner", "operation-3");
        ASSERT_TRUE(mutation);
        provider->storage->fail_writes = true;
        std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
        EXPECT_FALSE(manager.apply(*mutation, patches, {}, {}, {}, {}));
    }
    provider->storage->fail_writes = false;
    provider->storage->bytes[4100U] = std::byte{0x99};
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    const auto writes = provider->storage->writes;
    EXPECT_FALSE(manager.recover("operation-3", id, "disk", "owner", true));
    EXPECT_EQ(provider->storage->writes, writes);
    auto state = manager.status(id, "owner");
    ASSERT_TRUE(state);
    EXPECT_TRUE(state->invalidated);
}

TEST_F(DeviceSessions, SequentialReadsAndGuardVerificationAreBatched) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    auto source = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(source);
    std::vector<std::byte> bytes(256U * 1024U);
    ASSERT_TRUE(source->reader->read_exact_at(0U, bytes));
    ASSERT_TRUE(source->seal({}, nullptr));
    EXPECT_LE(provider->storage->reads, 5U);
}

TEST_F(DeviceSessions, SmallMetadataReadsUseFourKiBPagesAndGuardOnlyTouchedSectors) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    auto source = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(source);
    std::array<std::byte, 1U> byte{};
    ASSERT_TRUE(source->reader->read_exact_at(0U, byte));
    ASSERT_TRUE(source->reader->read_exact_at(512U, byte));
    EXPECT_EQ(provider->storage->reads, 1U);
    EXPECT_EQ(provider->storage->bytes_read, 4096U);
    provider->storage->bytes[2048U] = std::byte{0x11};
    ASSERT_TRUE(source->seal({}, nullptr));
    EXPECT_TRUE(manager.authorize_writes(id, "disk", "owner", true));
}

TEST_F(DeviceSessions, MetadataCacheIsBoundedAndEvictsLeastRecentlyUsedPages) {
    provider->storage->bytes.resize(8U * 1024U * 1024U, std::byte{0x42});
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    auto source = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(source);
    std::array<std::byte, 1U> byte{};
    for (std::uint64_t page = 0U; page < 1024U; ++page)
        ASSERT_TRUE(source->reader->read_exact_at(page * 4096U, byte));
    EXPECT_EQ(provider->storage->reads, 1024U);
    ASSERT_TRUE(source->reader->read_exact_at(0U, byte));
    ASSERT_TRUE(source->reader->read_exact_at(1024U * 4096U, byte));
    ASSERT_TRUE(source->reader->read_exact_at(0U, byte));
    EXPECT_EQ(provider->storage->reads, 1025U);
    ASSERT_TRUE(source->reader->read_exact_at(4096U, byte));
    EXPECT_EQ(provider->storage->reads, 1026U);
}

TEST_F(DeviceSessions, LargeReadsStreamFreshBytesWithoutEvictingMetadataPages) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    auto source = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(source);
    std::array<std::byte, 1U> byte{};
    ASSERT_TRUE(source->reader->read_exact_at(0U, byte));
    ASSERT_TRUE(source->seal({}, nullptr));
    const auto reads = provider->storage->reads;
    provider->storage->bytes[512U] = std::byte{0x11};
    std::vector<std::byte> streamed(128U * 1024U);
    ASSERT_TRUE(source->reader->read_exact_at(0U, streamed));
    EXPECT_EQ(provider->storage->reads, reads + 2U);
    EXPECT_EQ(streamed[512U], std::byte{0x11});
    ASSERT_TRUE(source->reader->read_exact_at(0U, byte));
    EXPECT_EQ(provider->storage->reads, reads + 2U);
}

TEST_F(DeviceSessions, MutationPlanningCachesMetadataButVerificationAlwaysReadsFreshBytes) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    read_and_authorize(manager, id);
    auto mutation = manager.begin_mutation(id, "disk", "owner", "planning-cache");
    ASSERT_TRUE(mutation);
    provider->storage->reads = 0U;
    provider->storage->bytes_read = 0U;
    std::array<std::byte, 1U> byte{};
    ASSERT_TRUE((*mutation)->read_exact_at(4096U, byte));
    ASSERT_TRUE((*mutation)->read_exact_at(4100U, byte));
    EXPECT_EQ(provider->storage->reads, 1U);
    EXPECT_EQ(provider->storage->bytes_read, 4096U);
    provider->storage->bytes[4096U] = std::byte{0x11};
    EXPECT_FALSE((*mutation)->verify_unchanged());
    EXPECT_GT(provider->storage->reads, 1U);
    EXPECT_EQ(provider->storage->writes, 0U);
}

TEST_F(DeviceSessions, AuthorizationReportsFreshByteProgressAndIndeterminateOsPermission) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    auto source = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(source);
    std::array<std::byte, 1U> byte{};
    ASSERT_TRUE(source->reader->read_exact_at(0U, byte));
    RecordedProgress progress;
    ASSERT_TRUE(source->seal({}, &progress));
    ASSERT_EQ(progress.events.back().completed, 512U);
    progress.events.clear();
    ASSERT_TRUE(manager.authorize_writes(id, "disk", "owner", true, {}, &progress));
    ASSERT_EQ(progress.events.size(), 5U);
    EXPECT_EQ(progress.events[0].label, "Verifying device metadata");
    EXPECT_EQ(progress.events[1].completed, 512U);
    EXPECT_EQ(progress.events[1].total, 512U);
    EXPECT_EQ(progress.events[2].label, "Requesting write permission");
    EXPECT_FALSE(progress.events[2].total);
    EXPECT_EQ(progress.events[3].label, "Verifying write access");
    EXPECT_EQ(progress.events[4].completed, 512U);
    EXPECT_EQ(progress.events[4].total, 512U);
}

TEST_F(DeviceSessions, CancelledVerificationNeverRequestsWritePermission) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    auto source = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(source);
    std::array<std::byte, 1U> byte{};
    ASSERT_TRUE(source->reader->read_exact_at(0U, byte));
    ASSERT_TRUE(source->seal({}, nullptr));
    axk::CancellationSource cancellation;
    cancellation.cancel();
    const auto result = manager.authorize_writes(id, "disk", "owner", true, cancellation.token());
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, "operation_cancelled");
    EXPECT_EQ(provider->storage->upgrades, 0U);
    EXPECT_EQ(provider->storage->writes, 0U);
}

TEST_F(DeviceSessions, CompletedOperationsCannotBeReplayedByRecovery) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    read_and_authorize(manager, id);
    auto mutation = manager.begin_mutation(id, "disk", "owner", "terminal");
    ASSERT_TRUE(mutation);
    std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
    ASSERT_TRUE(manager.apply(*mutation, patches, {}, {}, {}, {}));
    mutation->reset();
    const auto writes = provider->storage->writes;
    const auto replay = manager.recover("terminal", id, "disk", "owner", true);
    ASSERT_FALSE(replay);
    EXPECT_EQ(replay.error().code, "device_operation_terminal");
    EXPECT_EQ(provider->storage->writes, writes);
}

TEST_F(DeviceSessions, UnpublishedCrashDebrisDoesNotHideOperationStatus) {
    DeviceSessionManager manager{directory, true, true, provider};
    for (unsigned index = 0; index < 4100U; ++index)
        std::filesystem::create_directory(directory / "operations" / std::to_string(index));
    const auto operations = manager.operations("owner");
    ASSERT_TRUE(operations);
    EXPECT_TRUE(operations->empty());
    EXPECT_EQ(provider->storage->reads, 0U);
}

TEST_F(DeviceSessions, StatusReviewFencesUnstartedRequestsWithoutDeviceAccess) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto resolved = manager.resolve("lost-before-admission", "owner");
    ASSERT_TRUE(resolved);
    EXPECT_EQ(resolved->state, "no_write");
    EXPECT_EQ(provider->lists, 0U);
    EXPECT_EQ(provider->storage->reads, 0U);
    const auto id = open(manager);
    read_and_authorize(manager, id);
    EXPECT_FALSE(manager.begin_mutation(id, "disk", "owner", "lost-before-admission"));
    EXPECT_EQ(provider->storage->writes, 0U);
}

TEST_F(DeviceSessions, StatusReviewDuringPlanningPreventsADeferredWrite) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    read_and_authorize(manager, id);
    auto mutation = manager.begin_mutation(id, "disk", "owner", "lost-during-planning");
    ASSERT_TRUE(mutation);
    const auto resolved = manager.resolve("lost-during-planning", "owner");
    ASSERT_TRUE(resolved);
    EXPECT_EQ(resolved->state, "no_write");
    std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
    const auto result = manager.apply(*mutation, patches, {}, {}, {}, {});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, "device_operation_resolved");
    EXPECT_EQ(provider->storage->writes, 0U);
}

TEST_F(DeviceSessions, OldReadersRejectCachedAndUncachedReadsAfterASave) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    auto source = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(source);
    std::array<std::byte, 1U> byte{};
    ASSERT_TRUE(source->reader->read_exact_at(0U, byte));
    ASSERT_TRUE(source->seal({}, nullptr));
    ASSERT_TRUE(manager.authorize_writes(id, "disk", "owner", true));
    auto mutation = manager.begin_mutation(id, "disk", "owner", "reader-revision");
    ASSERT_TRUE(mutation);
    ASSERT_TRUE((*mutation)->read_exact_at(4096U, byte));
    std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
    ASSERT_TRUE(manager.apply(*mutation, patches, {}, {}, {}, {}));
    ASSERT_TRUE((*mutation)->read_exact_at(4096U, byte));
    EXPECT_EQ(byte.front(), std::byte{0x11});
    mutation->reset();
    EXPECT_FALSE(source->reader->read_exact_at(0U, byte));
    EXPECT_FALSE(source->reader->read_exact_at(512U * 1024U, byte));
    EXPECT_FALSE(source->seal({}, nullptr));
    auto current = manager.open_source(id, "disk", "owner");
    ASSERT_TRUE(current);
    ASSERT_TRUE(current->reader->read_exact_at(4096U, byte));
    EXPECT_EQ(byte.front(), std::byte{0x11});
}

TEST_F(DeviceSessions, LargePayloadOriginalsStreamWithoutConsumingMetadataGuardCapacity) {
    provider->storage->bytes.resize(40U * 1024U * 1024U, std::byte{0x42});
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    read_and_authorize(manager, id);
    auto mutation = manager.begin_mutation(id, "disk", "owner", "large-payload");
    ASSERT_TRUE(mutation);
    const auto count = provider->storage->bytes.size() - 4096U;
    auto replacement = std::make_shared<axk::MemoryReader>(std::vector<std::byte>(count, std::byte{0x11}));
    std::vector<AlterationJournalPatch> patches{{4096U, {*mutation, 4096U, count}, {replacement, 0U, count}}};
    ASSERT_TRUE(manager.apply(*mutation, patches, {}, {}, {}, {}));
    EXPECT_EQ(provider->storage->bytes.back(), std::byte{0x11});
    EXPECT_EQ(provider->storage->bytes.front(), std::byte{0x42});
}

TEST_F(DeviceSessions, ForegroundReadsVerifyOnceAndCancelAtTheNextPcmBoundary) {
    ASSERT_NO_FATAL_FAILURE(load_sfs(256U * 1024U));
    const auto geometry = axk::open_image(std::make_shared<axk::MemoryReader>(provider->storage->bytes), "fixture.hds");
    ASSERT_TRUE(geometry);
    const auto &partition = geometry->partitions().front();
    const auto wave = std::ranges::find(partition.records, "SMPL", &axk::IndexRecord::object_type);
    ASSERT_NE(wave, partition.records.end());
    const auto cluster_bytes = geometry->superblock().sector_size_bytes * partition.sectors_per_cluster;
    const auto physical =
        static_cast<std::uint64_t>(partition.start_sector) * geometry->superblock().sector_size_bytes +
        static_cast<std::uint64_t>(wave->extents.front().cluster_offset) * cluster_bytes;
    const auto pcm_start = ((physical + 0xacU + 4095U) / 4096U) * 4096U;
    const auto pcm_end = ((physical + wave->data_size) / 4096U) * 4096U;
    DeviceSessionManager devices{directory / "devices", true, true, provider};
    const auto id = open(devices);
    const auto sandbox = Sandbox::create({});
    ASSERT_TRUE(sandbox);
    ImageSessionManager images{
        *sandbox,      8U,  100U,    std::chrono::minutes{15}, std::chrono::steady_clock::now, nullptr,
        1024U * 1024U, 16U, &devices};
    ImageSourceRef source;
    source.kind = ImageSourceKind::device;
    source.device_session_id = id;
    source.device_target_id = "disk";
    const auto image = images.open({{source}, {}}, "owner");
    ASSERT_TRUE(image) << image.error().message;
    const ImageDocumentRef target{image->image_id, "document-a-series-source-1"};
    const auto objects = images.objects(target, "owner", 100U, {}, "SMPL");
    ASSERT_TRUE(objects);
    ASSERT_EQ(objects->items.size(), 1U);
    const auto &object_id = objects->items.front().id;
    auto checks = provider->storage->read_binding_checks;
    ASSERT_TRUE(images.object_detail(target, "owner", object_id));
    EXPECT_EQ(provider->storage->read_binding_checks - checks, 1U);
    checks = provider->storage->read_binding_checks;
    const auto audition = images.prepare_audition(target, "owner", {object_id}, image->revision);
    ASSERT_TRUE(audition);
    EXPECT_EQ(provider->storage->read_binding_checks - checks, 1U);
    checks = provider->storage->read_binding_checks;
    EXPECT_TRUE(images.audition_metadata(audition->audition_id, "owner"));
    EXPECT_EQ(provider->storage->read_binding_checks, checks);
    EXPECT_TRUE(images.audition_range(audition->audition_id, "owner", 0U, 44U));
    EXPECT_EQ(provider->storage->read_binding_checks - checks, 1U);
    axk::CancellationSource cancellation;
    std::size_t pcm_reads{};
    provider->storage->before_read = [&](std::uint64_t offset, std::size_t size) {
        if (offset < pcm_end && offset + size > pcm_start) {
            ++pcm_reads;
            cancellation.cancel();
        }
    };
    const auto interrupted = images.preview(target, "owner", object_id, 1024U, image->revision, cancellation.token());
    ASSERT_FALSE(interrupted);
    EXPECT_EQ(interrupted.error().code, "operation_cancelled");
    EXPECT_EQ(pcm_reads, 1U);
    provider->storage->before_read = {};
    checks = provider->storage->read_binding_checks;
    const auto complete = images.preview(target, "owner", object_id, 1024U, image->revision);
    ASSERT_TRUE(complete) << complete.error().message;
    EXPECT_EQ(provider->storage->read_binding_checks - checks, 1U);
    ASSERT_EQ(complete->lanes.size(), 1U);
    ASSERT_EQ(complete->lanes.front().bins.size(), 1024U);
    for (const auto &bin : complete->lanes.front().bins) {
        EXPECT_EQ(bin.minimum, 0x1212);
        EXPECT_EQ(bin.maximum, 0x1212);
    }
    checks = provider->storage->read_binding_checks;
    EXPECT_TRUE(images.preview(target, "owner", object_id, 1024U, image->revision));
    EXPECT_EQ(provider->storage->read_binding_checks - checks, 1U);
    EXPECT_EQ(provider->storage->writes, 0U);
    EXPECT_EQ(provider->storage->upgrades, 0U);
}

TEST_F(DeviceSessions, OpeningAndSampleRenameDoNotReadUnrelatedPcm) {
    std::size_t small_open_bytes{};
    std::size_t small_rename_bytes{};
    for (const auto frames : {3U, 512U * 1024U}) {
        ASSERT_NO_FATAL_FAILURE(load_sfs(frames));
        const auto geometry =
            axk::open_image(std::make_shared<axk::MemoryReader>(provider->storage->bytes), "fixture.hds");
        ASSERT_TRUE(geometry);
        const auto &partition = geometry->partitions().front();
        const auto cluster_bytes = geometry->superblock().sector_size_bytes * partition.sectors_per_cluster;
        const auto index_bytes = static_cast<std::uint64_t>(cluster_bytes) * partition.directory_index_span_clusters;
        const auto wave = std::ranges::find(partition.records, "SMPL", &axk::IndexRecord::object_type);
        ASSERT_NE(wave, partition.records.end());
        ASSERT_EQ(wave->extents.size(), 1U);
        const auto physical =
            static_cast<std::uint64_t>(partition.start_sector) * geometry->superblock().sector_size_bytes +
            static_cast<std::uint64_t>(wave->extents.front().cluster_offset) * cluster_bytes;
        // Boundary pages may include PCM beside the header or the next object.
        // Interior PCM pages must never be fetched by this metadata-only edit.
        const auto pcm_start = ((physical + 0xacU + 4095U) / 4096U) * 4096U;
        const auto pcm_end = ((physical + wave->data_size) / 4096U) * 4096U;
        provider->storage->pcm_region.reset();
        provider->storage->pcm_bytes_read = 0U;
        if (pcm_start < pcm_end)
            provider->storage->pcm_region.emplace(pcm_start, pcm_end);
        DeviceSessionManager devices{directory / std::to_string(frames), true, true, provider};
        const auto id = open(devices);
        const auto sandbox = Sandbox::create({});
        ASSERT_TRUE(sandbox);
        ImageSessionManager images{
            *sandbox,      8U,  100U,    std::chrono::minutes{15}, std::chrono::steady_clock::now, nullptr,
            1024U * 1024U, 16U, &devices};
        ImageSourceRef source;
        source.kind = ImageSourceKind::device;
        source.device_session_id = id;
        source.device_target_id = "disk";
        provider->storage->bytes_read = 0U;
        RecordedProgress progress;
        const auto image = images.open({{source}, {}}, "owner", {}, &progress);
        ASSERT_TRUE(image) << image.error().message;
        const auto open_bytes = provider->storage->bytes_read;
        EXPECT_LE(open_bytes, 4U * index_bytes + 64U * 1024U);
        EXPECT_EQ(provider->storage->pcm_bytes_read, 0U);
        for (const auto label : {"Reading filesystem metadata", "Reading object metadata", "Verifying device metadata"})
            EXPECT_TRUE(std::ranges::any_of(progress.events, [&](const auto &event) {
                return event.label == label && event.total && event.completed == event.total;
            })) << label;
        ASSERT_TRUE(devices.authorize_writes(id, "disk", "owner", true));
        UploadStore uploads{directory / "uploads", 1024U, 1024U, 1U, 1024U, std::chrono::minutes{1}};
        AlterationJournalStore journals{directory / "file-journals"};
        auto registry = make_operation_registry();
        ASSERT_TRUE(bind_session_write_operations(registry, *sandbox, uploads, images, journals));
        const nlohmann::json manifest{{"schema_version", "1.0"},
                                      {"operations", nlohmann::json::array({{{"id", "rename"},
                                                                             {"type", "rename_sbnk"},
                                                                             {"partition_index", 0U},
                                                                             {"volume_name", "Original"},
                                                                             {"sample_name", "Sample"},
                                                                             {"new_sample_name", "Renamed"}}})}};
        std::vector<nlohmann::json> diagnostics;
        OperationContext context{"owner", "request", {}, nullptr, {}, {}, "sample-rename"};
        context.diagnostic = [&](const auto &event) { diagnostics.push_back(event); };
        provider->storage->bytes_read = 0U;
        const auto renamed = registry.invoke("images.alter",
                                             {{"imageId", image->image_id},
                                              {"documentId", "document-a-series-source-1"},
                                              {"expectedRevision", 1U},
                                              {"manifest", {{"inline", manifest}}}},
                                             context);
        ASSERT_TRUE(renamed) << renamed.error().message;
        const auto rename_bytes = provider->storage->bytes_read;
        EXPECT_LE(rename_bytes, 9U * index_bytes + 128U * 1024U);
        EXPECT_EQ(provider->storage->pcm_bytes_read, 0U);
        ASSERT_FALSE(diagnostics.empty());
        EXPECT_EQ(diagnostics.back().at("phase").get<std::string>(), "total");
        EXPECT_GT(diagnostics.back().at("deviceIo").at("physicalReads").get<std::uint64_t>(), 0U);
        EXPECT_GT(diagnostics.back().at("deviceIo").at("cacheHits").get<std::uint64_t>(), 0U);
        EXPECT_EQ(diagnostics.back().at("deviceIo").at("verificationPasses").get<std::uint64_t>(), 5U);
        EXPECT_EQ(diagnostics.front().at("phase").get<std::string>(), "admission");
        EXPECT_EQ(diagnostics.front().at("deviceIo").at("verificationPasses").get<std::uint64_t>(), 1U);
        const auto commit = std::ranges::find_if(diagnostics, [](const auto &event) {
            return event.at("phase").template get<std::string>() == "journal-commit";
        });
        ASSERT_NE(commit, diagnostics.end());
        ASSERT_TRUE(commit->contains("postWriteReopenTimeUs"));
        EXPECT_GT(commit->at("postWriteReopenTimeUs").get<std::uint64_t>(), 0U);
        EXPECT_EQ(commit->at("deviceIo").at("verificationPasses").get<std::uint64_t>(), 4U);
        const auto samples = images.objects({image->image_id, "document-a-series-source-1"}, "owner", 100U, {}, "SBNK");
        ASSERT_TRUE(samples);
        ASSERT_EQ(samples->items.size(), 1U);
        EXPECT_EQ(samples->items.front().name, "Renamed");
        if (frames == 3U) {
            small_open_bytes = open_bytes;
            small_rename_bytes = rename_bytes;
        } else {
            EXPECT_LE(open_bytes, small_open_bytes + 16U * 1024U);
            EXPECT_LE(rename_bytes, small_rename_bytes + 32U * 1024U);
        }
        RecordProperty(frames == 3U ? "smallOpenBytes" : "largeOpenBytes", std::to_string(open_bytes));
        RecordProperty(frames == 3U ? "smallRenameBytes" : "largeRenameBytes", std::to_string(rename_bytes));
        RecordProperty("indexBytes", std::to_string(index_bytes));
        RecordProperty(frames == 3U ? "smallDiagnostics" : "largeDiagnostics", nlohmann::json(diagnostics).dump());
        ASSERT_TRUE(images.close(image->image_id, "owner"));
        ASSERT_TRUE(devices.close(id, "owner"));
    }
}

TEST_F(DeviceSessions, SfsEditingUsesTheSameSessionPipelineWithoutCopyingTheDevice) {
    ASSERT_NO_FATAL_FAILURE(load_sfs(3U));
    DeviceSessionManager devices{directory / "devices", true, true, provider};
    const auto id = open(devices);
    const auto sandbox = Sandbox::create({});
    ASSERT_TRUE(sandbox);
    ImageSessionManager images{
        *sandbox,      8U,  100U,    std::chrono::minutes{15}, std::chrono::steady_clock::now, nullptr,
        1024U * 1024U, 16U, &devices};
    ImageSourceRef source;
    source.kind = ImageSourceKind::device;
    source.device_session_id = id;
    source.device_target_id = "disk";
    const auto opened = images.open({{source}, {}}, "owner");
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(opened->sources.at(0).source.kind, ImageSourceKind::device);
    ASSERT_TRUE(devices.authorize_writes(id, "disk", "owner", true));
    UploadStore uploads{directory / "uploads", 1024U, 1024U, 1U, 1024U, std::chrono::minutes{1}};
    AlterationJournalStore journals{directory / "file-journals"};
    auto registry = make_operation_registry();
    ASSERT_TRUE(bind_session_write_operations(registry, *sandbox, uploads, images, journals));
    const nlohmann::json edit{{"schema_version", "1.0"},
                              {"operations", nlohmann::json::array({{{"id", "rename"},
                                                                     {"type", "rename_volume"},
                                                                     {"partition_index", 0U},
                                                                     {"volume_name", "Original"},
                                                                     {"new_volume_name", "Edited"}}})}};
    OperationContext context{"owner", "request", {}, nullptr, {}, {}, "known-device-save"};
    const auto original_bytes = provider->storage->bytes;
    provider->storage->fail_flush_once = true;
    auto rollback_context = context;
    rollback_context.mutation_id = "rolled-back-save";
    const auto failed = registry.invoke("images.alter",
                                        {{"imageId", opened->image_id},
                                         {"documentId", "document-a-series-source-1"},
                                         {"expectedRevision", 1U},
                                         {"manifest", {{"inline", edit}}}},
                                        rollback_context);
    ASSERT_FALSE(failed);
    EXPECT_EQ(provider->storage->bytes, original_bytes);
    const auto restored_samples =
        images.objects({opened->image_id, "document-a-series-source-1"}, "owner", 100U, {}, "SBNK");
    ASSERT_TRUE(restored_samples) << restored_samples.error().message;
    ASSERT_EQ(restored_samples->items.size(), 1U);
    const auto restored_preview = images.preview({opened->image_id, "document-a-series-source-1"}, "owner",
                                                 restored_samples->items.front().id, 16U, opened->revision);
    ASSERT_TRUE(restored_preview) << restored_preview.error().message;
    ASSERT_FALSE(restored_preview->lanes.empty());
    const auto result = registry.invoke("images.alter",
                                        {{"imageId", opened->image_id},
                                         {"documentId", "document-a-series-source-1"},
                                         {"expectedRevision", 1U},
                                         {"manifest", {{"inline", edit}}}},
                                        context);
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_EQ(result->at("revision").get<std::uint64_t>(), 2U);
    const auto operations = devices.operations("owner");
    ASSERT_TRUE(operations);
    ASSERT_EQ(operations->size(), 2U);
    const auto saved = std::ranges::find_if(
        *operations, [](const auto &operation) { return operation.operation_id == "known-device-save"; });
    ASSERT_NE(saved, operations->end());
    EXPECT_EQ(saved->state, "committed");
    const auto samples = images.objects({opened->image_id, "document-a-series-source-1"}, "owner", 100U, {}, "SBNK");
    ASSERT_TRUE(samples);
    ASSERT_EQ(samples->items.size(), 1U);
    const auto detail =
        images.object_detail({opened->image_id, "document-a-series-source-1"}, "owner", samples->items.front().id);
    ASSERT_TRUE(detail) << detail.error().message;
    const nlohmann::json parameters{
        {"schema_version", "1.0"},
        {"operations", nlohmann::json::array({{{"id", "parameters"},
                                               {"type", "update_sbnk_parameters"},
                                               {"partition_index", 0U},
                                               {"volume_name", "Edited"},
                                               {"sample_name", "Sample"},
                                               {"expected_payload_sha256", detail->at("editing").at("payloadSha256")},
                                               {"parameters", {{"level", 80U}}}}})}};
    context.mutation_id = "known-parameter-save";
    const auto parameter_save = registry.invoke("images.alter",
                                                {{"imageId", opened->image_id},
                                                 {"documentId", "document-a-series-source-1"},
                                                 {"expectedRevision", 2U},
                                                 {"manifest", {{"inline", parameters}}}},
                                                context);
    ASSERT_TRUE(parameter_save) << parameter_save.error().message;
    ASSERT_TRUE(images.close(opened->image_id, "owner"));
    ASSERT_TRUE(devices.close(id, "owner"));
    const auto reopened_id = open(devices);
    source.device_session_id = reopened_id;
    const auto reopened = images.open({{source}, {}}, "owner");
    ASSERT_TRUE(reopened) << reopened.error().message;
    const auto root = images.content({reopened->image_id, "document-a-series-source-1"}, "owner", 100U);
    ASSERT_TRUE(root);
    const auto contents =
        images.content({reopened->image_id, "document-a-series-source-1"}, "owner", 100U, {}, root->items.front().id);
    ASSERT_TRUE(contents);
    EXPECT_TRUE(std::ranges::any_of(contents->items, [](const auto &item) { return item.name == "Edited"; }));
    const auto reopened_samples =
        images.objects({reopened->image_id, "document-a-series-source-1"}, "owner", 100U, {}, "SBNK");
    ASSERT_TRUE(reopened_samples);
    ASSERT_EQ(reopened_samples->items.size(), 1U);
    const auto reopened_detail = images.object_detail({reopened->image_id, "document-a-series-source-1"}, "owner",
                                                      reopened_samples->items.front().id);
    ASSERT_TRUE(reopened_detail);
    EXPECT_EQ(reopened_detail->at("editing").at("parameters").at("level").get<unsigned>(), 80U);
    EXPECT_TRUE(images.preview({reopened->image_id, "document-a-series-source-1"}, "owner",
                               reopened_samples->items.front().id, 16U, reopened->revision));
}

TEST_F(DeviceSessions, PackageImportCommitsWithoutReadingUnrelatedPcmAndRejectsMalformedRecords) {
    ASSERT_NO_FATAL_FAILURE(load_sfs(512U * 1024U));
    const auto geometry = axk::open_image(std::make_shared<axk::MemoryReader>(provider->storage->bytes), "fixture.hds");
    ASSERT_TRUE(geometry);
    const auto &partition = geometry->partitions().front();
    const auto cluster_bytes = geometry->superblock().sector_size_bytes * partition.sectors_per_cluster;
    const auto wave = std::ranges::find(partition.records, "SMPL", &axk::IndexRecord::object_type);
    ASSERT_NE(wave, partition.records.end());
    ASSERT_EQ(wave->extents.size(), 1U);
    const auto physical =
        static_cast<std::uint64_t>(partition.start_sector) * geometry->superblock().sector_size_bytes +
        static_cast<std::uint64_t>(wave->extents.front().cluster_offset) * cluster_bytes;
    const auto pcm_start = ((physical + 0xacU + 4095U) / 4096U) * 4096U;
    const auto pcm_end = ((physical + wave->data_size) / 4096U) * 4096U;
    ASSERT_LT(pcm_start, pcm_end);
    provider->storage->pcm_region.emplace(pcm_start, pcm_end);
    provider->storage->pcm_bytes_read = 0U;

    const auto workspace_dir = directory / "workspace";
    std::filesystem::create_directories(workspace_dir);
    axk::Waveform pkg_wave;
    pkg_wave.format = {1U, 2U, 44100U};
    pkg_wave.frame_count = 64U;
    pkg_wave.pcm.resize(128U, std::byte{0x15});
    ASSERT_TRUE(axk::write_wav_atomic(workspace_dir / "pad.wav", pkg_wave));
    axk::VolumeSpec pkg_vol;
    pkg_vol.name = "PadVol";
    pkg_vol.waveforms.push_back({"pw", "PadWave", workspace_dir / "pad.wav", 60U, {}});
    axk::SampleSpec pkg_sample;
    pkg_sample.name = "PadSample";
    pkg_sample.waveform_id = "pw";
    pkg_vol.samples.push_back(pkg_sample);
    pkg_vol.sample_banks.push_back({"PadsDark", {"PadSample"}});
    ASSERT_TRUE(axk::write_hds_image({"1.0", 2U * 1024U * 1024U, {{"P", {pkg_vol}}}}, workspace_dir / "pkg-src.hds"));
    const auto pkg_media = axk::open_media(workspace_dir / "pkg-src.hds");
    ASSERT_TRUE(pkg_media) << pkg_media.error().message;
    axk::PackageRootSelector root_selector;
    root_selector.kind = axk::PackageRootKind::sbac;
    root_selector.partition_index = std::uint8_t{0U};
    root_selector.volume_name = "PadVol";
    root_selector.object_name = "PadsDark";
    const std::array<axk::PackageRootSelector, 1> selectors{root_selector};
    const auto built = axk::build_portable_package(*pkg_media, selectors);
    ASSERT_TRUE(built) << built.error().message;
    {
        std::ofstream out{workspace_dir / "PadsDark.axksbac", std::ios::binary | std::ios::trunc};
        out.write(reinterpret_cast<const char *>(built->archive.data()),
                  static_cast<std::streamsize>(built->archive.size()));
    }

    const auto devices_dir = directory / "devices";
    DeviceSessionManager devices{devices_dir, true, true, provider};
    const auto id = open(devices);
    const auto sandbox = Sandbox::create({{"workspace", "Workspace", workspace_dir, true}});
    ASSERT_TRUE(sandbox);
    ImageSessionManager images{
        *sandbox,      8U,  100U,    std::chrono::minutes{15}, std::chrono::steady_clock::now, nullptr,
        1024U * 1024U, 16U, &devices};
    ImageSourceRef source;
    source.kind = ImageSourceKind::device;
    source.device_session_id = id;
    source.device_target_id = "disk";
    const auto opened = images.open({{source}, {}}, "owner");
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_TRUE(devices.authorize_writes(id, "disk", "owner", true));
    UploadStore uploads{directory / "uploads", 1024U * 1024U,          1024U * 1024U, 4U,
                        1024U * 1024U,         std::chrono::minutes{1}};
    AlterationJournalStore journals{directory / "file-journals"};
    DownloadArchiveStore downloads{directory / "downloads", 1024U * 1024U, 1024U * 1024U, 4U, std::chrono::minutes{1}};
    auto registry = make_operation_registry();
    ASSERT_TRUE(bind_session_package_operations(registry, *sandbox, uploads, images, journals, downloads));

    std::vector<nlohmann::json> diagnostics;
    OperationContext plan_context{"owner", "req-plan", {}, nullptr, {}, {}, "device-pkg-plan"};
    plan_context.diagnostic = [&](const auto &event) { diagnostics.push_back(event); };
    provider->storage->pcm_bytes_read = 0U;
    const auto planned = registry.invoke(
        "images.package_import.plan",
        {{"imageId", opened->image_id},
         {"documentId", "document-a-series-source-1"},
         {"expectedRevision", opened->revision},
         {"packages", {{{"fileRef", {{"rootId", "workspace"}, {"relativePath", "PadsDark.axksbac"}}}}}},
         {"destination", {{"kind", "EXISTING_VOLUME"}, {"partitionIndex", 0U}, {"volumeName", "Original"}}}},
        plan_context);
    ASSERT_TRUE(planned) << planned.error().message;
    ASSERT_TRUE(planned->at("valid").get<bool>());
    EXPECT_EQ(provider->storage->pcm_bytes_read, 0U);
    const auto planning_event = std::ranges::find_if(diagnostics, [](const auto &event) {
        return event.value("event", "") == "package_import_plan_phase" && event.value("phase", "") == "planning";
    });
    ASSERT_NE(planning_event, diagnostics.end());
    EXPECT_TRUE(planning_event->contains("fingerprintMs"));
    EXPECT_TRUE(planning_event->contains("planRetainedMs"));
    EXPECT_TRUE(planning_event->contains("capacityAdmissionMs"));
    EXPECT_TRUE(planning_event->contains("verifyUnchangedMs"));
    EXPECT_TRUE(planning_event->contains("transportReads"));
    EXPECT_TRUE(planning_event->contains("transportReadBytes"));
    EXPECT_TRUE(planning_event->contains("cacheHits"));

    OperationContext apply_context{"owner", "req-apply", {}, nullptr, {}, {}, "device-pkg-apply"};
    const auto applied = registry.invoke("images.package_import",
                                         {{"planToken", planned->at("planToken").get<std::string>()}}, apply_context);
    ASSERT_TRUE(applied) << applied.error().message;
    EXPECT_EQ(applied->at("revision").get<std::uint64_t>(), 2U);
    EXPECT_EQ(provider->storage->pcm_bytes_read, 0U);

    const auto operations = devices.operations("owner");
    ASSERT_TRUE(operations) << operations.error().message;
    ASSERT_EQ(operations->size(), 1U);
    EXPECT_EQ(operations->front().operation_id, "device-pkg-apply");
    EXPECT_EQ(operations->front().kind, "edit");
    EXPECT_EQ(operations->front().state, "committed");

    const auto banks = images.objects({opened->image_id, "document-a-series-source-1"}, "owner", 100U, {}, "SBAC");
    ASSERT_TRUE(banks) << banks.error().message;
    EXPECT_TRUE(std::ranges::any_of(banks->items, [](const auto &item) { return item.name == "PadsDark"; }));

    // Drop an obsolete pre-51deb4f operation record missing the required "kind" field and verify
    // strict rejection identifies the offending record and field without touching the device.
    const auto stale_dir = devices_dir / "operations" / "legacy-missing-kind";
    std::filesystem::create_directories(stale_dir);
    {
        std::ofstream stale{stale_dir / "operation.json", std::ios::trunc};
        stale
            << R"({"operationId":"legacy-op","owner":"owner","targetId":"disk","mediaIdentity":"fake-card-1","state":"committed"})";
    }
    // Listing isolates the malformed historical record so healthy operations stay visible,
    // while write admission (require_clear_carrier) stays strictly fail-closed.
    const auto listed = devices.operations("owner");
    ASSERT_TRUE(listed) << listed.error().message;
    EXPECT_TRUE(std::ranges::any_of(*listed, [](const auto &op) { return op.operation_id == "device-pkg-apply"; }));

    const auto second_plan = registry.invoke(
        "images.package_import.plan",
        {{"imageId", opened->image_id},
         {"documentId", "document-a-series-source-1"},
         {"expectedRevision", 2U},
         {"packages", {{{"fileRef", {{"rootId", "workspace"}, {"relativePath", "PadsDark.axksbac"}}}}}},
         {"destination", {{"kind", "CREATE_VOLUME"}, {"partitionIndex", 0U}, {"volumeName", "SecondVol"}}}},
        plan_context);
    ASSERT_TRUE(second_plan) << second_plan.error().message;
    const auto writes_before = provider->storage->writes;
    OperationContext blocked_context{"owner", "req-blocked", {}, nullptr, {}, {}, "device-pkg-blocked"};
    const auto blocked = registry.invoke(
        "images.package_import", {{"planToken", second_plan->at("planToken").get<std::string>()}}, blocked_context);
    ASSERT_FALSE(blocked);
    EXPECT_EQ(blocked.error().code, "device_state_unavailable");
    EXPECT_NE(blocked.error().message.find("legacy-missing-kind/operation.json"), std::string::npos);
    EXPECT_NE(blocked.error().message.find("kind"), std::string::npos);
    EXPECT_EQ(provider->storage->writes, writes_before);
}

TEST_F(DeviceSessions, ListRoundTripsRemovableAndHostVolumesAndContentInspectionSummarizesSfsReadOnly) {
    ASSERT_NO_FATAL_FAILURE(load_sfs(3U));
    provider->removable = true;
    provider->host_volumes = {{"/dev/sdb1", "/media/USB", "exFAT", "USB_BACKUP", true},
                              {"/dev/sdb2", {}, "FAT32", "DATA", false}};
    DeviceSessionManager manager{directory / "devices", true, true, provider};
    auto registry = make_operation_registry();
    ASSERT_TRUE(bind_device_operations(registry, manager));
    OperationContext context{};
    context.owner_id = "owner";

    const auto listed = registry.invoke("devices.list", nlohmann::json::object(), context);
    ASSERT_TRUE(listed) << listed.error().message;
    ASSERT_EQ(listed->at("devices").size(), 1U);
    const auto &candidate = listed->at("devices").at(0);
    EXPECT_TRUE(candidate.at("removable").get<bool>());
    ASSERT_EQ(candidate.at("hostVolumes").size(), 2U);
    EXPECT_EQ(candidate.at("hostVolumes").at(0).at("mountPoint"), "/media/USB");
    EXPECT_EQ(candidate.at("hostVolumes").at(0).at("filesystem"), "exFAT");
    EXPECT_EQ(candidate.at("hostVolumes").at(0).at("label"), "USB_BACKUP");
    EXPECT_TRUE(candidate.at("hostVolumes").at(0).at("mounted").get<bool>());
    EXPECT_FALSE(candidate.at("hostVolumes").at(1).at("mounted").get<bool>());

    const auto connected =
        registry.invoke("devices.connect", {{"candidateId", "candidate"}, {"layout", "RAW"}}, context);
    ASSERT_TRUE(connected) << connected.error().message;
    const auto session_id = connected->at("sessionId").get<std::string>();

    const auto inspected =
        registry.invoke("devices.contents.inspect", {{"sessionId", session_id}, {"targetId", "disk"}}, context);
    ASSERT_TRUE(inspected) << inspected.error().message;
    EXPECT_TRUE(inspected->at("openable").get<bool>());
    EXPECT_TRUE(inspected->at("writable").get<bool>());
    EXPECT_EQ(inspected->at("detectedFormat"), "Yamaha SFS");
    EXPECT_TRUE(inspected->at("warnings").empty());
    EXPECT_NE(inspected->at("summary").get<std::string>().find("Yamaha SFS"), std::string::npos);
    ASSERT_EQ(inspected->at("partitions").size(), 1U);
    EXPECT_EQ(inspected->at("partitions").at(0).at("index").get<std::uint32_t>(), 0U);
    EXPECT_EQ(inspected->at("partitions").at(0).at("name"), "disk");
    EXPECT_EQ(inspected->at("partitions").at(0).at("volumeCount").get<std::uint32_t>(), 1U);
    EXPECT_EQ(inspected->at("partitions").at(0).at("volumeNames"), nlohmann::json::array({"Original"}));
    EXPECT_EQ(provider->storage->writes, 0U);
    EXPECT_EQ(provider->storage->upgrades, 0U);
}

TEST_F(DeviceSessions, ContentInspectionAndOpenRejectExFatDeviceWithClearMessageWithoutFileFallback) {
    std::ranges::fill(provider->storage->bytes, std::byte{0});
    constexpr std::string_view exfat_sig{"EXFAT   "};
    for (std::size_t i = 0U; i < exfat_sig.size(); ++i)
        provider->storage->bytes[3U + i] = static_cast<std::byte>(exfat_sig[i]);

    DeviceSessionManager devices{directory / "devices", true, true, provider};
    const auto id = open(devices);

    const auto inspected = devices.inspect_target_contents(id, "disk", "owner");
    ASSERT_TRUE(inspected) << inspected.error().message;
    EXPECT_FALSE(inspected->openable);
    EXPECT_FALSE(inspected->writable);
    EXPECT_EQ(inspected->detected_format, "exFAT");
    EXPECT_NE(inspected->summary.find("exFAT"), std::string::npos);
    EXPECT_TRUE(inspected->partitions.empty());

    const auto sandbox = Sandbox::create({});
    ASSERT_TRUE(sandbox);
    ImageSessionManager images{
        *sandbox,      8U,  100U,    std::chrono::minutes{15}, std::chrono::steady_clock::now, nullptr,
        1024U * 1024U, 16U, &devices};
    ImageSourceRef source;
    source.kind = ImageSourceKind::device;
    source.device_session_id = id;
    source.device_target_id = "disk";
    const auto opened = images.open({{source}, {}}, "owner");
    ASSERT_FALSE(opened);
    EXPECT_EQ(opened.error().code, "device_unsupported_filesystem");
    EXPECT_NE(opened.error().message.find("exFAT"), std::string::npos);
    EXPECT_EQ(provider->storage->writes, 0U);

    axk::CancellationSource cancelled;
    cancelled.cancel();
    const auto cancelled_open = images.open({{source}, {}}, "owner", cancelled.token());
    ASSERT_FALSE(cancelled_open);
    EXPECT_EQ(cancelled_open.error().code, "operation_cancelled");
}

TEST_F(DeviceSessions, TornPatchedSectorsRequireExplicitConfirmationAndSucceedWhenConfirmed) {
    {
        DeviceSessionManager manager{directory, true, true, provider};
        const auto id = open(manager);
        read_and_authorize(manager, id);
        auto mutation = manager.begin_mutation(id, "disk", "owner", "op-torn-1");
        ASSERT_TRUE(mutation);
        provider->storage->fail_writes = true;
        std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
        EXPECT_FALSE(manager.apply(*mutation, patches, {}, {}, {}, {}));
    }
    provider->storage->fail_writes = false;
    // Simulate a torn NAND flash page (0xFF) inside the patched 512B sector [4096, 4608).
    provider->storage->bytes[4100U] = std::byte{0xFF};
    {
        DeviceSessionManager manager{directory, true, true, provider};
        const auto id = open(manager);
        const auto strict = manager.recover("op-torn-1", id, "disk", "owner", true);
        ASSERT_FALSE(strict);
        EXPECT_EQ(strict.error().code, "device_recovery_torn_sectors");
    }
    {
        DeviceSessionManager manager{directory, true, true, provider};
        const auto id = open(manager);
        const auto forced = manager.recover("op-torn-1", id, "disk", "owner", true, {}, false, {}, true);
        ASSERT_TRUE(forced) << forced.error().message;
        EXPECT_EQ(provider->storage->bytes[4100U], std::byte{0x42});
        const auto listed = manager.operations("owner");
        ASSERT_TRUE(listed);
        ASSERT_EQ(listed->size(), 1U);
        EXPECT_EQ(listed->front().state, "rolled_back");
    }
}

TEST_F(DeviceSessions, AbandonUnblocksDeadlockedOperationAndRejectsActiveOrTerminalOperations) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto id = open(manager);
    read_and_authorize(manager, id);
    {
        auto mutation = manager.begin_mutation(id, "disk", "owner", "op-abandon-1");
        ASSERT_TRUE(mutation);
        // Active in-flight mutation cannot be abandoned.
        const auto active_abandon = manager.abandon("op-abandon-1", "owner", true);
        ASSERT_FALSE(active_abandon);
        EXPECT_EQ(active_abandon.error().code, "device_busy");
        provider->storage->fail_writes = true;
        std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
        EXPECT_FALSE(manager.apply(*mutation, patches, {}, {}, {}, {}));
    }
    provider->storage->fail_writes = false;
    // Missing data-loss acknowledgement is rejected.
    EXPECT_FALSE(manager.abandon("op-abandon-1", "owner", false));

    // Reopen and verify writes are blocked until abandoned.
    const auto id2 = open(manager);
    read_and_authorize(manager, id2);
    EXPECT_FALSE(manager.begin_mutation(id2, "disk", "owner", "op-after-abandon"));

    // Abandon via operation registry route.
    auto registry = make_operation_registry();
    ASSERT_TRUE(bind_device_operations(registry, manager));
    OperationContext context{"owner", "req-abandon", {}, nullptr, {}, {}, {}};
    const auto abandoned =
        registry.invoke("devices.abandon", {{"operationId", "op-abandon-1"}, {"dataLossAcknowledged", true}}, context);
    ASSERT_TRUE(abandoned) << abandoned.error().message;
    EXPECT_EQ(abandoned->at("state"), "abandoned");

    // Abandoning a terminal operation is rejected.
    const auto second_abandon = manager.abandon("op-abandon-1", "owner", true);
    ASSERT_FALSE(second_abandon);
    EXPECT_EQ(second_abandon.error().code, "device_operation_terminal");

    // Carrier is now clear for subsequent mutations.
    auto next_mutation = manager.begin_mutation(id2, "disk", "owner", "op-after-abandon");
    ASSERT_TRUE(next_mutation) << next_mutation.error().message;
}

TEST_F(DeviceSessions, HostDotfilesAreIgnoredAndOldTerminalOperationsArePrunedOnWriteAdmission) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto ops_root = directory / "operations";
    // Drop host OS debris file (.DS_Store) into operations/.
    {
        std::ofstream ds_store{ops_root / ".DS_Store", std::ios::trunc};
        ds_store << "finder-metadata";
    }
    // Seed 520 old terminal committed records to exceed the 512 terminal cap.
    for (int i = 0; i < 520; ++i) {
        const auto dir = ops_root / std::format("old-committed-{:04}", i);
        std::filesystem::create_directories(dir);
        std::ofstream out{dir / "operation.json", std::ios::trunc};
        out << nlohmann::json{{"operationId", std::format("old-{}", i)},
                              {"owner", "owner"},
                              {"kind", "edit"},
                              {"state", "committed"},
                              {"fenced", true},
                              {"updatedAt", 1000 + i},
                              {"model", "Card"},
                              {"serial", "S1"},
                              {"targetLabel", "Disk"},
                              {"targetSize", 4096U},
                              {"identity", "id"}}
                   .dump();
    }

    const auto before = manager.operations("owner");
    ASSERT_TRUE(before) << before.error().message;
    EXPECT_EQ(before->size(), 520U);

    const auto id = open(manager);
    read_and_authorize(manager, id);
    auto mutation = manager.begin_mutation(id, "disk", "owner", "op-triggers-prune");
    ASSERT_TRUE(mutation) << mutation.error().message;
    mutation->reset();

    const auto after = manager.operations("owner");
    ASSERT_TRUE(after) << after.error().message;
    // 512 kept terminal records + 1 newly created record = 513.
    EXPECT_EQ(after->size(), 513U);
    // Oldest records (old-0000..old-0007) were pruned; newest (old-0519) was kept.
    EXPECT_FALSE(std::filesystem::exists(ops_root / "old-committed-0000"));
    EXPECT_TRUE(std::filesystem::exists(ops_root / "old-committed-0519"));
}

TEST_F(DeviceSessions, OrphanedSameOwnerSessionIsReclaimedOnReconnectWhileActiveSessionStaysProtected) {
    DeviceSessionManager manager{directory, true, true, provider};
    const auto first_id = open(manager);
    // No ImageSession holds first_id (use_count == 1): reconnecting for the same owner reclaims it.
    const auto second = manager.connect("candidate", "owner");
    ASSERT_TRUE(second) << second.error().message;
    EXPECT_NE(second->session_id, first_id);
    EXPECT_FALSE(manager.status_snapshot(first_id, "owner").has_value());

    // While an open_source holds a strong reference to second->session_id, reconnect must fail with device_busy.
    std::optional<OpenedDeviceSource> active_source;
    {
        auto opened_source = manager.open_source(second->session_id, "disk", "owner");
        ASSERT_TRUE(opened_source) << opened_source.error().message;
        active_source.emplace(std::move(*opened_source));
    }
    const auto blocked = manager.connect("candidate", "owner");
    ASSERT_FALSE(blocked);
    EXPECT_EQ(blocked.error().code, "device_busy");

    // Once the idle-image reaper drops active_source, reconnect succeeds immediately.
    manager.set_idle_image_reaper([&] { active_source.reset(); });
    const auto third = manager.connect("candidate", "owner");
    ASSERT_TRUE(third) << third.error().message;
    EXPECT_NE(third->session_id, second->session_id);
}

TEST_F(DeviceSessions, AbandonReturnsBusyWhileRecoveryIsInProgressAndOperationsReportsCorruptRecords) {
    DeviceSessionManager manager{directory, true, true, provider};
    {
        const auto id = open(manager);
        read_and_authorize(manager, id);
        auto mutation = manager.begin_mutation(id, "disk", "owner", "op-recover-race");
        ASSERT_TRUE(mutation);
        provider->storage->fail_writes = true;
        std::vector<AlterationJournalPatch> patches{{4096U, {std::byte{0x42}}, {std::byte{0x11}}}};
        EXPECT_FALSE(manager.apply(*mutation, patches, {}, {}, {}, {}));
    }
    provider->storage->fail_writes = false;

    // Trigger abandon() while recover() is actively executing authorize_writes() + restore.
    const auto recover_id = open(manager);
    Result<DeviceOperationStatus> concurrent_abandon{std::unexpected(Error{"unset", "unset"})};
    provider->storage->on_authorize_writes = [&] {
        concurrent_abandon = manager.abandon("op-recover-race", "owner", true);
    };
    const auto recovered = manager.recover("op-recover-race", recover_id, "disk", "owner", true);
    provider->storage->on_authorize_writes = {};
    ASSERT_TRUE(recovered) << recovered.error().message;
    ASSERT_FALSE(concurrent_abandon);
    EXPECT_EQ(concurrent_abandon.error().code, "device_busy");

    // Verify operations() emits a diagnostic callback when isolating a corrupt record.
    const auto corrupt_dir = directory / "operations" / "corrupt-dir-check";
    std::filesystem::create_directories(corrupt_dir);
    {
        std::ofstream out{corrupt_dir / "operation.json", std::ios::trunc};
        out << "{invalid-json";
    }
    std::vector<std::pair<std::string, std::string>> corrupt_events;
    const auto listed = manager.operations(
        "owner", [&](std::string_view dir, std::string_view msg) { corrupt_events.emplace_back(dir, msg); });
    ASSERT_TRUE(listed) << listed.error().message;
    ASSERT_EQ(corrupt_events.size(), 1U);
    EXPECT_EQ(corrupt_events.front().first, "corrupt-dir-check");
    EXPECT_FALSE(corrupt_events.front().second.empty());
}

TEST_F(DeviceSessions, ShrunkSfsTargetWarnsInInspectAndBlocksWriteAuthorizationBeforeElevation) {
    // Build a 2-partition 4 MiB HDS image and truncate it so partition 0 fits while partition 1 extends past EOF.
    const auto full_image = directory / "two-partition.hds";
    axk::HdsBuildManifest manifest{std::string{axk::build_manifest_schema_version},
                                   4U * 1024U * 1024U,
                                   {{"New Partition", {}}, {"New Partition 1", {}}}};
    ASSERT_TRUE(axk::write_hds_image(manifest, full_image));
    const auto full_reader = axk::FileReader::open(full_image);
    ASSERT_TRUE(full_reader);
    const std::size_t truncated_bytes = static_cast<std::size_t>((*full_reader)->size() - 512U);
    provider->storage->bytes.resize(truncated_bytes);
    ASSERT_TRUE((*full_reader)->read_exact_at(0U, provider->storage->bytes));

    DeviceSessionManager devices{directory / "devices", true, true, provider};
    const auto id = open(devices);

    // Inspect reports surviving partition 0, openable=true, writable=false, and clear inconsistency warnings.
    const auto inspected = devices.inspect_target_contents(id, "disk", "owner");
    ASSERT_TRUE(inspected) << inspected.error().message;
    EXPECT_TRUE(inspected->openable);
    EXPECT_FALSE(inspected->writable);
    EXPECT_EQ(inspected->detected_format, "Yamaha SFS");
    ASSERT_EQ(inspected->partitions.size(), 1U);
    EXPECT_EQ(inspected->partitions.front().name, "New Partition");
    EXPECT_TRUE(std::ranges::any_of(inspected->warnings, [](const std::string &w) {
        return w.find("SFS superblock declares") != std::string::npos;
    }));
    EXPECT_TRUE(std::ranges::any_of(inspected->warnings, [](const std::string &w) {
        return w.find("Partition 1 extends beyond") != std::string::npos;
    }));
    EXPECT_EQ(provider->storage->writes, 0U);
    EXPECT_EQ(provider->storage->upgrades, 0U);

    // Opening in an image session succeeds read-only for salvage, marks target read-only, and blocks write
    // authorization BEFORE triggering OS write elevation.
    const auto sandbox = Sandbox::create({});
    ASSERT_TRUE(sandbox);
    ImageSessionManager images{
        *sandbox,           8U,  100U,    std::chrono::minutes{15}, std::chrono::steady_clock::now, nullptr,
        8U * 1024U * 1024U, 16U, &devices};
    ImageSourceRef source;
    source.kind = ImageSourceKind::device;
    source.device_session_id = id;
    source.device_target_id = "disk";
    const auto opened = images.open({{source}, {}}, "owner");
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_FALSE(opened->documents.empty());
    EXPECT_GT(opened->documents.front().validation.error_count, 0U);
    EXPECT_EQ(std::ranges::find(opened->documents.front().available_operations, "images.alter.volumes"),
              opened->documents.front().available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.front().available_operations, "images.alter.objects"),
              opened->documents.front().available_operations.end());
    const auto alter_attempt = images.begin_mutation({opened->image_id, opened->documents.front().id}, "owner",
                                                     opened->revision, "op-alter-shrunk");
    ASSERT_FALSE(alter_attempt);
    EXPECT_EQ(alter_attempt.error().code, "image_integrity_unsafe");
    const auto fs_attempt =
        images.begin_filesystem_mutation({opened->image_id, opened->documents.front().source_member_ids.front()},
                                         "owner", opened->revision, axk::PartitionIndex{0U}, "op-fs-shrunk");
    ASSERT_FALSE(fs_attempt);
    EXPECT_EQ(fs_attempt.error().code, "image_integrity_unsafe");

    const auto status = devices.status(id, "owner");
    ASSERT_TRUE(status) << status.error().message;
    EXPECT_TRUE(status->targets.front().read_only);
    EXPECT_TRUE(std::ranges::any_of(status->targets.front().notices,
                                    [](const std::string &notice) { return notice.starts_with("Read-only:"); }));

    const auto authorized = devices.authorize_writes(id, "disk", "owner", true);
    ASSERT_FALSE(authorized);
    EXPECT_EQ(authorized.error().code, "device_read_only");
    EXPECT_NE(authorized.error().message.find("Write access is unavailable for this target"), std::string::npos);
    EXPECT_EQ(provider->storage->upgrades, 0U);
    EXPECT_EQ(provider->storage->writes, 0U);

    // File-backed shrunk image must also omit mutation capabilities and reject alteration & raw filesystem edits.
    const auto truncated_file = directory / "shrunk-file.hds";
    {
        std::ofstream out{truncated_file, std::ios::binary | std::ios::trunc};
        out.write(reinterpret_cast<const char *>(provider->storage->bytes.data()),
                  static_cast<std::streamsize>(provider->storage->bytes.size()));
    }
    const auto file_sandbox = Sandbox::create({RootDefinition{"root", "Root", directory, true}});
    ASSERT_TRUE(file_sandbox);
    ImageSessionManager file_images{*file_sandbox, 8U, 100U, std::chrono::minutes{15}, std::chrono::steady_clock::now};
    ImageSourceRef file_source;
    file_source.kind = ImageSourceKind::file;
    file_source.root_id = "root";
    file_source.relative_path = "shrunk-file.hds";
    const auto file_opened = file_images.open({{file_source}, {}}, "owner");
    ASSERT_TRUE(file_opened) << file_opened.error().message;
    EXPECT_EQ(std::ranges::find(file_opened->documents.front().available_operations, "images.alter.volumes"),
              file_opened->documents.front().available_operations.end());
    const auto file_alter = file_images.begin_mutation({file_opened->image_id, file_opened->documents.front().id},
                                                       "owner", file_opened->revision, "op-file-shrunk");
    ASSERT_FALSE(file_alter);
    EXPECT_EQ(file_alter.error().code, "image_integrity_unsafe");
    const auto file_fs = file_images.begin_filesystem_mutation(
        {file_opened->image_id, file_opened->documents.front().source_member_ids.front()}, "owner",
        file_opened->revision, axk::PartitionIndex{0U}, "op-file-fs-shrunk");
    ASSERT_FALSE(file_fs);
    EXPECT_EQ(file_fs.error().code, "image_integrity_unsafe");
}
} // namespace
