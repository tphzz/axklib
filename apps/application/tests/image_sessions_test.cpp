#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/alteration.hpp"
#include "axklib/application/audition_operations.hpp"
#include "axklib/application/image_sessions.hpp"
#include "axklib/application/operation_registry.hpp"
#include "axklib/audio.hpp"
#include "axklib/floppy_catalog_internal.hpp"
#include "axklib/media.hpp"
#include "axklib/writer.hpp"
#include "axklib/writer_internal.hpp"

#include "a3k_test_fixture.hpp"
#include "formats/a_series/sample_editor.hpp"
#include "formats/a_series/session_state.hpp"

namespace {

std::filesystem::path fixture_path() {
    return std::filesystem::path{AXK_SOURCE_ROOT} / "tests" / "fixtures" / "images" / "sampler-authored" /
           "HD00_512_single_sbnk_authored.hds";
}

void write_be32(std::span<std::byte> bytes, std::size_t offset, std::uint32_t value) {
    ASSERT_LE(offset + 4U, bytes.size());
    bytes[offset] = static_cast<std::byte>(value >> 24U);
    bytes[offset + 1U] = static_cast<std::byte>(value >> 16U);
    bytes[offset + 2U] = static_cast<std::byte>(value >> 8U);
    bytes[offset + 3U] = static_cast<std::byte>(value);
}

void write_ascii_field(std::span<std::byte> bytes, std::size_t offset, std::size_t size, std::string_view value) {
    ASSERT_LE(offset + size, bytes.size());
    ASSERT_LE(value.size(), size);
    std::ranges::fill(bytes.subspan(offset, size), std::byte{' '});
    std::ranges::transform(value, bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                           [](char character) { return static_cast<std::byte>(character); });
}

void write_object_file(const std::filesystem::path &path, std::span<const std::byte> payload) {
    std::ofstream output{path, std::ios::binary};
    ASSERT_TRUE(output);
    output.write(reinterpret_cast<const char *>(payload.data()), static_cast<std::streamsize>(payload.size()));
    ASSERT_TRUE(output);
}

void patch_sample_cached_reference(const std::filesystem::path &path, std::uint32_t value) {
    const auto media = axk::open_media(path);
    ASSERT_TRUE(media) << media.error().message;
    const auto *sfs = std::get_if<axk::Container>(&media->storage());
    ASSERT_NE(sfs, nullptr);
    ASSERT_FALSE(sfs->partitions().empty());
    const auto &partition = sfs->partitions().front();
    const auto sample =
        std::ranges::find_if(partition.records, [](const auto &record) { return record.object_type == "SBNK"; });
    ASSERT_NE(sample, partition.records.end());
    ASSERT_EQ(sample->extents.size(), 1U);
    const auto absolute =
        (static_cast<std::uint64_t>(partition.start_sector) +
         static_cast<std::uint64_t>(sample->extents.front().cluster_offset) * partition.sectors_per_cluster) *
            512U +
        0xa0U;
    const std::array bytes{static_cast<char>(value >> 24U), static_cast<char>(value >> 16U),
                           static_cast<char>(value >> 8U), static_cast<char>(value)};
    std::fstream image{path, std::ios::binary | std::ios::in | std::ios::out};
    ASSERT_TRUE(image);
    image.seekp(static_cast<std::streamoff>(absolute));
    image.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    ASSERT_TRUE(image);
}

void patch_program_assignment_name(const std::filesystem::path &path, std::string_view slot, std::size_t ordinal,
                                   std::string_view name) {
    const auto media = axk::open_media(path);
    ASSERT_TRUE(media) << media.error().message;
    const auto *sfs = std::get_if<axk::Container>(&media->storage());
    ASSERT_NE(sfs, nullptr);
    const auto &partition = sfs->partitions().front();
    const auto program = std::ranges::find_if(partition.records, [&](const auto &record) {
        return record.object_type == "PROG" && record.object_name == slot;
    });
    ASSERT_NE(program, partition.records.end());
    ASSERT_EQ(program->extents.size(), 1U);
    const auto absolute =
        (static_cast<std::uint64_t>(partition.start_sector) +
         static_cast<std::uint64_t>(program->extents.front().cluster_offset) * partition.sectors_per_cluster) *
            512U +
        0x120U + ordinal * 0x38U;
    std::array<char, 16U> bytes{};
    std::ranges::fill(bytes, ' ');
    std::ranges::copy(name, bytes.begin());
    std::fstream image{path, std::ios::binary | std::ios::in | std::ios::out};
    ASSERT_TRUE(image);
    image.seekp(static_cast<std::streamoff>(absolute));
    image.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    ASSERT_TRUE(image);
}

void corrupt_fixed_allocation_bitmap_copy(const std::filesystem::path &path) {
    const auto media = axk::open_media(path);
    ASSERT_TRUE(media) << media.error().message;
    const auto *sfs = std::get_if<axk::Container>(&media->storage());
    ASSERT_NE(sfs, nullptr);
    ASSERT_FALSE(sfs->partitions().empty());
    const auto offset = static_cast<std::uint64_t>(sfs->partitions().front().start_sector) * 512U + 2048U;
    std::fstream image{path, std::ios::binary | std::ios::in | std::ios::out};
    ASSERT_TRUE(image);
    image.seekg(static_cast<std::streamoff>(offset));
    char byte{};
    image.read(&byte, 1);
    ASSERT_TRUE(image);
    byte = static_cast<char>(static_cast<unsigned char>(byte) ^ 0x01U);
    image.seekp(static_cast<std::streamoff>(offset));
    image.write(&byte, 1);
    ASSERT_TRUE(image);
}

void patch_sample_window(const std::filesystem::path &path, std::uint32_t first_frame, std::uint32_t frame_count,
                         std::uint32_t loop_start, std::uint32_t loop_length,
                         std::optional<std::array<std::uint32_t, 4>> right_window = std::nullopt,
                         std::uint16_t right_sample_rate = 48'000U) {
    const auto media = axk::open_media(path);
    ASSERT_TRUE(media) << media.error().message;
    const auto *sfs = std::get_if<axk::Container>(&media->storage());
    ASSERT_NE(sfs, nullptr);
    ASSERT_FALSE(sfs->partitions().empty());
    const auto &partition = sfs->partitions().front();
    const auto sample =
        std::ranges::find_if(partition.records, [](const auto &record) { return record.object_type == "SBNK"; });
    ASSERT_NE(sample, partition.records.end());
    ASSERT_EQ(sample->extents.size(), 1U);
    const auto absolute =
        (static_cast<std::uint64_t>(partition.start_sector) +
         static_cast<std::uint64_t>(sample->extents.front().cluster_offset) * partition.sectors_per_cluster) *
        512U;
    std::fstream image{path, std::ios::binary | std::ios::in | std::ios::out};
    ASSERT_TRUE(image);
    const auto write_be32 = [&](std::uint64_t offset, std::uint32_t value) {
        const std::array bytes{static_cast<char>(value >> 24U), static_cast<char>(value >> 16U),
                               static_cast<char>(value >> 8U), static_cast<char>(value)};
        image.seekp(static_cast<std::streamoff>(absolute + offset));
        image.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(image);
    };
    const auto write_be16 = [&](std::uint64_t offset, std::uint16_t value) {
        const std::array bytes{static_cast<char>(value >> 8U), static_cast<char>(value)};
        image.seekp(static_cast<std::streamoff>(absolute + offset));
        image.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(image);
    };
    const auto write_u8 = [&](std::uint64_t offset, std::uint8_t value) {
        image.seekp(static_cast<std::streamoff>(absolute + offset));
        image.put(static_cast<char>(value));
        ASSERT_TRUE(image);
    };
    write_be32(0xe8U, first_frame);
    write_be32(0xf0U, frame_count);
    write_be32(0xf8U, loop_start);
    write_be32(0x100U, loop_length);
    if (right_window) {
        std::array<char, 16> name{};
        constexpr std::string_view wave_name = "sine wave";
        std::ranges::copy(wave_name, name.begin());
        image.seekp(static_cast<std::streamoff>(absolute + 0x88U));
        image.write(name.data(), static_cast<std::streamsize>(name.size()));
        ASSERT_TRUE(image);
        write_be32(0xa4U, 23'797'180U);
        write_u8(0xd7U, 66U);
        write_be16(0xdaU, right_sample_rate);
        write_u8(0xddU, static_cast<std::uint8_t>(-20));
        write_be16(0xe0U, 5'442U);
        write_be32(0xecU, (*right_window)[0]);
        write_be32(0xf4U, (*right_window)[1]);
        write_be32(0xfcU, (*right_window)[2]);
        write_be32(0x104U, (*right_window)[3]);
    }
}

void patch_wave_data_window(const std::filesystem::path &path, std::uint32_t first_frame, std::uint32_t frame_count,
                            std::uint32_t loop_start, std::uint32_t loop_length) {
    const auto media = axk::open_media(path);
    ASSERT_TRUE(media) << media.error().message;
    const auto *sfs = std::get_if<axk::Container>(&media->storage());
    ASSERT_NE(sfs, nullptr);
    ASSERT_FALSE(sfs->partitions().empty());
    const auto &partition = sfs->partitions().front();
    const auto wave_data =
        std::ranges::find_if(partition.records, [](const auto &record) { return record.object_type == "SMPL"; });
    ASSERT_NE(wave_data, partition.records.end());
    ASSERT_EQ(wave_data->extents.size(), 1U);
    const auto absolute =
        (static_cast<std::uint64_t>(partition.start_sector) +
         static_cast<std::uint64_t>(wave_data->extents.front().cluster_offset) * partition.sectors_per_cluster) *
        512U;
    std::fstream image{path, std::ios::binary | std::ios::in | std::ios::out};
    ASSERT_TRUE(image);
    const auto write = [&](std::uint64_t offset, std::uint32_t value) {
        const std::array bytes{static_cast<char>(value >> 24U), static_cast<char>(value >> 16U),
                               static_cast<char>(value >> 8U), static_cast<char>(value)};
        image.seekp(static_cast<std::streamoff>(absolute + offset));
        image.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(image);
    };
    write(0x8eU, first_frame);
    write(0x92U, frame_count);
    write(0x96U, loop_start);
    write(0x9aU, loop_length);
}

std::filesystem::path unique_temp_path(std::string_view prefix) {
    static std::atomic<std::uint64_t> counter{0U};
    std::random_device random;
    return std::filesystem::temp_directory_path() /
           (std::string{prefix} + "-" + std::to_string(random()) + "-" + std::to_string(random()) + "-" +
            std::to_string(counter.fetch_add(1U, std::memory_order_relaxed)));
}

class ImageSessionTest : public testing::Test {
  protected:
    void SetUp() override {
        root_ = unique_temp_path("axklib-image-session-test");
        std::error_code error;
        std::filesystem::remove_all(root_, error);
        std::filesystem::create_directories(root_);
        std::filesystem::copy_file(fixture_path(), root_ / "fixture.hds");
        auto sandbox = axk::app::Sandbox::create({{"workspace", "Workspace", root_, true}});
        ASSERT_TRUE(sandbox) << sandbox.error().message;
        sandbox_ = std::make_unique<axk::app::Sandbox>(std::move(*sandbox));
    }

    void TearDown() override {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
    }

    std::filesystem::path root_;
    std::unique_ptr<axk::app::Sandbox> sandbox_;
};

TEST_F(ImageSessionTest, OpensMetadataOnlySessionAndNeverExposesEngineKeysOrPaths) {
    axk::app::ImageSessionManager sessions{*sandbox_};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(opened->sources.at(0).source.root_id, "workspace");
    EXPECT_EQ(opened->sources.at(0).source.relative_path, "fixture.hds");
    EXPECT_EQ(opened->documents.at(0).format, "sfs");
    EXPECT_EQ(opened->documents.at(0).available_operations,
              (std::vector<std::string>{"images.content",
                                        "images.objects",
                                        "images.relationships",
                                        "images.systemProgramContexts",
                                        "images.validation.issues",
                                        "images.preview",
                                        "auditions.prepare",
                                        "images.package.export",
                                        "images.audio_export",
                                        "images.sequence_export",
                                        "images.volume_package_export",
                                        "images.volume_capacity.inspect",
                                        "images.volume_floppy_export",
                                        "images.media_conversion",
                                        "images.alter.volumes",
                                        "images.alter.partitions",
                                        "images.alter.objects",
                                        "images.package.import",
                                        "images.floppy.import",
                                        "images.deletion.orphans.inspect",
                                        "images.programs.generate.inspect",
                                        "images.programs.generate",
                                        "images.program_assignments.cleanup.inspect",
                                        "images.program_assignments.cleanup"}));
    EXPECT_GT(opened->documents.at(0).object_count, 0U);

    const auto objects = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U);
    ASSERT_TRUE(objects) << objects.error().message;
    ASSERT_FALSE(objects->items.empty());
    for (const auto &object : objects->items) {
        EXPECT_TRUE(object.id.starts_with("object-"));
        EXPECT_EQ(object.id.find(root_.string()), std::string::npos);
        EXPECT_EQ(object.id.find("p0:sfs"), std::string::npos);
    }
    const auto content = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U);
    ASSERT_TRUE(content) << content.error().message;
    ASSERT_FALSE(content->items.empty());
    EXPECT_EQ(content->items.front().kind, "partition");
    EXPECT_EQ(content->items.front().partition_index, 0U);
    const auto media = axk::open_media(root_ / "fixture.hds");
    ASSERT_TRUE(media) << media.error().message;
    const auto *sfs = std::get_if<axk::Container>(&media->storage());
    ASSERT_NE(sfs, nullptr);
    ASSERT_FALSE(sfs->partitions().empty());
    EXPECT_EQ(content->items.front().name, sfs->partitions().front().name);
    EXPECT_NE(content->items.front().display_name, content->items.front().name);
    ASSERT_TRUE(sfs->partitions().front().allocation.free_space);
    ASSERT_TRUE(content->items.front().partition_capacity);
    EXPECT_EQ(content->items.front().partition_capacity->allocated_clusters,
              sfs->partitions().front().allocation.free_space->allocated_cluster_count);
    EXPECT_EQ(content->items.front().partition_capacity->free_clusters,
              sfs->partitions().front().allocation.free_space->free_cluster_count);
    EXPECT_EQ(content->items.front().partition_capacity->cluster_size_bytes,
              sfs->partitions().front().allocation.free_space->cluster_size_bytes);
    for (const auto &item : content->items) {
        EXPECT_TRUE(item.id.starts_with("content-"));
        if (item.object_id) {
            EXPECT_TRUE(item.object_id->starts_with("object-"));
        }
    }
}

TEST_F(ImageSessionTest, RejectsReadsAfterTheOpenedImageChangesExternally) {
    axk::app::ImageSessionManager sessions{*sandbox_};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;

    const auto fixture = root_ / "fixture.hds";
    const auto previous_write_time = std::filesystem::last_write_time(fixture);
    patch_sample_cached_reference(fixture, 0x12345678U);
    std::filesystem::last_write_time(fixture, previous_write_time + std::chrono::seconds{1});

    const auto read =
        sessions.begin_read({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
    ASSERT_FALSE(read);
    EXPECT_EQ(read.error().code, "image_source_changed");
}

TEST_F(ImageSessionTest, RejectsFileMutationAfterTheOpenedImageChangesExternally) {
    axk::app::ImageSessionManager sessions{*sandbox_};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto fixture = root_ / "fixture.hds";
    const auto previous = std::filesystem::last_write_time(fixture);
    patch_sample_cached_reference(fixture, 0x12345678U);
    std::filesystem::last_write_time(fixture, previous + std::chrono::seconds{1});

    const auto mutation =
        sessions.begin_mutation({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
    ASSERT_FALSE(mutation);
    EXPECT_EQ(mutation.error().code, "image_source_changed");
}

TEST_F(ImageSessionTest, VolumeCapacityRequiresOwnedCurrentPhysicalVolumeAndRejectsStaleCache) {
    axk::app::ImageSessionManager sessions{*sandbox_};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto roots = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U);
    ASSERT_TRUE(roots);
    ASSERT_FALSE(roots->items.empty());
    const auto volumes = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U,
                                          std::nullopt, roots->items.front().id);
    ASSERT_TRUE(volumes);
    const auto volume = std::ranges::find_if(volumes->items, [](const auto &item) { return item.kind == "volume"; });
    ASSERT_NE(volume, volumes->items.end());
    const auto first = sessions.volume_capacity({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                opened->revision, volume->id);
    ASSERT_TRUE(first) << first.error().message;
    ASSERT_EQ(first->profiles.size(), 2U);
    const auto cached = sessions.volume_capacity({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                 opened->revision, volume->id);
    ASSERT_TRUE(cached);
    EXPECT_EQ(first->volume_directory, cached->volume_directory);
    EXPECT_EQ(first->profiles[1].minimum_resident_bytes, cached->profiles[1].minimum_resident_bytes);
    EXPECT_FALSE(sessions.volume_capacity({opened->image_id, "document-a-series-source-1"}, "owner-b", opened->revision,
                                          volume->id));
    EXPECT_FALSE(sessions.volume_capacity({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                          opened->revision + 1U, volume->id));
    EXPECT_FALSE(sessions.volume_capacity({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision,
                                          roots->items.front().id));
    const auto fixture = root_ / "fixture.hds";
    const auto previous = std::filesystem::last_write_time(fixture);
    patch_sample_cached_reference(fixture, 0x12345678U);
    std::filesystem::last_write_time(fixture, previous + std::chrono::seconds{1});
    const auto stale = sessions.volume_capacity({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                opened->revision, volume->id);
    ASSERT_FALSE(stale);
    EXPECT_EQ(stale.error().code, "image_source_changed");
}

TEST_F(ImageSessionTest, ReadOnlyMediaCanBeLeasedForPackageExportButNotMutation) {
    auto read_only = axk::app::Sandbox::create({{"library", "Library", root_, false}});
    ASSERT_TRUE(read_only) << read_only.error().message;
    axk::app::ImageSessionManager sessions{*read_only};
    const auto opened = sessions.open({{{"library", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.package.export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.audio_export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.volume_package_export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.volume_floppy_export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.package.import"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.deletion.orphans.inspect"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.programs.generate.inspect"),
              opened->documents.at(0).available_operations.end());

    {
        const auto read =
            sessions.begin_read({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
        ASSERT_TRUE(read) << read.error().message;
        ASSERT_NE(read->reader, nullptr);
        EXPECT_GT(read->reader->size(), 0U);
        ASSERT_NE(read->media, nullptr);
        EXPECT_EQ(read->media->kind(), axk::MediaKind::sfs);
    }
    const auto mutation =
        sessions.begin_mutation({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
    ASSERT_FALSE(mutation);
}

TEST_F(ImageSessionTest, AllocationMetadataMismatchRemainsReadableButCannotBeAltered) {
    corrupt_fixed_allocation_bitmap_copy(root_ / "fixture.hds");
    axk::app::ImageSessionManager sessions{*sandbox_};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;

    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.package.export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.validation.issues"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.alter.volumes"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.package.import"),
              opened->documents.at(0).available_operations.end());

    const auto issues = sessions.validation_issues({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U);
    ASSERT_TRUE(issues) << issues.error().message;
    EXPECT_NE(
        std::ranges::find(issues->items, "SFS_ALLOCATION_BITMAP_COPIES_DIFFER", &axk::app::ImageValidationItem::code),
        issues->items.end());

    {
        const auto read =
            sessions.begin_read({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
        ASSERT_TRUE(read) << read.error().message;
    }
    const auto mutation =
        sessions.begin_mutation({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
    ASSERT_FALSE(mutation);
    EXPECT_EQ(mutation.error().code, "image_integrity_unsafe");
}

TEST_F(ImageSessionTest, OpensReadOnlyAxkObjectDirectoryThroughSandboxHandles) {
    const auto source = axk::open_media(root_ / "fixture.hds");
    ASSERT_TRUE(source) << source.error().message;
    const auto source_objects = source->objects(axk::MediaObjectReadMode::complete);
    ASSERT_TRUE(source_objects) << source_objects.error().message;
    ASSERT_FALSE(source_objects->empty());

    const auto object_directory = root_ / "objects";
    std::filesystem::create_directory(object_directory);
    for (std::size_t index = 0U; index < source_objects->size(); ++index) {
        std::ofstream output{object_directory / std::format("object-{:03}.bin", index), std::ios::binary};
        ASSERT_TRUE(output);
        const auto &payload = (*source_objects)[index].raw_payload;
        output.write(reinterpret_cast<const char *>(payload.data()), static_cast<std::streamsize>(payload.size()));
        ASSERT_TRUE(output);
    }
    {
        std::ofstream support_file{object_directory / "README.TXT"};
        support_file << "support metadata is not a sampler object\n";
    }

    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened =
        sessions.open({{{"workspace", "objects", axk::app::ImageSourceKind::directory}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(opened->sources.at(0).source.kind, axk::app::ImageSourceKind::directory);
    EXPECT_EQ(opened->documents.at(0).format, "axk-object-directory");
    EXPECT_EQ(opened->documents.at(0).object_count, source_objects->size());
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.package.export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.audio_export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.volume_package_export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.volume_floppy_export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.package.import"),
              opened->documents.at(0).available_operations.end());

    const auto content = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U);
    ASSERT_TRUE(content) << content.error().message;
    ASSERT_EQ(content->items.size(), 1U);
    EXPECT_EQ(content->items.front().kind, "volume");
    EXPECT_EQ(content->items.front().name, "Object directory");
    EXPECT_EQ(content->items.front().partition_index, 0U);

    const auto wave_data =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(wave_data) << wave_data.error().message;
    ASSERT_FALSE(wave_data->items.empty());
    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {wave_data->items.front().id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    EXPECT_GT(audition->content_size_bytes, 44U);

    {
        const auto read =
            sessions.begin_read({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
        ASSERT_TRUE(read) << read.error().message;
        EXPECT_EQ(read->media->kind(), axk::MediaKind::axk_object_directory);
    }
    const auto mutation =
        sessions.begin_mutation({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
    ASSERT_FALSE(mutation);
    EXPECT_EQ(mutation.error().code, "image_mutation_unsupported");
}

TEST_F(ImageSessionTest, OpensReadOnlyA3kArchiveWithBrowseAndAuditionCapabilities) {
    axk::app::test::write_a3k_archive(root_ / "fixture.hds", root_ / "archive.a3k");
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "archive.a3k"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(opened->documents.at(0).format, "a3k-archive");
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.package.export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.audio_export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.volume_package_export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.volume_floppy_export"),
              opened->documents.at(0).available_operations.end());
    EXPECT_EQ(std::ranges::find(opened->documents.at(0).available_operations, "images.package.import"),
              opened->documents.at(0).available_operations.end());

    const auto content = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U);
    ASSERT_TRUE(content) << content.error().message;
    ASSERT_EQ(content->items.size(), 1U);
    EXPECT_EQ(content->items.front().kind, "volume");
    EXPECT_EQ(content->items.front().display_name, "Archive Volume");
    EXPECT_EQ(content->items.front().partition_index, 0U);
    EXPECT_EQ(content->items.front().volume_directory_id, 1U);

    const auto wave_data =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(wave_data) << wave_data.error().message;
    ASSERT_FALSE(wave_data->items.empty());
    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {wave_data->items.front().id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    EXPECT_GT(audition->content_size_bytes, 44U);

    {
        const auto read =
            sessions.begin_read({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
        ASSERT_TRUE(read) << read.error().message;
        EXPECT_EQ(read->media->kind(), axk::MediaKind::a3k_archive);
    }
    const auto mutation =
        sessions.begin_mutation({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
    ASSERT_FALSE(mutation);
    EXPECT_EQ(mutation.error().code, "image_mutation_unsupported");
}

TEST_F(ImageSessionTest, OpensCatalogedFoldersAsAnOrderedSetAndAttachesAllLaterObjects) {
    const auto source = axk::open_media(root_ / "fixture.hds");
    ASSERT_TRUE(source);
    const auto objects = source->objects(axk::MediaObjectReadMode::complete);
    ASSERT_TRUE(objects);
    const auto wave = std::ranges::find_if(
        *objects, [](const auto &object) { return object.decoded.header.type == axk::ObjectType::smpl; });
    ASSERT_NE(wave, objects->end());
    const auto header_size = wave->decoded.header.header_size;
    const auto total = wave->decoded.header.payload_bytes_0x1c;
    ASSERT_GT(total, 4U);
    for (std::uint16_t index = 1U; index <= 3U; ++index) {
        const auto folder = root_ / "catalog-set" / std::format("disk{}", index);
        std::filesystem::create_directories(folder);
        std::vector<axk::YamahaFloppyCatalogEntry> entries{{1U, index == 3U ? "\\A3000E.SYM" : "\\A3000F.SYM"}};
        write_object_file(folder / "MARKER__.001", {});
        const auto start = (total / 3U) * static_cast<std::uint32_t>(index - 1U);
        const auto count = index == 3U ? total - start : total / 3U;
        std::vector<std::byte> segment(wave->raw_payload.begin(), wave->raw_payload.begin() + header_size);
        segment.insert(segment.end(), wave->raw_payload.begin() + header_size + start,
                       wave->raw_payload.begin() + header_size + start + count);
        write_be32(segment, 0x20U, count);
        write_be32(segment, 0x24U, start);
        write_object_file(folder / "WAVE____.002", segment);
        entries.push_back({2U, std::format(R"(\SMPL\WAVE            {:02})", index)});
        if (index == 3U) {
            for (const auto &object : *objects) {
                if (object.key == wave->key)
                    continue;
                const auto slot = static_cast<std::uint16_t>(entries.size() + 1U);
                write_object_file(folder / std::format("OBJECT__.{:03}", slot), object.raw_payload);
                entries.push_back({slot, "\\" + object.decoded.header.raw_type + "\\" + object.decoded.header.name});
            }
        }
        const std::vector<std::string> categories{"\\OTHERS", "\\SMPL", "\\SBNK", "\\SBAC", "\\PROG", "\\SEQU"};
        const auto catalog =
            axk::detail::encode_yamaha_floppy_catalog(std::format("CATALOG SET   {:02}", index), entries, categories);
        ASSERT_TRUE(catalog) << catalog.error().message;
        write_object_file(folder / "YAMAHA.SYM", *catalog);
    }
    axk::app::ImageSessionManager sessions{*sandbox_};
    const auto opened =
        sessions.open({{{"workspace", "catalog-set/disk1", axk::app::ImageSourceKind::directory}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_TRUE(opened->documents.at(0).floppy_set);
    EXPECT_EQ(opened->documents.at(0).floppy_set->status, axk::app::ImageFloppySetStatus::incomplete);
    EXPECT_EQ(opened->documents.at(0).floppy_set->next_required_index, 2U);
    const auto attach = [&](const axk::app::ImageSessionSummary &summary, std::string path) {
        return sessions.attach_companions({summary.image_id, "document-a-series-source-1"}, "owner-a", summary.revision,
                                          {axk::app::CompanionSelectionKind::sources,
                                           {{"workspace", std::move(path), axk::app::ImageSourceKind::directory}}});
    };
    const auto skipped = attach(*opened, "catalog-set/disk3");
    ASSERT_FALSE(skipped);
    EXPECT_EQ(sessions.inspect(opened->image_id, "owner-a")->revision, opened->revision);
    const auto second = attach(*opened, "catalog-set/disk2");
    ASSERT_TRUE(second) << second.error().message;
    EXPECT_EQ(second->documents.at(0).floppy_set->next_required_index, 3U);
    const auto complete = attach(*second, "catalog-set/disk3");
    ASSERT_TRUE(complete) << complete.error().message;
    EXPECT_EQ(complete->documents.at(0).floppy_set->status, axk::app::ImageFloppySetStatus::complete);
    EXPECT_FALSE(complete->documents.at(0).floppy_set->next_required_index);
    EXPECT_EQ(complete->documents.at(0).floppy_set->members.size(), 3U);
    {
        const auto read =
            sessions.begin_read({complete->image_id, "document-a-series-source-1"}, "owner-a", complete->revision);
        ASSERT_TRUE(read);
        const auto all = read->media->objects(axk::MediaObjectReadMode::complete);
        ASSERT_TRUE(all);
        EXPECT_EQ(all->size(), objects->size());
        for (const auto &object : *all) {
            const auto original = std::ranges::find_if(*objects, [&](const auto &candidate) {
                return candidate.decoded.header.type == object.decoded.header.type &&
                       candidate.decoded.header.name == object.decoded.header.name;
            });
            ASSERT_NE(original, objects->end());
            EXPECT_EQ(object.raw_payload, original->raw_payload);
        }
    }
    EXPECT_FALSE(attach(*complete, "catalog-set/disk2"));
    const auto later =
        sessions.open({{{"workspace", "catalog-set/disk3", axk::app::ImageSourceKind::directory}}, {}}, "owner-a");
    ASSERT_TRUE(later);
    EXPECT_EQ(later->documents.at(0).floppy_set->next_required_index, 1U);
    const auto nearby =
        sessions.attach_companions({later->image_id, "document-a-series-source-1"}, "owner-a", later->revision,
                                   {axk::app::CompanionSelectionKind::immediate_siblings, {}});
    ASSERT_TRUE(nearby) << nearby.error().message;
    EXPECT_EQ(nearby->documents.at(0).floppy_set->status, axk::app::ImageFloppySetStatus::complete);
    std::filesystem::copy(root_ / "catalog-set/disk2", root_ / "catalog-set/duplicate",
                          std::filesystem::copy_options::recursive);
    const auto ambiguous =
        sessions.open({{{"workspace", "catalog-set/disk1", axk::app::ImageSourceKind::directory}}, {}}, "owner-a");
    ASSERT_TRUE(ambiguous);
    const auto rejected =
        sessions.attach_companions({ambiguous->image_id, "document-a-series-source-1"}, "owner-a", ambiguous->revision,
                                   {axk::app::CompanionSelectionKind::immediate_siblings, {}});
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, "companion_ambiguous");
}

TEST_F(ImageSessionTest, RawFloppySetOpenParityHandlesFinalDiskNearbySearchAmbiguityAndSingleGates) {
    const auto source = axk::open_media(root_ / "fixture.hds");
    ASSERT_TRUE(source);
    const auto objects = source->objects(axk::MediaObjectReadMode::complete);
    ASSERT_TRUE(objects);
    const auto wave = std::ranges::find_if(
        *objects, [](const auto &object) { return object.decoded.header.type == axk::ObjectType::smpl; });
    ASSERT_NE(wave, objects->end());
    const auto header_size = wave->decoded.header.header_size;
    const auto total = wave->decoded.header.payload_bytes_0x1c;
    ASSERT_GT(total, 4U);
    const auto first_size = total / 2U;
    const auto second_size = total - first_size;

    auto write_raw_disk = [&](const std::filesystem::path &path, std::uint16_t index, bool final_disk,
                              std::string set_name, std::string_view wave_name, bool ordinary = false) {
        axk::detail::PreparedMediaImage image;
        if (ordinary) {
            auto payload = wave->raw_payload;
            write_ascii_field(payload, 0x32U, 16U, wave_name);
            const auto physical = axk::detail::yamaha_floppy_physical_filename(wave_name, 2U);
            ASSERT_TRUE(physical) << physical.error().message;
            image.objects.emplace_back(axk::ObjectType::smpl, std::string{wave_name}, std::move(payload));
            image.objects.back().fat_filename = *physical;
            image.retained_files.push_back({"A3000_SY.001", {}});
            image.floppy_catalog = axk::YamahaFloppyCatalog{
                set_name + "01",
                {{1U, R"(\A3000.SYM)"}, {2U, std::format(R"(\SMPL\{:<16})", wave_name.substr(0U, 16U))}},
                {"\\OTHERS", "\\SMPL"}};
        } else {
            const auto start = index == 1U ? 0U : first_size;
            const auto count = index == 1U ? first_size : second_size;
            std::vector<std::byte> segment(wave->raw_payload.begin(), wave->raw_payload.begin() + header_size);
            segment.insert(segment.end(), wave->raw_payload.begin() + header_size + start,
                           wave->raw_payload.begin() + header_size + start + count);
            write_ascii_field(segment, 0x32U, 16U, wave_name);
            write_be32(segment, 0x20U, count);
            write_be32(segment, 0x24U, start);
            const auto physical = axk::detail::yamaha_floppy_physical_filename(wave_name, 2U);
            ASSERT_TRUE(physical) << physical.error().message;
            image.objects.emplace_back(axk::ObjectType::smpl, std::string{wave_name}, std::move(segment));
            image.objects.back().fat_filename = *physical;
            image.retained_files.push_back({final_disk ? "A3000E_S.001" : "A3000F_S.001", {}});
            image.floppy_catalog =
                axk::YamahaFloppyCatalog{set_name + std::format("{:02}", index),
                                         {{1U, final_disk ? R"(\A3000E.SYM)" : R"(\A3000F.SYM)"},
                                          {2U, std::format(R"(\SMPL\{:<16}{:02})", wave_name.substr(0U, 16U), index)}},
                                         {"\\OTHERS", "\\SMPL"}};
        }
        const auto built = axk::detail::build_fat12_image(image, {});
        ASSERT_TRUE(built) << built.error().message;
        std::filesystem::create_directories(path.parent_path());
        write_object_file(path, *built);
    };

    const std::string blank(14U, ' ');
    write_raw_disk(root_ / "raw-set/setA_1.ima", 1U, false, blank, "SET_A_WAVE");
    write_raw_disk(root_ / "raw-set/setA_2.ima", 2U, true, blank, "SET_A_WAVE");
    write_raw_disk(root_ / "raw-set/setB_1.ima", 1U, false, blank, "SET_B_WAVE");
    write_raw_disk(root_ / "raw-set/setB_2.ima", 2U, true, blank, "SET_B_WAVE");
    write_raw_disk(root_ / "raw-set/solo.ima", 1U, true, "SOLO DISK     ", "SOLO_WAVE", true);

    axk::app::ImageSessionManager sessions{*sandbox_};

    // 1. Opening raw Disk 2 (FINAL) reports next_required_index == 1 and IMMEDIATE_SIBLINGS attaches only Set A Disk 1.
    const auto opened = sessions.open({{{"workspace", "raw-set/setA_2.ima"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_TRUE(opened->documents.at(0).floppy_set);
    EXPECT_EQ(opened->documents.at(0).floppy_set->status, axk::app::ImageFloppySetStatus::incomplete);
    EXPECT_EQ(opened->documents.at(0).floppy_set->next_required_index, 1U);
    EXPECT_TRUE(opened->documents.at(0).companions.can_attach);
    EXPECT_TRUE(opened->documents.at(0).companions.can_search_nearby);
    const auto nearby =
        sessions.attach_companions({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision,
                                   {axk::app::CompanionSelectionKind::immediate_siblings, {}});
    ASSERT_TRUE(nearby) << nearby.error().message;
    EXPECT_EQ(nearby->documents.at(0).floppy_set->status, axk::app::ImageFloppySetStatus::complete);
    EXPECT_FALSE(nearby->documents.at(0).companions.can_attach);
    EXPECT_FALSE(nearby->documents.at(0).companions.can_search_nearby);
    ASSERT_EQ(nearby->documents.at(0).companion_sources.size(), 1U);
    EXPECT_EQ(nearby->documents.at(0).companion_sources.at(0).relative_path, "raw-set/setA_1.ima");

    // 2. Standalone ordinary floppy reports can_attach == false and can_search_nearby == false.
    const auto solo = sessions.open({{{"workspace", "raw-set/solo.ima"}}, {}}, "owner-a");
    ASSERT_TRUE(solo) << solo.error().message;
    ASSERT_TRUE(solo->documents.at(0).floppy_set);
    EXPECT_EQ(solo->documents.at(0).floppy_set->status, axk::app::ImageFloppySetStatus::single);
    EXPECT_FALSE(solo->documents.at(0).companions.can_attach);
    EXPECT_FALSE(solo->documents.at(0).companions.can_search_nearby);

    // 3. Duplicate Disk 1 in same folder triggers companion_ambiguous without mutating session.
    std::filesystem::copy_file(root_ / "raw-set/setA_1.ima", root_ / "raw-set/setA_1_copy.ima");
    const auto ambig_open = sessions.open({{{"workspace", "raw-set/setA_2.ima"}}, {}}, "owner-a");
    ASSERT_TRUE(ambig_open) << ambig_open.error().message;
    const auto ambig_attach =
        sessions.attach_companions({ambig_open->image_id, "document-a-series-source-1"}, "owner-a",
                                   ambig_open->revision, {axk::app::CompanionSelectionKind::immediate_siblings, {}});
    ASSERT_FALSE(ambig_attach);
    EXPECT_EQ(ambig_attach.error().code, "companion_ambiguous");
}

TEST_F(ImageSessionTest, AttachesSelectedOrNearbyCompanionSegmentsOnlyOnRequest) {
    const auto source = axk::open_media(root_ / "fixture.hds");
    ASSERT_TRUE(source) << source.error().message;
    const auto source_objects = source->objects(axk::MediaObjectReadMode::complete);
    ASSERT_TRUE(source_objects) << source_objects.error().message;
    const auto wave_data = std::ranges::find_if(
        *source_objects, [](const auto &object) { return object.decoded.header.raw_type == "SMPL"; });
    ASSERT_NE(wave_data, source_objects->end());
    const auto decoded = axk::decode_object(wave_data->raw_payload);
    ASSERT_TRUE(decoded) << decoded.error().message;
    ASSERT_GT(decoded->header.payload_bytes_0x1c, 2U);

    const auto disk_set = root_ / "disk-set";
    const auto first_disk = disk_set / "DISK1";
    const auto second_disk = disk_set / "DISK2";
    std::filesystem::create_directories(first_disk);
    std::filesystem::create_directories(second_disk);
    const auto header_size = decoded->header.header_size;
    const auto first_size = decoded->header.payload_bytes_0x1c / 2U;
    const auto second_size = decoded->header.payload_bytes_0x1c - first_size;
    std::vector<std::byte> first_segment(wave_data->raw_payload.begin(),
                                         wave_data->raw_payload.begin() + static_cast<std::ptrdiff_t>(header_size));
    first_segment.insert(first_segment.end(), wave_data->raw_payload.begin() + static_cast<std::ptrdiff_t>(header_size),
                         wave_data->raw_payload.begin() + static_cast<std::ptrdiff_t>(header_size + first_size));
    write_be32(first_segment, 0x20U, first_size);
    write_be32(first_segment, 0x24U, 0U);
    std::vector<std::byte> second_segment(wave_data->raw_payload.begin(),
                                          wave_data->raw_payload.begin() + static_cast<std::ptrdiff_t>(header_size));
    second_segment.insert(
        second_segment.end(), wave_data->raw_payload.begin() + static_cast<std::ptrdiff_t>(header_size + first_size),
        wave_data->raw_payload.begin() + static_cast<std::ptrdiff_t>(header_size + first_size + second_size));
    write_be32(second_segment, 0x20U, second_size);
    write_be32(second_segment, 0x24U, first_size);
    write_object_file(first_disk / "SMP_TEST.001", first_segment);
    write_object_file(second_disk / "SMP_TEST.001", second_segment);

    axk::app::PathReservationCoordinator reservations;
    axk::app::ImageSessionManager sessions{
        *sandbox_, 3U, 64U, std::chrono::minutes{15}, std::chrono::steady_clock::now, &reservations};
    const auto complete =
        sessions.open({{{"workspace", "disk-set", axk::app::ImageSourceKind::directory}}, {}}, "owner-a");
    ASSERT_TRUE(complete) << complete.error().message;
    const auto complete_objects =
        sessions.objects({complete->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(complete_objects) << complete_objects.error().message;
    ASSERT_EQ(complete_objects->items.size(), 1U);
    const auto audition = sessions.prepare_audition({complete->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {complete_objects->items.front().id}, complete->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    EXPECT_GT(audition->content_size_bytes, 44U);
    ASSERT_TRUE(sessions.close(complete->image_id, "owner-a"));

    const auto incomplete =
        sessions.open({{{"workspace", "disk-set/DISK2", axk::app::ImageSourceKind::directory}}, {}}, "owner-a");
    ASSERT_TRUE(incomplete) << incomplete.error().message;
    EXPECT_TRUE(incomplete->documents.at(0).companion_sources.empty());
    const auto sibling_objects =
        sessions.objects({incomplete->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(sibling_objects) << sibling_objects.error().message;
    ASSERT_EQ(sibling_objects->items.size(), 1U);
    const auto object_id = sibling_objects->items.front().id;
    const auto rejected = sessions.prepare_audition({incomplete->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {object_id}, incomplete->revision);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, "companion_disks_required");
    EXPECT_NE(rejected.error().message.find("Add extracted companion disk folders"), std::string::npos);
    EXPECT_TRUE(reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "disk-set/DISK1/SMP_TEST.001"}, axk::app::PathAccessMode::exclusive}));

    const auto no_match = sessions.attach_companions(
        {incomplete->image_id, "document-a-series-source-1"}, "owner-a", incomplete->revision,
        {axk::app::CompanionSelectionKind::sources,
         {{"workspace", "disk-set/DISK2", axk::app::ImageSourceKind::directory}}});
    ASSERT_FALSE(no_match);
    EXPECT_EQ(no_match.error().code, "companion_segment_not_found");
    const auto unchanged = sessions.inspect(incomplete->image_id, "owner-a");
    ASSERT_TRUE(unchanged) << unchanged.error().message;
    EXPECT_EQ(unchanged->revision, incomplete->revision);

    const auto attached = sessions.attach_companions(
        {incomplete->image_id, "document-a-series-source-1"}, "owner-a", incomplete->revision,
        {axk::app::CompanionSelectionKind::sources,
         {{"workspace", "disk-set/DISK1", axk::app::ImageSourceKind::directory}}});
    ASSERT_TRUE(attached) << attached.error().message;
    EXPECT_EQ(attached->image_id, incomplete->image_id);
    EXPECT_EQ(attached->revision, incomplete->revision + 1U);
    EXPECT_EQ(
        attached->documents.at(0).companion_sources,
        (std::vector<axk::app::ImageSourceRef>{{"workspace", "disk-set/DISK1", axk::app::ImageSourceKind::directory}}));
    const auto refreshed_objects =
        sessions.objects({attached->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(refreshed_objects) << refreshed_objects.error().message;
    ASSERT_EQ(refreshed_objects->items.size(), 1U);
    EXPECT_EQ(refreshed_objects->items.front().id, object_id);
    const auto sibling_audition =
        sessions.prepare_audition({attached->image_id, "document-a-series-source-1"}, "owner-a",
                                  {refreshed_objects->items.front().id}, attached->revision);
    ASSERT_TRUE(sibling_audition) << sibling_audition.error().message;
    EXPECT_GT(sibling_audition->content_size_bytes, 44U);
    EXPECT_FALSE(reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "disk-set/DISK1/SMP_TEST.001"}, axk::app::PathAccessMode::exclusive}));
    const auto stale =
        sessions.attach_companions({attached->image_id, "document-a-series-source-1"}, "owner-a", incomplete->revision,
                                   {axk::app::CompanionSelectionKind::immediate_siblings, {}});
    ASSERT_FALSE(stale);
    EXPECT_EQ(stale.error().code, "image_revision_stale");
    ASSERT_TRUE(sessions.close(attached->image_id, "owner-a"));
    EXPECT_TRUE(reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "disk-set/DISK1/SMP_TEST.001"}, axk::app::PathAccessMode::exclusive}));

    const auto nearby =
        sessions.open({{{"workspace", "disk-set/DISK2", axk::app::ImageSourceKind::directory}}, {}}, "owner-a");
    ASSERT_TRUE(nearby) << nearby.error().message;
    const auto nearby_attached =
        sessions.attach_companions({nearby->image_id, "document-a-series-source-1"}, "owner-a", nearby->revision,
                                   {axk::app::CompanionSelectionKind::immediate_siblings, {}});
    ASSERT_TRUE(nearby_attached) << nearby_attached.error().message;
    EXPECT_EQ(
        nearby_attached->documents.at(0).companion_sources,
        (std::vector<axk::app::ImageSourceRef>{{"workspace", "disk-set/DISK1", axk::app::ImageSourceKind::directory}}));
}

TEST_F(ImageSessionTest, AttachesACompleteMissingStereoLaneAlongsideContinuationSegments) {
    const auto source = axk::open_media(root_ / "fixture.hds");
    ASSERT_TRUE(source) << source.error().message;
    const auto source_objects = source->objects(axk::MediaObjectReadMode::complete);
    ASSERT_TRUE(source_objects) << source_objects.error().message;
    const auto wave_data = std::ranges::find_if(
        *source_objects, [](const auto &object) { return object.decoded.header.raw_type == "SMPL"; });
    const auto sample = std::ranges::find_if(
        *source_objects, [](const auto &object) { return object.decoded.header.raw_type == "SBNK"; });
    ASSERT_NE(wave_data, source_objects->end());
    ASSERT_NE(sample, source_objects->end());

    constexpr std::string_view left_name = "COMPANION LEFT";
    constexpr std::string_view right_name = "COMPANION RIGHT";
    constexpr std::string_view unrelated_name = "UNRELATED WAVE";
    constexpr std::uint32_t left_reference = 0x01020304U;
    constexpr std::uint32_t right_reference = 0x05060708U;
    constexpr std::uint32_t unrelated_reference = 0x090a0b0cU;
    auto left_wave_data = wave_data->raw_payload;
    auto right_wave_data = wave_data->raw_payload;
    auto unrelated_wave_data = wave_data->raw_payload;
    auto stereo_sample = sample->raw_payload;
    write_ascii_field(left_wave_data, 0x32U, 16U, left_name);
    write_be32(left_wave_data, 0x78U, left_reference);
    write_ascii_field(right_wave_data, 0x32U, 16U, right_name);
    write_be32(right_wave_data, 0x78U, right_reference);
    write_ascii_field(unrelated_wave_data, 0x32U, 16U, unrelated_name);
    write_be32(unrelated_wave_data, 0x78U, unrelated_reference);
    write_ascii_field(stereo_sample, 0x78U, 16U, left_name);
    write_ascii_field(stereo_sample, 0x88U, 16U, right_name);
    write_be32(stereo_sample, 0xa0U, left_reference);
    write_be32(stereo_sample, 0xa4U, right_reference);
    for (const auto &[left_offset, right_offset] : std::array{std::pair{0xe8U, 0xecU}, std::pair{0xf0U, 0xf4U},
                                                              std::pair{0xf8U, 0xfcU}, std::pair{0x100U, 0x104U}}) {
        std::ranges::copy_n(stereo_sample.begin() + static_cast<std::ptrdiff_t>(left_offset), 4U,
                            stereo_sample.begin() + static_cast<std::ptrdiff_t>(right_offset));
    }
    const auto decoded_sample = axk::decode_object(stereo_sample);
    ASSERT_TRUE(decoded_sample) << decoded_sample.error().message;
    const auto *decoded_sbnk = std::get_if<axk::CurrentSbnk>(&decoded_sample->payload);
    ASSERT_NE(decoded_sbnk, nullptr);
    ASSERT_TRUE(decoded_sbnk->right);
    EXPECT_EQ(decoded_sbnk->left.wave_data_name, left_name);
    EXPECT_EQ(decoded_sbnk->right->wave_data_name, right_name);

    const auto decoded_wave_data = axk::decode_object(left_wave_data);
    ASSERT_TRUE(decoded_wave_data) << decoded_wave_data.error().message;
    const auto header_size = decoded_wave_data->header.header_size;
    const auto first_size = decoded_wave_data->header.payload_bytes_0x1c / 2U;
    const auto second_size = decoded_wave_data->header.payload_bytes_0x1c - first_size;
    std::vector<std::byte> first_segment(left_wave_data.begin(),
                                         left_wave_data.begin() + static_cast<std::ptrdiff_t>(header_size));
    first_segment.insert(first_segment.end(), left_wave_data.begin() + static_cast<std::ptrdiff_t>(header_size),
                         left_wave_data.begin() + static_cast<std::ptrdiff_t>(header_size + first_size));
    write_be32(first_segment, 0x20U, first_size);
    write_be32(first_segment, 0x24U, 0U);
    std::vector<std::byte> second_segment(left_wave_data.begin(),
                                          left_wave_data.begin() + static_cast<std::ptrdiff_t>(header_size));
    second_segment.insert(second_segment.end(),
                          left_wave_data.begin() + static_cast<std::ptrdiff_t>(header_size + first_size),
                          left_wave_data.begin() + static_cast<std::ptrdiff_t>(header_size + first_size + second_size));
    write_be32(second_segment, 0x20U, second_size);
    write_be32(second_segment, 0x24U, first_size);

    const auto disk_set = root_ / "stereo-disk-set";
    const auto first_disk = disk_set / "DISK1";
    const auto second_disk = disk_set / "DISK2";
    std::filesystem::create_directories(first_disk);
    std::filesystem::create_directories(second_disk);
    write_object_file(first_disk / "SAMPLE.003", stereo_sample);
    write_object_file(first_disk / "LEFT.001", first_segment);
    write_object_file(second_disk / "LEFT-CONTINUATION.009", second_segment);
    write_object_file(second_disk / "RIGHT.002", right_wave_data);
    write_object_file(second_disk / "UNRELATED.004", unrelated_wave_data);

    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened =
        sessions.open({{{"workspace", "stereo-disk-set/DISK1", axk::app::ImageSourceKind::directory}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto samples =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(samples) << samples.error().message;
    ASSERT_EQ(samples->items.size(), 1U);
    const auto rejected = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {samples->items.front().id}, opened->revision);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, "companion_disks_required");

    const auto attached =
        sessions.attach_companions({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision,
                                   {axk::app::CompanionSelectionKind::sources,
                                    {{"workspace", "stereo-disk-set/DISK2", axk::app::ImageSourceKind::directory}}});
    ASSERT_TRUE(attached) << attached.error().message;
    const auto attached_wave_data =
        sessions.objects({attached->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(attached_wave_data) << attached_wave_data.error().message;
    EXPECT_EQ(attached_wave_data->items.size(), 2U);
    const auto audition = sessions.prepare_audition({attached->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {samples->items.front().id}, attached->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    ASSERT_EQ(audition->clips.size(), 1U);
    EXPECT_EQ(audition->clips.front().lanes.size(), 2U);
    EXPECT_GT(audition->content_size_bytes, 44U);
}

TEST_F(ImageSessionTest, ReportsCompleteStoredObjectSize) {
    const auto media = axk::open_media(root_ / "fixture.hds");
    ASSERT_TRUE(media) << media.error().message;
    const auto inventory = axk::build_media_inventory(*media, axk::MediaObjectReadMode::decoded_metadata);
    ASSERT_TRUE(inventory) << inventory.error().message;
    const auto catalog_object = std::ranges::find_if(
        inventory->catalog.objects, [](const auto &item) { return item.object.header.raw_type == "SMPL"; });
    ASSERT_NE(catalog_object, inventory->catalog.objects.end());
    const auto descriptor =
        std::ranges::find(inventory->objects, catalog_object->key, &axk::MediaObjectDescriptor::key);
    ASSERT_NE(descriptor, inventory->objects.end());

    axk::app::ImageSessionManager sessions{*sandbox_};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U, std::nullopt, "SMPL");
    ASSERT_TRUE(objects) << objects.error().message;
    const auto object =
        std::ranges::find(objects->items, catalog_object->object.header.name, &axk::app::ImageObjectItem::name);
    ASSERT_NE(object, objects->items.end());
    EXPECT_EQ(object->stored_size_bytes, descriptor->size);
    ASSERT_TRUE(object->waveform);
    const auto *decoded_wave_data = std::get_if<axk::CurrentSmpl>(&catalog_object->object.payload);
    ASSERT_NE(decoded_wave_data, nullptr);
    EXPECT_EQ(object->waveform->embedded_container_name, decoded_wave_data->embedded_container_name.value);
}

TEST_F(ImageSessionTest, PlansOpaqueIdDeletionWithOptionalWaveDataCleanup) {
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto samples =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(samples) << samples.error().message;
    const auto sample = std::ranges::find(samples->items, "sine wave", &axk::app::ImageObjectItem::name);
    ASSERT_NE(sample, samples->items.end());

    const auto inspected = sessions.plan_deletion({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                  opened->revision, {sample->id}, {}, {});

    ASSERT_TRUE(inspected) << inspected.error().message;
    EXPECT_TRUE(inspected->inspection.can_apply);
    EXPECT_EQ(inspected->inspection.target_object_ids, std::vector<std::string>{sample->id});
    EXPECT_TRUE(inspected->inspection.referrer_object_ids.empty());
    EXPECT_TRUE(inspected->inspection.cleanup_object_ids.empty());
    ASSERT_EQ(inspected->manifest.operations.size(), 1U);
    EXPECT_TRUE(std::holds_alternative<axk::DeleteSampleOperation>(inspected->manifest.operations.front().data));
    const auto optional_wave = std::ranges::find(inspected->inspection.impacts, std::string{"SMPL"},
                                                 &axk::app::ImageObjectDeletionImpact::object_type);
    ASSERT_NE(optional_wave, inspected->inspection.impacts.end());
    EXPECT_EQ(optional_wave->status, "OPTIONAL");
    EXPECT_FALSE(optional_wave->selected);

    const auto selected = sessions.plan_deletion({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                 opened->revision, {sample->id}, {}, {optional_wave->object_id});
    ASSERT_TRUE(selected) << selected.error().message;
    ASSERT_EQ(selected->manifest.operations.size(), 2U);
    EXPECT_GT(selected->inspection.estimated_freed_bytes, 0U);

    const auto stale = sessions.plan_deletion({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                              opened->revision + 1U, {sample->id}, {}, {});
    ASSERT_FALSE(stale);
    EXPECT_EQ(stale.error().code, "image_revision_stale");
}

TEST_F(ImageSessionTest, DiscoversOnlyConfirmedUnreferencedWaveDataWithinTheRequestedVolume) {
    axk::app::ImageSessionManager source_sessions{*sandbox_, 2U, 64U};
    const auto source = source_sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(source) << source.error().message;
    const auto samples =
        source_sessions.objects({source->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(samples) << samples.error().message;
    const auto sample = std::ranges::find(samples->items, "sine wave", &axk::app::ImageObjectItem::name);
    ASSERT_NE(sample, samples->items.end());
    const auto deletion = source_sessions.plan_deletion({source->image_id, "document-a-series-source-1"}, "owner-a",
                                                        source->revision, {sample->id}, {}, {});
    ASSERT_TRUE(deletion) << deletion.error().message;
    ASSERT_TRUE(deletion->inspection.can_apply);
    ASSERT_TRUE(source_sessions.close(source->image_id, "owner-a"));
    const auto altered = axk::alter_hds(root_ / "fixture.hds", deletion->manifest, root_ / "orphan.hds");
    ASSERT_TRUE(altered) << altered.error().message;

    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "orphan.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_NE(std::ranges::find(opened->documents.at(0).available_operations, "images.deletion.orphans.inspect"),
              opened->documents.at(0).available_operations.end());
    const auto roots = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U);
    ASSERT_TRUE(roots) << roots.error().message;
    ASSERT_EQ(roots->items.size(), 1U);
    const auto volumes = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U,
                                          std::nullopt, roots->items.front().id);
    ASSERT_TRUE(volumes) << volumes.error().message;
    const auto volume = std::ranges::find(volumes->items, "volume", &axk::app::ImageContentItem::kind);
    ASSERT_NE(volume, volumes->items.end());

    const auto inspection = sessions.inspect_wave_data_orphans({opened->image_id, "document-a-series-source-1"},
                                                               "owner-a", opened->revision, volume->id, 1024U);
    ASSERT_TRUE(inspection) << inspection.error().message;
    EXPECT_EQ(inspection->image_id, opened->image_id);
    EXPECT_EQ(inspection->revision, opened->revision);
    EXPECT_EQ(inspection->content_scope_id, volume->id);
    EXPECT_EQ(inspection->total_candidate_count, 1U);
    ASSERT_EQ(inspection->candidates.size(), 1U);
    EXPECT_EQ(inspection->candidates.front().object_type, "SMPL");
    EXPECT_EQ(inspection->candidates.front().object_name, "sine wave");
    EXPECT_TRUE(inspection->candidates.front().object_id.starts_with("object-"));
    EXPECT_GT(inspection->candidates.front().stored_size_bytes, 0U);
    EXPECT_GT(inspection->candidates.front().recoverable_bytes, 0U);
    EXPECT_GT(inspection->candidates.front().recoverable_clusters, 0U);

    const auto stale = sessions.inspect_wave_data_orphans({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                          opened->revision + 1U, volume->id, 1024U);
    ASSERT_FALSE(stale);
    EXPECT_EQ(stale.error().code, "image_revision_stale");
    const auto partition = sessions.inspect_wave_data_orphans(
        {opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision, roots->items.front().id, 1024U);
    ASSERT_FALSE(partition);
    EXPECT_EQ(partition.error().code, "content_scope_invalid");
}

TEST_F(ImageSessionTest, HoldsPathReservationFromBeforeOpenUntilClose) {
    axk::app::PathReservationCoordinator reservations;
    axk::app::ImageSessionManager sessions{
        *sandbox_, 4U, 100U, std::chrono::minutes{15}, std::chrono::steady_clock::now, &reservations};
    auto mutation = reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "fixture.hds"}, axk::app::PathAccessMode::exclusive});
    ASSERT_TRUE(mutation) << mutation.error().message;
    const auto blocked = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_FALSE(blocked);
    EXPECT_EQ(blocked.error().code, "entry_in_use");
    mutation = {};

    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_FALSE(
        reservations.try_acquire(axk::app::PathAccess{{"workspace", ""}, axk::app::PathAccessMode::exclusive}));
    ASSERT_TRUE(sessions.close(opened->image_id, "owner-a"));
    EXPECT_TRUE(reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "fixture.hds"}, axk::app::PathAccessMode::exclusive}));
}

TEST_F(ImageSessionTest, MutationAdmissionUpgradesAndAbortRestoresTheSessionLease) {
    axk::app::PathReservationCoordinator reservations;
    axk::app::ImageSessionManager sessions{
        *sandbox_, 4U, 100U, std::chrono::minutes{15}, std::chrono::steady_clock::now, &reservations};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(opened->revision, 1U);
    const auto mutation =
        sessions.begin_mutation({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
    ASSERT_TRUE(mutation) << mutation.error().message;
    EXPECT_FALSE(
        reservations.try_acquire(axk::app::PathAccess{{"workspace", "fixture.hds"}, axk::app::PathAccessMode::shared}));
    const auto closed = sessions.close(opened->image_id, "owner-a");
    ASSERT_FALSE(closed);
    EXPECT_EQ(closed.error().code, "entry_in_use");
    sessions.abort_mutation(opened->image_id, "owner-a", opened->revision);
    const auto inspected = sessions.inspect(opened->image_id, "owner-a");
    ASSERT_TRUE(inspected) << inspected.error().message;
    EXPECT_EQ(inspected->revision, opened->revision);
    EXPECT_TRUE(
        reservations.try_acquire(axk::app::PathAccess{{"workspace", "fixture.hds"}, axk::app::PathAccessMode::shared}));
}

TEST_F(ImageSessionTest, UncertainMutationInvalidatesAnUnchangedSourceUntilCloseAndReopen) {
    axk::app::PathReservationCoordinator reservations;
    axk::app::ImageSessionManager sessions{
        *sandbox_, 4U, 100U, std::chrono::minutes{15}, std::chrono::steady_clock::now, &reservations};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened);
    auto mutation =
        sessions.begin_mutation({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
    ASSERT_TRUE(mutation) << mutation.error().message;
    // No bytes or timestamps change: invalidation must not depend on source metadata.
    sessions.abort_mutation(opened->image_id, "owner-a", opened->revision, true);
    mutation->target.reset();
    const auto read =
        sessions.begin_read({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision);
    ASSERT_FALSE(read);
    EXPECT_EQ(read.error().code, "image_session_invalidated");
    const auto inspect = sessions.inspect(opened->image_id, "owner-a");
    ASSERT_FALSE(inspect);
    EXPECT_EQ(inspect.error().code, "image_session_invalidated");
    EXPECT_FALSE(sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U));
    EXPECT_FALSE(
        sessions.begin_mutation({opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision));
    EXPECT_TRUE(sessions.close(opened->image_id, "owner-a"));
    EXPECT_TRUE(sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a"));
}

TEST_F(ImageSessionTest, RefreshedDocumentKeepsObjectIdentityAndReplacesAuditionState) {
    axk::app::PathReservationCoordinator reservations;
    axk::app::ImageSessionManager sessions{
        *sandbox_, 4U, 256U, std::chrono::minutes{15}, std::chrono::steady_clock::now, &reservations};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(objects);
    ASSERT_FALSE(objects->items.empty());
    const auto object_id = objects->items.front().id;
    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner",
                                                    {object_id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    std::vector<std::byte> before_pcm;
    {
        const auto before = sessions.audition_range(audition->audition_id, "owner", 44U, 32U);
        ASSERT_TRUE(before);
        before_pcm = before->bytes;
    }
    const auto files_before = sessions.filesystem(
        opened->image_id, "owner", 1U, {.object_id = object_id, .document_id = "document-a-series-source-1"});
    ASSERT_TRUE(files_before) << files_before.error().message;
    ASSERT_EQ(files_before->items.size(), 1U);
    auto mutation = sessions.begin_mutation({opened->image_id, "document-a-series-source-1"}, "owner", 1U);
    ASSERT_TRUE(mutation) << mutation.error().message;
    const auto refreshed = sessions.commit_mutation(opened->image_id, "owner", 1U);
    ASSERT_TRUE(refreshed) << refreshed.error().message;
    mutation->target.reset();
    EXPECT_EQ(refreshed->revision, 2U);
    EXPECT_FALSE(sessions.audition_range(audition->audition_id, "owner", 44U, 32U));
    ASSERT_TRUE(sessions.object_detail({opened->image_id, "document-a-series-source-1"}, "owner", object_id));
    const auto files_after = sessions.filesystem(opened->image_id, "owner", 2U,
                                                 {.object_id = object_id, .document_id = "document-a-series-source-1"});
    ASSERT_TRUE(files_after) << files_after.error().message;
    ASSERT_EQ(files_after->items.size(), 1U);
    EXPECT_EQ(files_after->items.front().id, files_before->items.front().id);
    const auto fresh_audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner",
                                                          {object_id}, refreshed->revision);
    ASSERT_TRUE(fresh_audition) << fresh_audition.error().message;
    const auto after = sessions.audition_range(fresh_audition->audition_id, "owner", 44U, 32U);
    ASSERT_TRUE(after);
    EXPECT_EQ(after->bytes, before_pcm);
}

TEST_F(ImageSessionTest, AdapterRetainsItsDecodedDocumentAndPcmReaders) {
    auto media = axk::open_media(root_ / "fixture.hds");
    ASSERT_TRUE(media);
    auto document = axk::formats::a_series::Document::open(std::move(*media));
    ASSERT_TRUE(document);
    auto adapter = axk::app::formats::a_series::SessionState::create(*document, {"workspace", "fixture.hds"});
    ASSERT_TRUE(adapter) << adapter.error().message;
    document->reset();
    const auto wave = std::ranges::find((*adapter)->objects, "SMPL", &axk::app::ImageObjectItem::type);
    ASSERT_NE(wave, (*adapter)->objects.end());
    EXPECT_GT((*adapter)->descriptors_by_id.at(wave->id)->size, 0U);
    EXPECT_NE((*adapter)->snapshots_by_id.at(wave->id), nullptr);
    const auto source = (*adapter)->prepare_source(wave->id, axk::native::PcmReadWindow::stored_pcm);
    ASSERT_TRUE(source) << source.error().message;
    ASSERT_FALSE(source->members.empty());
    const auto pcm = (*adapter)->read_member_pcm(source->members.front(), 0U, 8U, {});
    ASSERT_TRUE(pcm) << pcm.error().message;
    EXPECT_FALSE(pcm->empty());
}

TEST_F(ImageSessionTest, PagesDeterministicallyAndRejectsForeignOrInvalidCursors) {
    axk::app::ImageSessionManager sessions{*sandbox_, 4U, 2U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto first = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 2U);
    ASSERT_TRUE(first) << first.error().message;
    ASSERT_EQ(first->items.size(), 2U);
    ASSERT_TRUE(first->next_cursor);
    const auto repeated = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 2U);
    ASSERT_TRUE(repeated);
    EXPECT_EQ(repeated->next_cursor, first->next_cursor);
    EXPECT_EQ(repeated->items.front().id, first->items.front().id);
    const auto second =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 2U, *first->next_cursor);
    ASSERT_TRUE(second) << second.error().message;
    EXPECT_NE(second->items.front().id, first->items.front().id);

    const auto invalid =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 2U, "cursor-invalid");
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error().code, "invalid_cursor");
    const auto foreign = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-b", 2U);
    ASSERT_FALSE(foreign);
    EXPECT_EQ(foreign.error().code, "image_not_found");
}

TEST_F(ImageSessionTest, FiltersObjectsAndBindsCursorsToTheObjectType) {
    axk::app::ImageSessionManager sessions{*sandbox_, 4U, 1U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;

    const auto waveforms =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U, std::nullopt, "SMPL");
    ASSERT_TRUE(waveforms) << waveforms.error().message;
    ASSERT_FALSE(waveforms->items.empty());
    EXPECT_TRUE(std::ranges::all_of(waveforms->items, [](const auto &item) { return item.type == "SMPL"; }));

    const auto missing =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U, std::nullopt, "MISSING");
    ASSERT_TRUE(missing) << missing.error().message;
    EXPECT_TRUE(missing->items.empty());
    EXPECT_EQ(missing->total_count, 0U);

    if (waveforms->next_cursor) {
        const auto wrong_filter = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U,
                                                   *waveforms->next_cursor, "SBNK");
        ASSERT_FALSE(wrong_filter);
        EXPECT_EQ(wrong_filter.error().code, "invalid_cursor");
    }
}

TEST_F(ImageSessionTest, FiltersObjectsByContentScopeAndBindsCursorsToTheScope) {
    axk::app::ImageSessionManager sessions{*sandbox_, 4U, 1U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;

    const auto roots = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U);
    ASSERT_TRUE(roots) << roots.error().message;
    ASSERT_FALSE(roots->items.empty());
    const auto volumes = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U, std::nullopt,
                                          roots->items.front().id);
    ASSERT_TRUE(volumes) << volumes.error().message;
    const auto volume = std::ranges::find(volumes->items, "volume", &axk::app::ImageContentItem::kind);
    ASSERT_NE(volume, volumes->items.end());
    EXPECT_EQ(volume->partition_index, roots->items.front().partition_index);

    const auto waveforms = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U,
                                            std::nullopt, "SMPL", volume->id);
    ASSERT_TRUE(waveforms) << waveforms.error().message;
    ASSERT_FALSE(waveforms->items.empty());
    EXPECT_TRUE(std::ranges::all_of(waveforms->items, [&](const auto &item) {
        return item.type == "SMPL" && item.volume_name == volume->display_name;
    }));

    const auto missing = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U, std::nullopt,
                                          std::nullopt, "content-missing");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, "content_not_found");

    const auto scoped = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U, std::nullopt,
                                         std::nullopt, volume->id);
    ASSERT_TRUE(scoped) << scoped.error().message;
    ASSERT_TRUE(scoped->next_cursor);
    const auto wrong_type = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U,
                                             *scoped->next_cursor, "SMPL", volume->id);
    ASSERT_FALSE(wrong_type);
    EXPECT_EQ(wrong_type.error().code, "invalid_cursor");
    const auto wrong_scope = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U,
                                              *scoped->next_cursor, std::nullopt, roots->items.front().id);
    ASSERT_FALSE(wrong_scope);
    EXPECT_EQ(wrong_scope.error().code, "invalid_cursor");
}

TEST_F(ImageSessionTest, ExcludesProgramReferencesFromContainingContentScopes) {
    axk::Waveform waveform;
    waveform.format = {1U, 2U, 44'100U};
    waveform.frame_count = 4U;
    waveform.pcm = {std::byte{0},    std::byte{0},    std::byte{0xe8}, std::byte{3},
                    std::byte{0x18}, std::byte{0xfc}, std::byte{0},    std::byte{0}};
    const auto audio_path = root_ / "program-scope.wav";
    ASSERT_TRUE(axk::write_wav_atomic(audio_path, waveform));

    axk::VolumeSpec volume_spec;
    volume_spec.name = "Program Scope";
    volume_spec.waveforms.push_back({"wave", "Wave", audio_path, 60U, {}});
    axk::SampleSpec sample;
    sample.name = "Sample";
    sample.waveform_id = "wave";
    sample.parameters.root_key = 60U;
    sample.parameters.key_high = 127U;
    volume_spec.samples.push_back(std::move(sample));
    auto direct_sample = volume_spec.samples.front();
    direct_sample.name = "Direct Sample";
    volume_spec.samples.push_back(std::move(direct_sample));
    volume_spec.sample_banks.push_back({"Bank", {"Sample"}});
    volume_spec.programs.push_back(
        {1U,
         "Pgm 001",
         {{"SBAC", "Bank", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 1U}}},
          {"SBNK", "Direct Sample", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 2U}}}}});
    const axk::HdsBuildManifest manifest{"1.0", 4U * 1024U * 1024U, {{"hd1", {std::move(volume_spec)}}}};
    const auto image_path = root_ / "program-scope.hds";
    const auto written = axk::write_hds_image(manifest, image_path);
    ASSERT_TRUE(written) << written.error().message;

    axk::app::ImageSessionManager sessions{*sandbox_, 4U, 100U};
    const auto opened = sessions.open({{{"workspace", "program-scope.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;

    const auto samples =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(samples);
    ASSERT_FALSE(samples->items.empty());
    const auto detail =
        sessions.object_detail({opened->image_id, "document-a-series-source-1"}, "owner-a", samples->items.front().id);
    ASSERT_TRUE(detail) << detail.error().message;
    const auto &editing = detail->at("editing");
    ASSERT_FALSE(editing.is_null());
    EXPECT_EQ(editing.at("profile"), "a-series/sample");
    EXPECT_EQ(editing.at("editable"), true);
    EXPECT_EQ(editing.at("payloadSha256").get<std::string>().size(), 64U);
    EXPECT_TRUE(editing.at("parameters").contains("level"));
    EXPECT_FALSE(editing.at("sources").empty());

    const auto roots = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U);
    ASSERT_TRUE(roots) << roots.error().message;
    ASSERT_FALSE(roots->items.empty());
    EXPECT_TRUE(std::ranges::all_of(roots->items, [](const auto &item) { return item.scope_role == "CONTAINED"; }));

    const auto volumes = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U,
                                          std::nullopt, roots->items.front().id);
    ASSERT_TRUE(volumes) << volumes.error().message;
    const auto volume = std::ranges::find(volumes->items, "volume", &axk::app::ImageContentItem::kind);
    ASSERT_NE(volume, volumes->items.end());
    const auto categories =
        sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U, std::nullopt, volume->id);
    ASSERT_TRUE(categories) << categories.error().message;
    const auto programs =
        std::ranges::find(categories->items, std::string{"Programs"}, &axk::app::ImageContentItem::display_name);
    ASSERT_NE(programs, categories->items.end());
    const auto program_nodes =
        sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U, std::nullopt, programs->id);
    ASSERT_TRUE(program_nodes) << program_nodes.error().message;
    const auto program =
        std::ranges::find_if(program_nodes->items, [](const auto &item) { return item.child_count > 0U; });
    ASSERT_NE(program, program_nodes->items.end());

    const auto program_scope = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U,
                                                std::nullopt, std::nullopt, program->id);
    ASSERT_TRUE(program_scope) << program_scope.error().message;
    ASSERT_EQ(program_scope->items.size(), 1U);
    EXPECT_EQ(program_scope->items.front().type, "PROG");

    const auto references =
        sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U, std::nullopt, program->id);
    ASSERT_TRUE(references) << references.error().message;
    ASSERT_FALSE(references->items.empty());
    EXPECT_TRUE(
        std::ranges::all_of(references->items, [](const auto &item) { return item.scope_role == "REFERENCE"; }));
    const auto reference_scope = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U,
                                                  std::nullopt, std::nullopt, references->items.front().id);
    ASSERT_TRUE(reference_scope) << reference_scope.error().message;
    ASSERT_EQ(reference_scope->items.size(), 1U);
    EXPECT_NE(reference_scope->items.front().type, "PROG");

    const auto volume_objects = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U,
                                                 std::nullopt, std::nullopt, volume->id);
    ASSERT_TRUE(volume_objects) << volume_objects.error().message;
    std::uint64_t stored_volume_size{};
    for (const auto &object : volume_objects->items)
        stored_volume_size += object.stored_size_bytes;
    ASSERT_TRUE(volume->size_bytes);
    EXPECT_EQ(*volume->size_bytes, stored_volume_size);

    const auto dependency_size = [&](std::string_view type, std::string_view name) -> std::uint64_t {
        const auto object = std::ranges::find_if(volume_objects->items, [&](const auto &candidate) {
            return candidate.type == type && candidate.name == name;
        });
        EXPECT_NE(object, volume_objects->items.end());
        if (object == volume_objects->items.end())
            return 0U;
        EXPECT_TRUE(object->size_with_dependencies_bytes);
        return object->size_with_dependencies_bytes.value_or(0U);
    };
    EXPECT_EQ(program_scope->items.front().size_with_dependencies_bytes, volume->size_bytes);
    EXPECT_GT(dependency_size("SBAC", "Bank"), dependency_size("SBNK", "Sample"));
    EXPECT_GT(dependency_size("SBNK", "Sample"),
              std::ranges::find(volume_objects->items, "Sample", &axk::app::ImageObjectItem::name)->stored_size_bytes);
    EXPECT_GT(dependency_size("SBNK", "Direct Sample"), 0U);
}

TEST_F(ImageSessionTest, PlansProgramsForDisjointUnreferencedSampleBanksAndSamples) {
    axk::Waveform waveform;
    waveform.format = {1U, 2U, 44'100U};
    waveform.frame_count = 4U;
    waveform.pcm = {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0},
                    std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}};
    const auto audio_path = root_ / "generation.wav";
    ASSERT_TRUE(axk::write_wav_atomic(audio_path, waveform));

    axk::VolumeSpec volume_spec;
    volume_spec.name = "Generation";
    volume_spec.waveforms.push_back({"wave", "Wave", audio_path, 60U, {}});
    const auto add_sample = [&](std::string name) {
        axk::SampleSpec sample;
        sample.name = std::move(name);
        sample.waveform_id = "wave";
        sample.parameters.root_key = 60U;
        sample.parameters.key_high = 127U;
        volume_spec.samples.push_back(std::move(sample));
    };
    add_sample("Ref Member");
    add_sample("Ref Direct");
    add_sample("Member 10");
    add_sample("Member 2");
    add_sample("Loose 3");
    volume_spec.sample_banks = {
        {"Ref Bank", {"Ref Member"}},
        {"Bank 10", {"Member 10"}},
        {"Bank 2", {"Member 2"}},
    };
    volume_spec.programs.push_back(
        {4U,
         "Ref Pgm",
         {{"SBAC", "Ref Bank", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 1U}}},
          {"SBNK", "Ref Direct", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 2U}}}}});
    volume_spec.programs.push_back(
        {127U, "Bank 2", {{"SBAC", "Bank 2", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 1U}}}}});
    volume_spec.programs.push_back(
        {128U, "Bank 10", {{"SBAC", "Bank 10", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 1U}}}}});
    const axk::HdsBuildManifest manifest{"1.0", 4U * 1024U * 1024U, {{"hd1", {std::move(volume_spec)}}}};
    const auto written = axk::write_hds_image(manifest, root_ / "generation.hds");
    ASSERT_TRUE(written) << written.error().message;
    const axk::AlterationManifest pruning{
        std::string{axk::alteration_manifest_schema_version},
        {{"delete-127", axk::DeleteProgramOperation{axk::PartitionIndex{0U}, "Generation", 127U}},
         {"delete-128", axk::DeleteProgramOperation{axk::PartitionIndex{0U}, "Generation", 128U}}}};
    const auto pruned = axk::alter_hds(root_ / "generation.hds", pruning, root_ / "generation-pruned.hds");
    ASSERT_TRUE(pruned) << pruned.error().message;

    axk::app::ImageSessionManager sessions{*sandbox_, 4U, 100U};
    const auto opened = sessions.open({{{"workspace", "generation-pruned.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto roots = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U);
    ASSERT_TRUE(roots) << roots.error().message;
    ASSERT_EQ(roots->items.size(), 1U);
    const auto volumes = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U,
                                          std::nullopt, roots->items.front().id);
    ASSERT_TRUE(volumes) << volumes.error().message;
    const auto volume = std::ranges::find(volumes->items, "volume", &axk::app::ImageContentItem::kind);
    ASSERT_NE(volume, volumes->items.end());

    const auto inspection = sessions.inspect_program_generation({opened->image_id, "document-a-series-source-1"},
                                                                "owner-a", opened->revision, volume->id);
    ASSERT_TRUE(inspection) << inspection.error().message;
    ASSERT_GE(inspection->available_program_numbers.size(), 3U);
    EXPECT_EQ(inspection->available_program_numbers[0], 1U);
    EXPECT_EQ(inspection->available_program_numbers[1], 2U);
    EXPECT_EQ(inspection->available_program_numbers[2], 3U);
    ASSERT_EQ(inspection->candidates.size(), 3U);
    EXPECT_EQ(inspection->candidates[0].target_object_type, "SBAC");
    EXPECT_EQ(inspection->candidates[0].target_object_name, "Bank 2");
    EXPECT_EQ(inspection->candidates[1].target_object_name, "Bank 10");
    EXPECT_EQ(inspection->candidates[2].target_object_type, "SBNK");
    EXPECT_EQ(inspection->candidates[2].target_object_name, "Loose 3");
    EXPECT_TRUE(
        std::ranges::all_of(inspection->candidates, &axk::app::ImageProgramGenerationCandidate::default_selected));

    const std::vector selections{
        axk::app::ImageProgramGenerationSelection{inspection->candidates[0].target_object_id, 1U, "Bank 2"},
        axk::app::ImageProgramGenerationSelection{inspection->candidates[2].target_object_id, 2U, "Loose 3"},
    };
    const auto plan = sessions.plan_program_generation({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                       opened->revision, volume->id, selections);
    ASSERT_TRUE(plan) << plan.error().message;
    ASSERT_EQ(plan->manifest.operations.size(), 2U);
    const auto *bank_program = std::get_if<axk::InsertProgramOperation>(&plan->manifest.operations[0].data);
    const auto *sample_program = std::get_if<axk::InsertProgramOperation>(&plan->manifest.operations[1].data);
    ASSERT_NE(bank_program, nullptr);
    ASSERT_NE(sample_program, nullptr);
    EXPECT_EQ(bank_program->program.number, 1U);
    ASSERT_EQ(bank_program->program.assignments.size(), 1U);
    EXPECT_EQ(bank_program->program.assignments.front().target_kind, "SBAC");
    EXPECT_EQ(bank_program->program.assignments.front().parameters.receive,
              axk::ProgramReceiveSetting{axk::ProgramReceiveInherit{}});
    EXPECT_EQ(sample_program->program.number, 2U);
    EXPECT_EQ(sample_program->program.assignments.front().target_kind, "SBNK");

    const auto stale = sessions.inspect_program_generation({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                           opened->revision + 1U, volume->id);
    ASSERT_FALSE(stale);
    EXPECT_EQ(stale.error().code, "image_revision_stale");
}

TEST_F(ImageSessionTest, PlansCleanupForEveryUnresolvedProgramAssignmentInVolume) {
    axk::Waveform waveform;
    waveform.format = {1U, 2U, 44'100U};
    waveform.frame_count = 4U;
    waveform.pcm.assign(8U, std::byte{});
    const auto audio_path = root_ / "cleanup.wav";
    ASSERT_TRUE(axk::write_wav_atomic(audio_path, waveform));

    axk::VolumeSpec volume;
    volume.name = "Cleanup";
    volume.waveforms.push_back({"wave", "Wave", audio_path, 60U, {}});
    axk::SampleSpec sample;
    sample.name = "Sample";
    sample.waveform_id = "wave";
    sample.parameters.root_key = 60U;
    sample.parameters.key_high = 127U;
    volume.samples.push_back(std::move(sample));
    axk::SampleSpec second_sample;
    second_sample.name = "Second Sample";
    second_sample.waveform_id = "wave";
    second_sample.parameters.root_key = 60U;
    second_sample.parameters.key_high = 127U;
    volume.samples.push_back(std::move(second_sample));
    axk::SampleSpec control_sample;
    control_sample.name = "Control Sample";
    control_sample.waveform_id = "wave";
    control_sample.parameters.root_key = 60U;
    control_sample.parameters.key_high = 127U;
    volume.samples.push_back(std::move(control_sample));
    axk::SampleSpec direct_sample;
    direct_sample.name = "Direct";
    direct_sample.waveform_id = "wave";
    direct_sample.parameters.root_key = 60U;
    direct_sample.parameters.key_high = 127U;
    volume.samples.push_back(std::move(direct_sample));
    axk::SampleSpec direct_second;
    direct_second.name = "Direct Second";
    direct_second.waveform_id = "wave";
    direct_second.parameters.root_key = 60U;
    direct_second.parameters.key_high = 127U;
    volume.samples.push_back(std::move(direct_second));
    axk::SampleSpec direct_control;
    direct_control.name = "Direct Control";
    direct_control.waveform_id = "wave";
    direct_control.parameters.root_key = 60U;
    direct_control.parameters.key_high = 127U;
    volume.samples.push_back(std::move(direct_control));
    volume.sample_banks.push_back({"Bank", {"Sample"}});
    volume.sample_banks.push_back({"Second Bank", {"Second Sample"}});
    volume.sample_banks.push_back({"Control Bank", {"Control Sample"}});
    volume.programs.push_back({4U,
                               "Program",
                               {{"SBAC", "Bank", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 1U}}},
                                {"SBNK", "Direct", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 2U}}}}});
    volume.programs.push_back(
        {5U,
         "Second",
         {{"SBAC", "Second Bank", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 1U}}},
          {"SBNK", "Direct Second", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 2U}}}}});
    volume.programs.push_back(
        {6U,
         "Control",
         {{"SBAC", "Control Bank", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 1U}}},
          {"SBNK", "Direct Control", {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 2U}}}}});
    const auto related_volume = [&](std::string volume_name, std::string bank_name, std::string sample_name,
                                    std::string prefix) {
        axk::VolumeSpec related;
        related.name = std::move(volume_name);
        const auto waveform_id = prefix + "-wave";
        related.waveforms.push_back({waveform_id, prefix + " Wave", audio_path, 60U, {}});
        axk::SampleSpec related_sample;
        related_sample.name = sample_name;
        related_sample.waveform_id = waveform_id;
        related_sample.parameters.root_key = 60U;
        related_sample.parameters.key_high = 127U;
        related.samples.push_back(std::move(related_sample));
        const auto direct_name = prefix + " Direct";
        axk::SampleSpec related_direct;
        related_direct.name = direct_name;
        related_direct.waveform_id = waveform_id;
        related_direct.parameters.root_key = 60U;
        related_direct.parameters.key_high = 127U;
        related.samples.push_back(std::move(related_direct));
        related.sample_banks.push_back({bank_name, {sample_name}});
        related.programs.push_back(
            {1U,
             "Related",
             {{"SBAC", bank_name, {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 1U}}},
              {"SBNK", direct_name, {.receive = axk::ProgramReceiveChannel{axk::MidiPort::a, 2U}}}}});
        return related;
    };
    auto remote = related_volume("Remote", "Remote Bank", "Remote Sample", "Remote");
    auto shared_a = related_volume("Shared A", "Shared Bank", "Shared Sample A", "Shared A");
    auto shared_b = related_volume("Shared B", "Shared Bank", "Shared Sample B", "Shared B");
    const auto written = axk::write_hds_image(
        {"1.0",
         8U * 1024U * 1024U,
         {{"hd1", {std::move(volume), std::move(remote), std::move(shared_a), std::move(shared_b)}}}},
        root_ / "cleanup.hds");
    ASSERT_TRUE(written) << written.error().message;
    patch_program_assignment_name(root_ / "cleanup.hds", "004", 0U, "Missing Bank");
    patch_program_assignment_name(root_ / "cleanup.hds", "004", 1U, "Remote Sample");
    patch_program_assignment_name(root_ / "cleanup.hds", "005", 0U, "Shared Bank");
    patch_program_assignment_name(root_ / "cleanup.hds", "005", 1U, "Other Missing");

    axk::app::ImageSessionManager sessions{*sandbox_, 4U, 100U};
    const auto opened = sessions.open({{{"workspace", "cleanup.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto roots = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U);
    ASSERT_TRUE(roots);
    const auto volumes = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U,
                                          std::nullopt, roots->items.front().id);
    ASSERT_TRUE(volumes);
    const auto volume_item = std::ranges::find(volumes->items, "volume", &axk::app::ImageContentItem::kind);
    ASSERT_NE(volume_item, volumes->items.end());

    const auto inspection = sessions.inspect_program_assignment_cleanup(
        {opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision, volume_item->id);
    ASSERT_TRUE(inspection) << inspection.error().message;
    ASSERT_EQ(inspection->candidates.size(), 4U);
    const auto &missing = inspection->candidates[0];
    const auto &nonlocal = inspection->candidates[1];
    const auto &ambiguous = inspection->candidates[2];
    const auto &second_program = inspection->candidates[3];
    EXPECT_EQ(missing.program_number, 4U);
    EXPECT_EQ(missing.program_name, "Program");
    EXPECT_EQ(missing.assignment_ordinal, 0U);
    EXPECT_EQ(missing.assignment_name, "Missing Bank");
    EXPECT_EQ(missing.target_object_type, "SBAC");
    EXPECT_EQ(missing.reason, "MISSING_TARGET");
    EXPECT_EQ(missing.candidate_target_count, 0U);
    EXPECT_EQ(nonlocal.reason, "NONLOCAL_TARGET");
    EXPECT_EQ(nonlocal.candidate_target_count, 1U);
    EXPECT_EQ(ambiguous.reason, "AMBIGUOUS_TARGET");
    EXPECT_EQ(ambiguous.candidate_target_count, 2U);
    EXPECT_EQ(second_program.program_number, 5U);
    EXPECT_EQ(second_program.assignment_name, "Other Missing");
    const auto metadata =
        sessions.object_detail({opened->image_id, "document-a-series-source-1"}, "owner-a", missing.program_object_id);
    ASSERT_TRUE(metadata) << metadata.error().message;
    const auto &decoded = metadata->at("object").at("decoded");
    EXPECT_EQ(decoded.at("kind"), "PROG");
    EXPECT_EQ(decoded.at("layoutVersion"), 4U);
    EXPECT_EQ(decoded.at("logicalSize"), 912U);
    EXPECT_EQ(decoded.at("storedAssignmentCount"), 2U);
    EXPECT_EQ(decoded.at("assignmentCapacity"), 8U);
    EXPECT_EQ(decoded.at("parameterTailOffset"), 0x2e0U);
    EXPECT_EQ(decoded.at("assignments").size(), 2U);
    EXPECT_EQ(decoded.at("effectBlocks").size(), 6U);
    EXPECT_EQ(decoded.at("effectBlocks")[5].at("parameterValues").size(), 16U);
    EXPECT_EQ(decoded.at("parameters").at("level"), 127U);
    EXPECT_EQ(decoded.at("parameters").at("controllers").at("1").at("device"), 91U);
    EXPECT_EQ(decoded.at("parameters").at("step_wave").at("step_count"), 8U);
    EXPECT_EQ(nlohmann::json(decoded.at("assignments")[0].at("parameters").at("receive")),
              nlohmann::json({{"port", "a"}, {"channel", 1U}}));
    EXPECT_EQ(decoded.at("rawCommonParameterBlockHex").get<std::string>().size(), 0x18U * 2U);
    EXPECT_EQ(decoded.at("rawExtendedParameterBlockHex").get<std::string>().size(), 0x28U * 2U);
    EXPECT_FALSE(decoded.contains("controlRecords"));
    EXPECT_FALSE(decoded.at("assignments")[0].contains("levelOffset"));
    EXPECT_EQ(decoded.at("rawCanonicalControlBlockHex"), decoded.at("rawLegacyControlBlockHex"));
    EXPECT_FALSE(decoded.contains("rawControlBlockHex"));
    EXPECT_FALSE(decoded.contains("rawControlTailCopyHex"));
    EXPECT_TRUE(std::ranges::all_of(inspection->candidates,
                                    &axk::app::ImageProgramAssignmentCleanupCandidate::default_selected));

    std::vector<axk::app::ImageProgramAssignmentCleanupSelection> selections;
    for (const auto &candidate : inspection->candidates)
        selections.push_back({candidate.program_object_id, candidate.assignment_ordinal});
    const auto plan = sessions.plan_program_assignment_cleanup(
        {opened->image_id, "document-a-series-source-1"}, "owner-a", opened->revision, volume_item->id, selections);
    ASSERT_TRUE(plan) << plan.error().message;
    ASSERT_EQ(plan->manifest.operations.size(), 2U);
    const auto *first_cleanup = std::get_if<axk::ClearProgramAssignmentsOperation>(&plan->manifest.operations[0].data);
    const auto *second_cleanup = std::get_if<axk::ClearProgramAssignmentsOperation>(&plan->manifest.operations[1].data);
    ASSERT_NE(first_cleanup, nullptr);
    ASSERT_NE(second_cleanup, nullptr);
    EXPECT_EQ(first_cleanup->program_number, 4U);
    EXPECT_EQ(first_cleanup->assignment_ordinals, (std::vector<std::uint16_t>{0U, 1U}));
    EXPECT_EQ(second_cleanup->program_number, 5U);
    EXPECT_EQ(second_cleanup->assignment_ordinals, (std::vector<std::uint16_t>{0U, 1U}));

    const auto rejected =
        sessions.plan_program_assignment_cleanup({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                 opened->revision, volume_item->id, {{missing.program_object_id, 2U}});
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, "program_assignment_cleanup_stale");
}

TEST_F(ImageSessionTest, FiltersRelationshipsByVolumeObjectAndTypeAndBindsCursorsToTheFilter) {
    axk::app::ImageSessionManager sessions{*sandbox_, 4U, 100U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;

    const auto roots = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U);
    ASSERT_TRUE(roots) << roots.error().message;
    const auto volumes = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U,
                                          std::nullopt, roots->items.front().id);
    ASSERT_TRUE(volumes) << volumes.error().message;
    const auto volume = std::ranges::find(volumes->items, "volume", &axk::app::ImageContentItem::kind);
    ASSERT_NE(volume, volumes->items.end());

    const auto scoped =
        sessions.relationships({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U, std::nullopt,
                               {.content_scope_id = volume->id,
                                .source_object_id = std::nullopt,
                                .target_object_id = std::nullopt,
                                .relationship_type = std::nullopt});
    ASSERT_TRUE(scoped) << scoped.error().message;
    ASSERT_FALSE(scoped->items.empty());
    const auto &first = scoped->items.front();

    const auto combined = sessions.relationships(
        {opened->image_id, "document-a-series-source-1"}, "owner-a", 100U, std::nullopt,
        {.content_scope_id = volume->id,
         .source_object_id = first.source_object_id,
         .target_object_id =
             first.target_object_id ? std::optional<std::string_view>{*first.target_object_id} : std::nullopt,
         .relationship_type = first.type});
    ASSERT_TRUE(combined) << combined.error().message;
    ASSERT_FALSE(combined->items.empty());
    EXPECT_TRUE(std::ranges::all_of(combined->items, [&](const auto &item) {
        return item.source_object_id == first.source_object_id && item.target_object_id == first.target_object_id &&
               item.type == first.type;
    }));

    if (scoped->next_cursor) {
        const auto wrong_filter = sessions.relationships({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                         1U, *scoped->next_cursor,
                                                         {.content_scope_id = volume->id,
                                                          .source_object_id = std::nullopt,
                                                          .target_object_id = std::nullopt,
                                                          .relationship_type = first.type});
        ASSERT_FALSE(wrong_filter);
        EXPECT_EQ(wrong_filter.error().code, "invalid_cursor");
    }

    const auto missing =
        sessions.relationships({opened->image_id, "document-a-series-source-1"}, "owner-a", 1U, std::nullopt,
                               {.content_scope_id = "content-missing",
                                .source_object_id = std::nullopt,
                                .target_object_id = std::nullopt,
                                .relationship_type = std::nullopt});
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, "content_not_found");
}

TEST_F(ImageSessionTest, PagesContentByParentAndBindsCursorsToThatParent) {
    axk::app::ImageSessionManager sessions{*sandbox_, 4U, 2U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;

    const auto roots = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 2U);
    ASSERT_TRUE(roots) << roots.error().message;
    ASSERT_FALSE(roots->items.empty());
    for (const auto &item : roots->items)
        EXPECT_FALSE(item.parent_id);

    const auto parent_id = roots->items.front().id;
    const auto children =
        sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 2U, std::nullopt, parent_id);
    ASSERT_TRUE(children) << children.error().message;
    ASSERT_FALSE(children->items.empty());
    for (const auto &item : children->items)
        EXPECT_EQ(item.parent_id, parent_id);

    const auto missing = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 2U, std::nullopt,
                                          "content-missing");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, "content_not_found");

    if (children->next_cursor) {
        const auto wrong_parent =
            sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 2U, *children->next_cursor);
        ASSERT_FALSE(wrong_parent);
        EXPECT_EQ(wrong_parent.error().code, "invalid_cursor");
    }
}

TEST_F(ImageSessionTest, ExpiresSessionsAndKeepsCloseIdempotent) {
    auto now = std::chrono::steady_clock::now();
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 100U, std::chrono::seconds{5}, [&] { return now; }};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    now += std::chrono::seconds{6};
    const auto expired = sessions.inspect(opened->image_id, "owner-a");
    ASSERT_FALSE(expired);
    EXPECT_EQ(expired.error().code, "image_not_found");
    EXPECT_TRUE(sessions.close(opened->image_id, "owner-a"));
    EXPECT_TRUE(sessions.close("image-does-not-exist", "owner-a"));
}

TEST_F(ImageSessionTest, EnforcesCapacityAndSurvivesCloseDuringAnExistingPage) {
    axk::app::ImageSessionManager sessions{*sandbox_, 1U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto full = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_FALSE(full);
    EXPECT_EQ(full.error().code, "image_capacity_exhausted");
    EXPECT_TRUE(full.error().retryable);
    const auto missing = sessions.open({{{"workspace", "does-not-exist.hds"}}, {}}, "owner-a");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, "image_capacity_exhausted");
    const auto page = sessions.content({opened->image_id, "document-a-series-source-1"}, "owner-a", 100U);
    ASSERT_TRUE(page);
    ASSERT_TRUE(sessions.close(opened->image_id, "owner-a"));
    EXPECT_FALSE(page->items.empty());
    EXPECT_FALSE(sessions.inspect(opened->image_id, "owner-a"));
}

TEST_F(ImageSessionTest, BuildsBoundedPreviewForOpaqueWaveformIdentifier) {
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects = sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U);
    ASSERT_TRUE(objects);
    const auto waveform = std::ranges::find(objects->items, "SMPL", &axk::app::ImageObjectItem::type);
    ASSERT_NE(waveform, objects->items.end());
    const auto preview = sessions.preview({opened->image_id, "document-a-series-source-1"}, "owner-a", waveform->id,
                                          32U, opened->revision);
    ASSERT_TRUE(preview) << preview.error().message;
    EXPECT_EQ(preview->object_id, waveform->id);
    ASSERT_EQ(preview->lanes.size(), 1U);
    EXPECT_EQ(preview->lanes.front().bins.size(), 32U);
    EXPECT_GT(preview->lanes.front().stored_frame_count, 0U);
    EXPECT_GT(preview->lanes.front().sample_rate, 0U);
    EXPECT_TRUE(sessions.preview({opened->image_id, "document-a-series-source-1"}, "owner-a", waveform->id, 1024U,
                                 opened->revision));
    EXPECT_FALSE(sessions.preview({opened->image_id, "document-a-series-source-1"}, "owner-a", waveform->id, 4097U,
                                  opened->revision));
    EXPECT_FALSE(sessions.preview({opened->image_id, "document-a-series-source-1"}, "owner-a", "object-unknown", 32U,
                                  opened->revision));
}

TEST_F(ImageSessionTest, ReadDiagnosticsPreservePreviewPcmDetailsAndRejectedRequests) {
    class Capture final : public axk::diagnostic_sink {
      public:
        std::vector<axk::diagnostic_event> events;
        bool enabled(axk::diagnostic_level) const noexcept override { return true; }
        void report(const axk::diagnostic_event &event) override { events.push_back(event); }
    } capture;
    axk::app::ImageSessionManager sessions{*sandbox_};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened);
    const axk::app::ImageDocumentRef target{opened->image_id, "document-a-series-source-1"};
    const auto objects = sessions.objects(target, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(objects);
    ASSERT_FALSE(objects->items.empty());
    const auto &object = objects->items.front().id;
    const auto baseline = sessions.preview(target, "owner-a", object, 32U, opened->revision);
    const auto traced = sessions.preview(target, "owner-a", object, 32U, opened->revision, {}, &capture);
    ASSERT_TRUE(baseline);
    ASSERT_TRUE(traced);
    ASSERT_EQ(traced->lanes.size(), baseline->lanes.size());
    for (std::size_t lane = 0U; lane < traced->lanes.size(); ++lane) {
        const auto &actual = traced->lanes[lane].bins;
        const auto &expected = baseline->lanes[lane].bins;
        ASSERT_EQ(actual.size(), expected.size());
        for (std::size_t bin = 0U; bin < actual.size(); ++bin) {
            EXPECT_EQ(actual[bin].minimum, expected[bin].minimum);
            EXPECT_EQ(actual[bin].maximum, expected[bin].maximum);
        }
    }
    ASSERT_FALSE(capture.events.empty());
    EXPECT_EQ(capture.events.back().event, "image_preview_read");
    EXPECT_EQ(capture.events.back().phase, "total");
    EXPECT_EQ(capture.events.back().outcome, "success");
    const auto detail = sessions.object_detail(target, "owner-a", object);
    const auto traced_detail = sessions.object_detail(target, "owner-a", object, &capture);
    ASSERT_TRUE(detail);
    ASSERT_TRUE(traced_detail);
    EXPECT_EQ(*traced_detail, *detail);
    const auto audition = sessions.prepare_audition(target, "owner-a", {object}, opened->revision, {}, false, &capture);
    ASSERT_TRUE(audition);
    const auto size = static_cast<std::size_t>(audition->content_size_bytes);
    const auto pcm = sessions.audition_range(audition->audition_id, "owner-a", 0U, size);
    const auto traced_pcm = sessions.audition_range(audition->audition_id, "owner-a", 0U, size, {}, &capture);
    ASSERT_TRUE(pcm);
    ASSERT_TRUE(traced_pcm);
    EXPECT_EQ(traced_pcm->bytes, pcm->bytes);
    EXPECT_FALSE(sessions.preview(target, "owner-a", object, 32U, opened->revision + 1U, {}, &capture));
    EXPECT_EQ(capture.events.back().outcome, "failed");
    axk::CancellationSource cancelled;
    cancelled.cancel();
    const auto cancelled_baseline =
        sessions.preview(target, "owner-a", object, 32U, opened->revision, cancelled.token());
    const auto cancelled_trace =
        sessions.preview(target, "owner-a", object, 32U, opened->revision, cancelled.token(), &capture);
    ASSERT_FALSE(cancelled_baseline);
    ASSERT_FALSE(cancelled_trace);
    EXPECT_EQ(cancelled_trace.error().code, cancelled_baseline.error().code);
    EXPECT_EQ(cancelled_trace.error().code, "operation_cancelled");
    EXPECT_EQ(capture.events.back().outcome, "cancelled");
}

TEST_F(ImageSessionTest, ReturnsDecodedObjectDetailWithoutContentPayloads) {
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(objects) << objects.error().message;
    ASSERT_FALSE(objects->items.empty());

    const auto metadata =
        sessions.object_detail({opened->image_id, "document-a-series-source-1"}, "owner-a", objects->items.front().id);
    ASSERT_TRUE(metadata) << metadata.error().message;
    EXPECT_EQ(metadata->at("schemaVersion"), 1U);
    EXPECT_EQ(metadata->at("image").at("imageId"), opened->image_id);
    EXPECT_EQ(metadata->at("object").at("id"), objects->items.front().id);
    EXPECT_EQ(metadata->at("object").at("type"), "SMPL");
    EXPECT_EQ(metadata->at("object").at("decoded").at("kind"), "SMPL");
    EXPECT_EQ(metadata->at("object").at("decoded").at("sampleRate").at("value"), 48'000U);
    EXPECT_EQ(metadata->at("object").at("decoded").at("embeddedContainerName").at("source").at("offsetBytes"), 0x54U);
    EXPECT_EQ(metadata->at("object").at("decoded").at("transientNameHashNextHandle").at("source").at("offsetBytes"),
              0x74U);
    EXPECT_EQ(metadata->at("object").at("decoded").at("pcmTransferControl").at("source").at("offsetBytes"), 0x84U);
    EXPECT_EQ(metadata->at("object").at("decoded").at("transient512ByteBlockCounter").at("source").at("offsetBytes"),
              0xaaU);
    EXPECT_EQ(metadata->at("object").at("decoded").at("waveStartFrame").at("source").at("offsetBytes"), 0x8eU);
    EXPECT_EQ(metadata->at("object").at("decoded").at("waveStartFrame").at("source").at("verification"), "VERIFIED");
    EXPECT_EQ(metadata->at("object").at("omissions").front().at("kind"), "AUDIO_PCM");
    EXPECT_FALSE(metadata->at("relationships").empty());
    EXPECT_TRUE(std::ranges::any_of(metadata->at("relationships"), [](const auto &relationship) {
        return std::ranges::contains(relationship.at("selectedObjectRoles"), "TARGET");
    }));
    EXPECT_EQ(metadata->dump().find("rawPayloadHex"), std::string::npos);
    EXPECT_FALSE(
        sessions.object_detail({opened->image_id, "document-a-series-source-1"}, "owner-b", objects->items.front().id));
    EXPECT_FALSE(sessions.object_detail({opened->image_id, "document-a-series-source-1"}, "owner-a", "object-missing"));
}

TEST_F(ImageSessionTest, RejectsUnsupportedWaveDataTransferControlsForPreviewAndAudition) {
    for (const unsigned control : {0U, 0x10U, 0x20U, 0x31U, 0xb0U, 0xffU}) {
        SCOPED_TRACE(control);
        const auto filename = std::format("transfer-{}.hds", control);
        const auto path = root_ / filename;
        std::filesystem::copy_file(fixture_path(), path);
        {
            const auto media = axk::open_media(path);
            ASSERT_TRUE(media);
            const auto &container = std::get<axk::Container>(media->storage());
            std::fstream image{path, std::ios::binary | std::ios::in | std::ios::out};
            ASSERT_TRUE(image);
            for (const auto &partition : container.partitions()) {
                for (const auto &record : partition.records) {
                    if (record.object_type != "SMPL")
                        continue;
                    ASSERT_FALSE(record.extents.empty());
                    const auto offset = (static_cast<std::uint64_t>(partition.start_sector) +
                                         static_cast<std::uint64_t>(record.extents.front().cluster_offset) *
                                             partition.sectors_per_cluster) *
                                            512U +
                                        0x84U;
                    image.seekp(static_cast<std::streamoff>(offset));
                    image.put(static_cast<char>(control));
                    ASSERT_TRUE(image);
                }
            }
        }
        axk::app::ImageSessionManager sessions{*sandbox_};
        const auto opened = sessions.open({{{"workspace", filename}}, {}}, "owner-a");
        ASSERT_TRUE(opened) << opened.error().message;
        for (const auto type : {"SMPL", "SBNK"}) {
            const auto objects =
                sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, type);
            ASSERT_TRUE(objects);
            ASSERT_FALSE(objects->items.empty());
            const auto &id = objects->items.front().id;
            const auto detail = sessions.object_detail({opened->image_id, "document-a-series-source-1"}, "owner-a", id);
            ASSERT_TRUE(detail);
            EXPECT_FALSE(detail->at("relationships").empty());
            if (std::string_view{type} == "SMPL") {
                EXPECT_EQ(detail->at("object").at("decoded").at("pcmTransferControl").at("value"), control);
            }
            const auto preview = sessions.preview({opened->image_id, "document-a-series-source-1"}, "owner-a", id, 32U,
                                                  opened->revision);
            ASSERT_FALSE(preview);
            EXPECT_EQ(preview.error().code, "audition_unsupported");
            const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                            {id}, opened->revision);
            ASSERT_FALSE(audition);
            EXPECT_EQ(audition.error().code, "audition_unsupported");
            EXPECT_EQ(audition.error().context.object_id, id);
            EXPECT_NE(audition.error().message.find(std::format("0x{:02x}", control)), std::string::npos);
        }
    }
}

TEST_F(ImageSessionTest, PreparesOwnerBoundRangeReadableWavAndInvalidatesItWithTheImage) {
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(objects);
    ASSERT_FALSE(objects->items.empty());

    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {objects->items.front().id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    ASSERT_EQ(audition->clips.size(), 1U);
    ASSERT_EQ(audition->clips.front().lanes.size(), 1U);
    const auto &lane = audition->clips.front().lanes.front();
    EXPECT_GT(lane.sample_rate, 0U);
    EXPECT_GT(lane.frame_count, 0U);
    EXPECT_GT(lane.wav_size_bytes, 44U);
    EXPECT_EQ(audition->content_size_bytes, lane.wav_size_bytes);

    const auto header = sessions.audition_range(audition->audition_id, "owner-a", 0U, 44U);
    ASSERT_TRUE(header) << header.error().message;
    EXPECT_EQ(header->total_size, audition->content_size_bytes);
    ASSERT_EQ(header->bytes.size(), 44U);
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(header->bytes.data()), 4U), "RIFF");
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(header->bytes.data() + 8U), 4U), "WAVE");

    const auto crossing = sessions.audition_range(audition->audition_id, "owner-a", 40U, 16U);
    ASSERT_TRUE(crossing) << crossing.error().message;
    EXPECT_EQ(crossing->bytes.size(), 16U);
    EXPECT_FALSE(sessions.audition_range(audition->audition_id, "owner-b", 0U, 1U));
    EXPECT_FALSE(sessions.audition_range(audition->audition_id, "owner-a", audition->content_size_bytes, 1U));

    ASSERT_TRUE(sessions.close(opened->image_id, "owner-a"));
    EXPECT_FALSE(sessions.audition_range(audition->audition_id, "owner-a", 0U, 1U));
}

TEST_F(ImageSessionTest, PreparesOneOrderedBundleAndReadsAcrossLaneBoundaries) {
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto samples =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    const auto wave_data =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(samples) << samples.error().message;
    ASSERT_TRUE(wave_data) << wave_data.error().message;
    ASSERT_FALSE(samples->items.empty());
    ASSERT_FALSE(wave_data->items.empty());

    const std::vector object_ids{samples->items.front().id, wave_data->items.front().id};
    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    object_ids, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    ASSERT_EQ(audition->clips.size(), 2U);
    EXPECT_EQ(audition->clips[0].object_id, object_ids[0]);
    EXPECT_EQ(audition->clips[1].object_id, object_ids[1]);
    ASSERT_FALSE(audition->clips[0].lanes.empty());
    ASSERT_FALSE(audition->clips[1].lanes.empty());
    const auto boundary = audition->clips[1].lanes.front().content_offset_bytes;
    ASSERT_GE(boundary, 8U);

    const auto crossing = sessions.audition_range(audition->audition_id, "owner-a", boundary - 8U, 16U);
    ASSERT_TRUE(crossing) << crossing.error().message;
    ASSERT_EQ(crossing->bytes.size(), 16U);
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(crossing->bytes.data() + 8U), 4U), "RIFF");
    EXPECT_EQ(crossing->total_size, audition->content_size_bytes);
}

TEST_F(ImageSessionTest, PreparesSampleAuditionFromConfirmedLinkedWaveData) {
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(objects);
    ASSERT_FALSE(objects->items.empty());

    const auto detail =
        sessions.object_detail({opened->image_id, "document-a-series-source-1"}, "owner-a", objects->items.front().id);
    ASSERT_TRUE(detail) << detail.error().message;
    ASSERT_FALSE(detail->at("editing").is_null());
    EXPECT_EQ(detail->at("editing").at("profile"), "a-series/sample");

    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {objects->items.front().id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    ASSERT_EQ(audition->clips.size(), 1U);
    ASSERT_EQ(audition->clips.front().lanes.size(), 1U);
    EXPECT_GT(audition->clips.front().lanes.front().frame_count, 0U);
    const auto header = sessions.audition_range(audition->audition_id, "owner-a", 0U, 44U);
    ASSERT_TRUE(header) << header.error().message;
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(header->bytes.data() + 8U), 4U), "WAVE");
}

TEST_F(ImageSessionTest, NativeSampleEditorExposesStoredParametersAndExplicitConversionCapabilities) {
    const auto source = axk::open_media(root_ / "fixture.hds");
    ASSERT_TRUE(source);
    const auto *container = std::get_if<axk::Container>(&source->storage());
    ASSERT_NE(container, nullptr);
    const auto catalog = axk::build_object_catalog(*container);
    ASSERT_TRUE(catalog);
    const auto sample = std::ranges::find_if(
        catalog->objects, [](const auto &object) { return object.object.header.type == axk::ObjectType::sbnk; });
    ASSERT_NE(sample, catalog->objects.end());
    auto bytes = sample->raw_payload;
    bytes.resize(0x164U);
    write_be32(bytes, 0x18U, 0x134U);
    write_be32(bytes, 0x1cU, 0U);
    for (const auto selector : {2U}) {
        write_be32(bytes, 0x14U, selector);
        const auto decoded = axk::decode_object(bytes);
        ASSERT_TRUE(decoded);
        auto snapshot = *sample;
        snapshot.object = *decoded;
        const auto editing = axk::app::detail::a_series_sample_editor(snapshot, bytes, true,
                                                                      nlohmann::json::array({{{"frames", 1000U}}}));
        ASSERT_FALSE(editing.is_null()) << selector;
        EXPECT_EQ(editing.at("profile"), "a-series/sample");
        EXPECT_EQ(editing.at("editable"), true);
        EXPECT_EQ(editing.at("canEditPlayback"), true);
        const auto *stored_sample = std::get_if<axk::CurrentSbnk>(&decoded->payload);
        ASSERT_NE(stored_sample, nullptr);
        const auto stored_parameters = axk::decode_sample_parameter_block(stored_sample->raw_parameter_window,
                                                                          axk::SampleParameterGeneration::a3000);
        ASSERT_TRUE(stored_parameters);
        EXPECT_EQ(editing.at("eqCoefficients"), nlohmann::json(stored_parameters->eq_coefficients));
        EXPECT_TRUE(editing.at("parameters").contains("level"));
        EXPECT_TRUE(editing.at("parameters").contains("controls"));
        EXPECT_EQ(editing.at("parameters").at("output1_destination"), std::to_integer<unsigned>(bytes[0x14dU]));
        EXPECT_EQ(editing.at("parameters").at("portamento_type"), std::to_integer<unsigned>(bytes[0xd1U]) & 1U);
        EXPECT_FALSE(editing.at("parameters").contains("portamento_rate"));
        EXPECT_FALSE(editing.at("parameters").contains("portamento_time"));
        EXPECT_EQ(editing.at("sampleFormat").at("format"), "a3000_188");
        EXPECT_EQ(editing.at("sampleFormat").at("parameterBytes"), 188U);
        EXPECT_EQ(editing.at("parameterCapabilities").at("portamento_rate").at("available"), false);
        EXPECT_EQ(editing.at("parameterCapabilities").at("output1_destination").at("editable"), true);
        EXPECT_FALSE(editing.contains("formatConversions"));
        EXPECT_EQ(editing.at("blockedParameterReasons").size(), editing.at("blockedParameters").size());
        const auto &unavailable = editing.at("unavailableParameters");
        EXPECT_FALSE(unavailable.contains("output1_destination"));
        EXPECT_FALSE(unavailable.contains("portamento_type"));
        EXPECT_TRUE(unavailable.contains("velocity_xfade_low"));
        EXPECT_FALSE(unavailable.contains("level"));

        auto unsupported = snapshot;
        std::get<axk::CurrentSbnk>(unsupported.object.payload).raw_parameter_window[0x61U] = std::byte{255};
        const auto unknown = axk::app::detail::a_series_sample_editor(unsupported, bytes, true,
                                                                      nlohmann::json::array({{{"frames", 1000U}}}));
        EXPECT_EQ(unknown.at("unavailableParameters").at("filter_type").at("reason"), "UNSUPPORTED_VALUE");
        EXPECT_FALSE(unknown.at("parameters").contains("filter_type"));
    }
    write_be32(bytes, 0x14U, 99U);
    auto unsupported = *sample;
    unsupported.object = *axk::decode_object(bytes);
    EXPECT_TRUE(axk::app::detail::a_series_sample_editor(unsupported, bytes, true, nlohmann::json::array()).is_null());
}

TEST_F(ImageSessionTest, PreviewsAndAuditionsAuthoredLoopedSampleFromItsFullWaveDataWindow) {
    axk::Waveform waveform;
    waveform.format = {1U, 2U, 44'100U};
    waveform.frame_count = 400U;
    waveform.pcm.resize(800U);
    const auto audio_path = root_ / "looped.wav";
    ASSERT_TRUE(axk::write_wav_atomic(audio_path, waveform));

    axk::VolumeSpec volume;
    volume.name = "Looped";
    volume.waveforms.push_back(
        {"looped", "Looped Wave", audio_path, 60U, {}, 0, axk::AudioSamplerLoopMode::forward_loop, 17U, 335U});
    axk::SampleSpec sample;
    sample.name = "Looped Sample";
    sample.waveform_id = "looped";
    sample.parameters.root_key = 60U;
    sample.parameters.key_high = 127U;
    sample.parameters.loop_mode = axk::AudioSamplerLoopMode::forward_loop;
    sample.parameters.loop_start_frame = 17U;
    sample.parameters.loop_length_frames = 335U;
    volume.samples.push_back(std::move(sample));
    const axk::HdsBuildManifest manifest{"1.0", 4U * 1024U * 1024U, {{"hd1", {std::move(volume)}}}};
    ASSERT_TRUE(axk::write_hds_image(manifest, root_ / "looped.hds"));

    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "looped.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto samples =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(samples) << samples.error().message;
    ASSERT_EQ(samples->items.size(), 1U);

    const auto preview = sessions.preview({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                          samples->items.front().id, 32U, opened->revision);
    ASSERT_TRUE(preview) << preview.error().message;
    ASSERT_EQ(preview->lanes.size(), 1U);
    EXPECT_EQ(preview->lanes.front().stored_frame_count, 404U);
    EXPECT_EQ(preview->lanes.front().playback_start_frame, 0U);
    EXPECT_EQ(preview->lanes.front().playback_length_frames, 400U);
    EXPECT_EQ(preview->lanes.front().loop_start_frame, 17U);
    EXPECT_EQ(preview->lanes.front().loop_length_frames, 335U);
    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {samples->items.front().id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    ASSERT_EQ(audition->clips.front().lanes.size(), 1U);
    EXPECT_EQ(audition->clips.front().lanes.front().frame_count, 400U);
    EXPECT_EQ(audition->clips.front().lanes.front().loop_start_frame, 17U);
    EXPECT_EQ(audition->clips.front().lanes.front().loop_length_frames, 335U);
}

TEST_F(ImageSessionTest, InvokesAuditionPreparationThroughTheApplicationRegistryWithoutCrow) {
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(objects) << objects.error().message;
    ASSERT_FALSE(objects->items.empty());

    auto registry = axk::app::make_operation_registry();
    ASSERT_TRUE(axk::app::bind_audition_operations(registry, sessions));
    const auto result = registry.invoke("auditions.prepare",
                                        {{"imageId", opened->image_id},
                                         {"documentId", "document-a-series-source-1"},
                                         {"expectedRevision", opened->revision},
                                         {"readIntent", "PLAYBACK"},
                                         {"objectIds", {objects->items.front().id}}},
                                        {.owner_id = "owner-a",
                                         .request_id = "request-a",
                                         .cancellation = {},
                                         .progress = nullptr,
                                         .display_path = {},
                                         .diagnostic = {}});
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_TRUE(result->at("auditionId").get<std::string>().starts_with("audition-"));
    ASSERT_EQ(result->at("clips").size(), 1U);
    EXPECT_EQ(result->at("clips").front().at("objectId"), objects->items.front().id);
    EXPECT_FALSE(result->at("clips").front().at("lanes").empty());
}

TEST_F(ImageSessionTest, PreviewsStoredWaveDataWithSamplePlaybackWindowAndAuditionsTheWindow) {
    patch_sample_window(root_ / "fixture.hds", 32U, 32U, 40U, 8U);
    patch_wave_data_window(root_ / "fixture.hds", 32U, 32U, 40U, 8U);
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto sample_objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    const auto wave_objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(sample_objects) << sample_objects.error().message;
    ASSERT_TRUE(wave_objects) << wave_objects.error().message;
    ASSERT_FALSE(sample_objects->items.empty());
    ASSERT_FALSE(wave_objects->items.empty());
    const auto &sample = sample_objects->items.front();
    const auto wave = std::ranges::find(wave_objects->items, sample.name, &axk::app::ImageObjectItem::name);
    ASSERT_NE(wave, wave_objects->items.end());
    ASSERT_TRUE(wave->waveform);
    EXPECT_EQ(wave->waveform->stored_frame_count, 132U);
    EXPECT_EQ(wave->waveform->wave_start_frame, 32U);
    EXPECT_EQ(wave->waveform->wave_length_frames, 32U);
    EXPECT_EQ(wave->waveform->storage_state, "COMPLETE");

    const auto sample_preview =
        sessions.preview({opened->image_id, "document-a-series-source-1"}, "owner-a", sample.id, 32U, opened->revision);
    ASSERT_TRUE(sample_preview) << sample_preview.error().message;
    ASSERT_EQ(sample_preview->lanes.size(), 1U);
    const auto &sample_preview_lane = sample_preview->lanes.front();
    EXPECT_EQ(sample_preview_lane.role, "LEFT");
    EXPECT_EQ(sample_preview_lane.source_object_id, wave->id);
    EXPECT_EQ(sample_preview_lane.sample_rate, 48'000U);
    EXPECT_EQ(sample_preview_lane.stored_frame_count, 132U);
    EXPECT_EQ(sample_preview_lane.playback_start_frame, 32U);
    EXPECT_EQ(sample_preview_lane.playback_length_frames, 32U);
    EXPECT_EQ(sample_preview_lane.loop_start_frame, 40U);
    EXPECT_EQ(sample_preview_lane.loop_length_frames, 8U);
    EXPECT_EQ(sample_preview_lane.bins.size(), 32U);

    const auto stored_audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                           {sample.id}, opened->revision, {}, true);
    ASSERT_TRUE(stored_audition) << stored_audition.error().message;
    ASSERT_EQ(stored_audition->clips.front().lanes.size(), 1U);
    EXPECT_EQ(stored_audition->clips.front().lanes.front().frame_count, 132U);
    const auto stored_pcm = sessions.audition_range(stored_audition->audition_id, "owner-a", 44U, 264U);
    ASSERT_TRUE(stored_pcm) << stored_pcm.error().message;
    EXPECT_EQ(stored_pcm->bytes.size(), 264U);

    const auto sample_audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                           {sample.id}, opened->revision);
    const auto wave_audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                         {wave->id}, opened->revision);
    ASSERT_TRUE(sample_audition) << sample_audition.error().message;
    ASSERT_TRUE(wave_audition) << wave_audition.error().message;
    ASSERT_EQ(sample_audition->clips.size(), 1U);
    ASSERT_EQ(sample_audition->clips.front().lanes.size(), 1U);
    ASSERT_EQ(wave_audition->clips.size(), 1U);
    ASSERT_EQ(wave_audition->clips.front().lanes.size(), 1U);
    const auto &sample_clip = sample_audition->clips.front();
    const auto &sample_lane = sample_clip.lanes.front();
    const auto &wave_lane = wave_audition->clips.front().lanes.front();
    EXPECT_EQ(sample_lane.frame_count, 32U);
    EXPECT_EQ(sample_clip.direction, "FORWARD");
    EXPECT_TRUE(sample_clip.looping);
    EXPECT_EQ(sample_lane.loop_start_frame, 8U);
    EXPECT_EQ(sample_lane.loop_length_frames, 8U);
    EXPECT_EQ(wave_lane.frame_count, 32U);
    EXPECT_EQ(wave_lane.loop_start_frame, 8U);
    EXPECT_EQ(wave_lane.loop_length_frames, 8U);

    const auto sample_pcm =
        sessions.audition_range(sample_audition->audition_id, "owner-a", 44U, 32U * sample_lane.sample_width_bytes);
    const auto wave_pcm =
        sessions.audition_range(wave_audition->audition_id, "owner-a", 44U, 32U * wave_lane.sample_width_bytes);
    ASSERT_TRUE(sample_pcm) << sample_pcm.error().message;
    ASSERT_TRUE(wave_pcm) << wave_pcm.error().message;
    EXPECT_EQ(sample_pcm->bytes, wave_pcm->bytes);

    const auto wave_preview =
        sessions.preview({opened->image_id, "document-a-series-source-1"}, "owner-a", wave->id, 32U, opened->revision);
    ASSERT_TRUE(wave_preview) << wave_preview.error().message;
    ASSERT_EQ(wave_preview->lanes.size(), 1U);
    const auto &wave_preview_lane = wave_preview->lanes.front();
    EXPECT_EQ(wave_preview_lane.role, "MONO");
    EXPECT_EQ(wave_preview_lane.stored_frame_count, 132U);
    EXPECT_EQ(wave_preview_lane.playback_start_frame, 32U);
    EXPECT_EQ(wave_preview_lane.playback_length_frames, 32U);
    EXPECT_EQ(wave_preview_lane.loop_start_frame, 40U);
    EXPECT_EQ(wave_preview_lane.loop_length_frames, 8U);
}

TEST_F(ImageSessionTest, RejectsSamplePlaybackWindowsOutsideStoredWaveData) {
    patch_sample_window(root_ / "fixture.hds", 120U, 16U, 120U, 16U);
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(objects) << objects.error().message;
    ASSERT_FALSE(objects->items.empty());
    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {objects->items.front().id}, opened->revision);
    ASSERT_FALSE(audition);
    EXPECT_EQ(audition.error().code, "invalid_audio_range");
    EXPECT_EQ(audition.error().context.object_id, objects->items.front().id);
}

TEST_F(ImageSessionTest, UsesIndependentStereoMemberWindowsAndPadsTheShorterLane) {
    patch_sample_window(root_ / "fixture.hds", 32U, 32U, 40U, 8U, std::array{64U, 16U, 72U, 8U});
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(objects) << objects.error().message;
    ASSERT_FALSE(objects->items.empty());

    const auto preview = sessions.preview({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                          objects->items.front().id, 32U, opened->revision);
    ASSERT_TRUE(preview) << preview.error().message;
    ASSERT_EQ(preview->lanes.size(), 2U);
    EXPECT_EQ(preview->lanes[0].role, "LEFT");
    EXPECT_EQ(preview->lanes[0].stored_frame_count, 132U);
    EXPECT_EQ(preview->lanes[0].playback_start_frame, 32U);
    EXPECT_EQ(preview->lanes[0].playback_length_frames, 32U);
    EXPECT_EQ(preview->lanes[0].loop_start_frame, 40U);
    EXPECT_EQ(preview->lanes[0].loop_length_frames, 8U);
    EXPECT_EQ(preview->lanes[1].role, "RIGHT");
    EXPECT_EQ(preview->lanes[1].sample_rate, 48'000U);
    EXPECT_EQ(preview->lanes[1].stored_frame_count, 132U);
    EXPECT_EQ(preview->lanes[1].playback_start_frame, 64U);
    EXPECT_EQ(preview->lanes[1].playback_length_frames, 16U);
    EXPECT_EQ(preview->lanes[1].loop_start_frame, 72U);
    EXPECT_EQ(preview->lanes[1].loop_length_frames, 8U);

    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {objects->items.front().id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    ASSERT_EQ(audition->clips.size(), 1U);
    const auto &clip = audition->clips.front();
    ASSERT_EQ(clip.lanes.size(), 2U);
    EXPECT_EQ(clip.direction, "FORWARD");
    EXPECT_TRUE(clip.looping);
    EXPECT_TRUE(clip.warnings.empty());
    EXPECT_EQ(clip.lanes[0].frame_count, 32U);
    EXPECT_EQ(clip.lanes[0].loop_start_frame, 8U);
    EXPECT_EQ(clip.lanes[0].loop_length_frames, 8U);
    EXPECT_EQ(clip.lanes[1].frame_count, 16U);
    EXPECT_EQ(clip.lanes[1].content_offset_bytes, clip.lanes[0].wav_size_bytes);
    const auto right_header =
        sessions.audition_range(audition->audition_id, "owner-a", clip.lanes[1].content_offset_bytes, 44U);
    ASSERT_TRUE(right_header) << right_header.error().message;
    EXPECT_EQ(std::string(reinterpret_cast<const char *>(right_header->bytes.data()), 4U), "RIFF");
}

TEST_F(ImageSessionTest, PreservesMixedStereoLaneRatesForIndependentClientNormalization) {
    patch_sample_window(root_ / "fixture.hds", 32U, 32U, 40U, 8U, std::array{64U, 16U, 72U, 8U}, 32'000U);
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(objects) << objects.error().message;
    ASSERT_FALSE(objects->items.empty());

    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {objects->items.front().id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    ASSERT_EQ(audition->clips.size(), 1U);
    const auto &clip = audition->clips.front();
    ASSERT_EQ(clip.lanes.size(), 2U);
    EXPECT_EQ(clip.lanes[0].sample_rate, 48'000U);
    EXPECT_EQ(clip.lanes[1].sample_rate, 32'000U);
    EXPECT_EQ(clip.direction, "FORWARD");
    EXPECT_FALSE(clip.looping);
    EXPECT_NE(std::ranges::find(clip.warnings,
                                "Sample member formats differ; audition will normalize each lane independently"),
              clip.warnings.end());
}

TEST_F(ImageSessionTest, PreparesSampleAuditionWhenTheNamedWaveDataHasAStaleCachedReference) {
    patch_sample_cached_reference(root_ / "fixture.hds", 0xdeadbeefU);
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SBNK");
    ASSERT_TRUE(objects);
    ASSERT_FALSE(objects->items.empty());

    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {objects->items.front().id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;
    ASSERT_EQ(audition->clips.size(), 1U);
    ASSERT_EQ(audition->clips.front().lanes.size(), 1U);
    EXPECT_GT(audition->clips.front().lanes.front().frame_count, 0U);
}

TEST_F(ImageSessionTest, ActiveAuditionRangesKeepTheOwningImageSessionAlive) {
    auto now = std::chrono::steady_clock::now();
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U, std::chrono::seconds{5}, [&] { return now; }};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects =
        sessions.objects({opened->image_id, "document-a-series-source-1"}, "owner-a", 64U, std::nullopt, "SMPL");
    ASSERT_TRUE(objects);
    ASSERT_FALSE(objects->items.empty());
    const auto audition = sessions.prepare_audition({opened->image_id, "document-a-series-source-1"}, "owner-a",
                                                    {objects->items.front().id}, opened->revision);
    ASSERT_TRUE(audition) << audition.error().message;

    now += std::chrono::seconds{4};
    ASSERT_TRUE(sessions.audition_range(audition->audition_id, "owner-a", 0U, 44U));
    now += std::chrono::seconds{4};
    EXPECT_TRUE(sessions.inspect(opened->image_id, "owner-a"));
}

TEST_F(ImageSessionTest, ReportsBothSavedSystemFilesAsAbsentInDeterministicOrder) {
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "fixture.hds"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;

    const auto contexts =
        sessions.system_program_contexts({opened->image_id, "document-a-series-source-1"}, "owner-a", 0U);

    ASSERT_TRUE(contexts) << contexts.error().message;
    EXPECT_EQ(contexts->partition_index, 0U);
    ASSERT_EQ(contexts->files.size(), 2U);
    EXPECT_EQ(contexts->files[0].file_kind, axk::app::SystemProgramContextFile::system);
    EXPECT_EQ(contexts->files[0].availability, axk::app::SystemProgramContextAvailability::not_present);
    EXPECT_EQ(contexts->files[0].message, "No saved SYSTEM file exists for partition 0.");
    EXPECT_EQ(contexts->files[1].file_kind, axk::app::SystemProgramContextFile::system2);
    EXPECT_EQ(contexts->files[1].availability, axk::app::SystemProgramContextAvailability::not_present);
    EXPECT_EQ(contexts->files[1].message,
              "No saved SYSTEM2 file exists for partition 0. Multi assignments cannot be derived from this "
              "partition.");
}

TEST_F(ImageSessionTest, ReportsUnsupportedMediaWithoutInventingMultiAssignments) {
    axk::app::test::write_a3k_archive(root_ / "fixture.hds", root_ / "archive.a3k");
    axk::app::ImageSessionManager sessions{*sandbox_, 2U, 64U};
    const auto opened = sessions.open({{{"workspace", "archive.a3k"}}, {}}, "owner-a");
    ASSERT_TRUE(opened) << opened.error().message;

    const auto contexts =
        sessions.system_program_contexts({opened->image_id, "document-a-series-source-1"}, "owner-a", 0U);

    ASSERT_TRUE(contexts) << contexts.error().message;
    EXPECT_EQ(contexts->partition_index, 0U);
    EXPECT_TRUE(contexts->files.empty());
    EXPECT_EQ(contexts->message, "System File decoding is not supported for this media format.");
}

} // namespace
