#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/bytes.hpp"
#include "axklib/catalog.hpp"
#include "axklib/filesystem_transaction.hpp"
#include "axklib/io.hpp"
#include "axklib/relationship.hpp"
#include "axklib/semantic.hpp"
#include "axklib/sfs.hpp"
#include "axklib/sfs_repair.hpp"

namespace {

constexpr std::size_t sector_size = 512;

void write_magic(std::span<std::byte> bytes, std::size_t offset) {
    const std::string value{"YAMAHA_dev3"};
    std::transform(value.begin(), value.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                   [](char character) { return static_cast<std::byte>(character); });
}

void write_ascii(std::span<std::byte> bytes, std::size_t offset, std::string_view value) {
    std::transform(value.begin(), value.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                   [](char character) { return static_cast<std::byte>(character); });
}

void write_directory_entry(axk::ByteWriter &writer, std::span<std::byte> bytes, std::size_t offset,
                           std::string_view name, std::uint32_t link) {
    ASSERT_TRUE(writer.write_be16(offset, 0x20));
    ASSERT_TRUE(writer.write_be16(offset + 2, static_cast<std::uint16_t>(name.size() + 1U)));
    ASSERT_TRUE(writer.write_be32(offset + 4, link));
    write_ascii(bytes, offset + 8, name);
}

void mirror_fixture_allocation_bitmap(std::span<std::byte> bytes, std::size_t partition_offset,
                                      std::size_t bitmap_copy2_offset, std::size_t byte_count = 1024U) {
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(bitmap_copy2_offset), byte_count,
                bytes.begin() + static_cast<std::ptrdiff_t>(partition_offset + 2048U));
}

std::vector<std::byte> image_fixture() {
    constexpr std::size_t sectors = 2048;
    std::vector<std::byte> bytes(sectors * sector_size);
    axk::ByteWriter writer{bytes};
    for (const std::size_t sector : {0U, 1U}) {
        const auto base = sector * sector_size;
        write_magic(bytes, base);
        EXPECT_TRUE(writer.write_be32(base + 0x9c, sector_size));
        EXPECT_TRUE(writer.write_be32(base + 0xa0, sectors));
        EXPECT_TRUE(writer.write_be32(base + 0xa8, 3));
        EXPECT_TRUE(writer.write_be32(base + 0xac, sectors - 3));
    }

    const auto partition = 3U * sector_size;
    write_magic(bytes, partition);
    write_ascii(bytes, partition + 0x40, "Test Partition");
    EXPECT_TRUE(writer.write_be32(partition + 0x80, 2));
    EXPECT_TRUE(writer.write_be32(partition + 0x90, 1022));
    EXPECT_TRUE(writer.write_be32(partition + 0x94, 2));
    EXPECT_TRUE(writer.write_be32(partition + 0x98, 2));
    EXPECT_TRUE(writer.write_be32(partition + 0x9c, 3));
    EXPECT_TRUE(writer.write_be32(partition + 0xa4, 4));
    EXPECT_TRUE(writer.write_be32(partition + 0xa8, 2));
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(partition), 1024,
                bytes.begin() + static_cast<std::ptrdiff_t>(partition + 1024));

    const auto index = 11U * sector_size;
    EXPECT_TRUE(writer.write_be16(index, 1));
    EXPECT_TRUE(writer.write_be16(index + 4, 1));
    EXPECT_TRUE(writer.write_be32(index + 6, 96));
    EXPECT_TRUE(writer.write_be32(index + 0x0a, 6));
    EXPECT_TRUE(writer.write_be32(index + 0x0e, 1));
    EXPECT_TRUE(writer.write_be32(index + 0x12, 96));

    const auto directory = 15U * sector_size;
    write_directory_entry(writer, bytes, directory, ".", 0);
    write_directory_entry(writer, bytes, directory + 32, "..", 0);
    write_directory_entry(writer, bytes, directory + 64, "Samples", 4);
    const auto bitmap = 9U * sector_size;
    bytes[bitmap + 6U / 8U] |= static_cast<std::byte>(0x80U >> (6U & 7U));
    mirror_fixture_allocation_bitmap(bytes, partition, bitmap);
    return bytes;
}

std::vector<std::byte> deleted_directory_entry_fixture() {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    constexpr auto directory = 15U * sector_size;
    EXPECT_TRUE(writer.write_be32(directory + 64U + 4U, 0xf0000004U));
    return bytes;
}

std::vector<std::byte> missing_root_support_entry_fixture() {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    constexpr auto entry = 15U * sector_size + 64U;
    EXPECT_TRUE(writer.write_be16(entry + 2U, 10U));
    std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(entry + 8U), 24U, std::byte{});
    write_ascii(bytes, entry + 8U, "sfserrlog");
    return bytes;
}

std::vector<std::byte> cross_linked_fixture() {
    auto bytes = image_fixture();
    constexpr auto index = 11U * sector_size;
    constexpr auto record_size = 72U;
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(index), record_size,
                bytes.begin() + static_cast<std::ptrdiff_t>(index + record_size));
    return bytes;
}

std::vector<std::byte> continuation_fixture(bool cycle);

std::vector<std::byte> extent_byte_total_mismatch_fixture() {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    constexpr auto index = 11U * sector_size;
    EXPECT_TRUE(writer.write_be16(index, 2U));
    EXPECT_TRUE(writer.write_be16(index + 4U, 2U));
    EXPECT_TRUE(writer.write_be32(index + 6U, 96U));
    EXPECT_TRUE(writer.write_be32(index + 0x0aU, 6U));
    EXPECT_TRUE(writer.write_be32(index + 0x0eU, 1U));
    EXPECT_TRUE(writer.write_be32(index + 0x12U, 96U));
    EXPECT_TRUE(writer.write_be32(index + 0x16U, 7U));
    EXPECT_TRUE(writer.write_be32(index + 0x1aU, 1U));
    EXPECT_TRUE(writer.write_be32(index + 0x1eU, 1'024U));
    constexpr auto bitmap = 9U * sector_size;
    bytes[bitmap + 7U / 8U] |= static_cast<std::byte>(0x80U >> (7U & 7U));
    mirror_fixture_allocation_bitmap(bytes, 3U * sector_size, bitmap);
    return bytes;
}

std::vector<std::byte> multiple_extent_byte_total_mismatch_fixture() {
    auto bytes = continuation_fixture(false);
    axk::ByteWriter writer{bytes};
    constexpr auto index = 11U * sector_size;
    constexpr auto continuation = 15U * sector_size;
    constexpr auto last_continuation_extent = continuation + 12U + 47U * 12U;
    EXPECT_TRUE(writer.write_be32(last_continuation_extent + 8U, 1'024U));

    constexpr auto second_record = index + 72U;
    EXPECT_TRUE(writer.write_be16(second_record, 2U));
    EXPECT_TRUE(writer.write_be16(second_record + 4U, 2U));
    EXPECT_TRUE(writer.write_be32(second_record + 6U, 4U));
    EXPECT_TRUE(writer.write_be32(second_record + 0x0aU, 55U));
    EXPECT_TRUE(writer.write_be32(second_record + 0x0eU, 1U));
    EXPECT_TRUE(writer.write_be32(second_record + 0x12U, 4U));
    EXPECT_TRUE(writer.write_be32(second_record + 0x16U, 56U));
    EXPECT_TRUE(writer.write_be32(second_record + 0x1aU, 1U));
    EXPECT_TRUE(writer.write_be32(second_record + 0x1eU, 1'024U));
    constexpr auto payload = (3U + 55U * 2U) * sector_size;
    write_ascii(bytes, payload, "TEST");
    constexpr auto bitmap = 9U * sector_size;
    for (const auto cluster : {55U, 56U})
        bytes[bitmap + cluster / 8U] |= static_cast<std::byte>(0x80U >> (cluster & 7U));
    mirror_fixture_allocation_bitmap(bytes, 3U * sector_size, bitmap);
    return bytes;
}

std::vector<std::byte> reserved_cross_linked_fixture() {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    constexpr auto index = 11U * sector_size;
    EXPECT_TRUE(writer.write_be32(index + 0x0aU, 5U));
    return bytes;
}

std::vector<std::byte> deep_directory_fixture(std::size_t directory_count) {
    constexpr std::size_t sectors = 4096U;
    constexpr std::uint32_t cluster_count = 2046U;
    constexpr std::uint32_t index_cluster = 4U;
    constexpr std::size_t records_per_block = 14U;
    constexpr std::size_t record_size = 72U;
    constexpr std::size_t index_block_size = 1024U;
    const auto index_blocks = (directory_count + records_per_block - 1U) / records_per_block;
    const auto first_payload_cluster = index_cluster + static_cast<std::uint32_t>(index_blocks) + 1U;
    EXPECT_LT(first_payload_cluster + directory_count, cluster_count);

    std::vector<std::byte> bytes(sectors * sector_size);
    axk::ByteWriter writer{bytes};
    for (const std::size_t sector : {0U, 1U}) {
        const auto base = sector * sector_size;
        write_magic(bytes, base);
        EXPECT_TRUE(writer.write_be32(base + 0x9c, sector_size));
        EXPECT_TRUE(writer.write_be32(base + 0xa0, sectors));
        EXPECT_TRUE(writer.write_be32(base + 0xa8, 3));
        EXPECT_TRUE(writer.write_be32(base + 0xac, sectors - 3));
    }

    const auto partition = 3U * sector_size;
    write_magic(bytes, partition);
    write_ascii(bytes, partition + 0x40, "Deep Chain");
    EXPECT_TRUE(writer.write_be32(partition + 0x80, 2));
    EXPECT_TRUE(writer.write_be32(partition + 0x90, cluster_count));
    EXPECT_TRUE(writer.write_be32(partition + 0x98, 2));
    EXPECT_TRUE(writer.write_be32(partition + 0x94, 2));
    EXPECT_TRUE(writer.write_be32(partition + 0x9c, 3));
    EXPECT_TRUE(writer.write_be32(partition + 0xa4, index_cluster));
    EXPECT_TRUE(writer.write_be32(partition + 0xa8, static_cast<std::uint32_t>(index_blocks)));
    std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(partition), 1024,
                bytes.begin() + static_cast<std::ptrdiff_t>(partition + 1024));

    const auto index = (3U + index_cluster * 2U) * sector_size;
    for (std::size_t directory = 0; directory < directory_count; ++directory) {
        const auto record =
            index + (directory / records_per_block) * index_block_size + (directory % records_per_block) * record_size;
        const auto payload_cluster = first_payload_cluster + static_cast<std::uint32_t>(directory);
        EXPECT_TRUE(writer.write_be16(record, 1));
        EXPECT_TRUE(writer.write_be16(record + 4U, 1));
        EXPECT_TRUE(writer.write_be32(record + 6U, 96));
        EXPECT_TRUE(writer.write_be32(record + 0x0aU, payload_cluster));
        EXPECT_TRUE(writer.write_be32(record + 0x0eU, 1));
        EXPECT_TRUE(writer.write_be32(record + 0x12U, 96));

        const auto payload = (3U + payload_cluster * 2U) * sector_size;
        const auto directory_id = static_cast<std::uint32_t>(directory + 1U);
        const auto parent_id = directory == 0U ? directory_id : directory_id - 1U;
        write_directory_entry(writer, bytes, payload, ".", directory_id);
        write_directory_entry(writer, bytes, payload + 32U, "..", parent_id);
        if (directory + 1U < directory_count)
            write_directory_entry(writer, bytes, payload + 64U, "child", directory_id + 1U);

        const auto bitmap = (3U + 3U * 2U) * sector_size;
        bytes[bitmap + payload_cluster / 8U] |= static_cast<std::byte>(0x80U >> (payload_cluster & 7U));
    }
    mirror_fixture_allocation_bitmap(bytes, partition, (3U + 3U * 2U) * sector_size);
    return bytes;
}

std::vector<std::byte> large_object_fixture() {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    const auto index = 11U * sector_size;
    EXPECT_TRUE(writer.write_be16(index + 4, 200));
    EXPECT_TRUE(writer.write_be32(index + 6, 200000));
    EXPECT_TRUE(writer.write_be32(index + 0x0e, 200));
    EXPECT_TRUE(writer.write_be32(index + 0x12, 200000));
    const auto payload = 15U * sector_size;
    std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(payload), 512, std::byte{});
    write_ascii(bytes, payload, "FSFSDEV3SPLXSMPL");
    write_ascii(bytes, payload + 0x32, "Large waveform");
    const auto bitmap = 9U * sector_size;
    std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(bitmap), 128, std::byte{});
    for (std::uint32_t cluster = 6; cluster < 206; ++cluster) {
        bytes[bitmap + cluster / 8U] |= static_cast<std::byte>(0x80U >> (cluster & 7U));
    }
    mirror_fixture_allocation_bitmap(bytes, 3U * sector_size, bitmap);
    return bytes;
}

std::vector<std::byte> continuation_fixture(bool cycle) {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    const auto index = 11U * sector_size;
    constexpr std::uint16_t extent_count = 48;
    EXPECT_TRUE(writer.write_be16(index, extent_count));
    EXPECT_TRUE(writer.write_be16(index + 4, extent_count));
    EXPECT_TRUE(writer.write_be32(index + 6, 96));
    EXPECT_TRUE(writer.write_be32(index + 0x0a, 6));

    const auto old_payload = 15U * sector_size;
    const std::vector<std::byte> logical(bytes.begin() + static_cast<std::ptrdiff_t>(old_payload),
                                         bytes.begin() + static_cast<std::ptrdiff_t>(old_payload + 96U));
    std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(old_payload), 1024, std::byte{});
    EXPECT_TRUE(writer.write_be32(old_payload, cycle ? 1U : extent_count));
    EXPECT_TRUE(writer.write_be32(old_payload + 8, cycle ? 6U : 0U));
    const auto written_extents = cycle ? 1U : extent_count;
    for (std::uint32_t extent = 0; extent < written_extents; ++extent) {
        const auto item = old_payload + 12U + extent * 12U;
        EXPECT_TRUE(writer.write_be32(item, 7U + extent));
        EXPECT_TRUE(writer.write_be32(item + 4, 1));
        EXPECT_TRUE(writer.write_be32(item + 8, 2));
        const auto target = (3U + (7U + extent) * 2U) * sector_size;
        std::copy_n(logical.begin() + static_cast<std::ptrdiff_t>(extent * 2U), 2,
                    bytes.begin() + static_cast<std::ptrdiff_t>(target));
    }
    const auto bitmap = 9U * sector_size;
    std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(bitmap), 128, std::byte{});
    const auto last_cluster = cycle ? 7U : 54U;
    for (std::uint32_t cluster = 6; cluster <= last_cluster; ++cluster) {
        bytes[bitmap + cluster / 8U] |= static_cast<std::byte>(0x80U >> (cluster & 7U));
    }
    mirror_fixture_allocation_bitmap(bytes, 3U * sector_size, bitmap);
    return bytes;
}

std::vector<std::byte> continuation_cross_linked_fixture() {
    auto bytes = continuation_fixture(false);
    axk::ByteWriter writer{bytes};
    constexpr auto record = 11U * sector_size + 72U;
    EXPECT_TRUE(writer.write_be16(record, 1U));
    EXPECT_TRUE(writer.write_be16(record + 4U, 1U));
    EXPECT_TRUE(writer.write_be32(record + 6U, 96U));
    EXPECT_TRUE(writer.write_be32(record + 0x0aU, 6U));
    EXPECT_TRUE(writer.write_be32(record + 0x0eU, 1U));
    EXPECT_TRUE(writer.write_be32(record + 0x12U, 96U));
    return bytes;
}

std::vector<std::byte> alternating_object_fixture() {
    auto bytes = large_object_fixture();
    constexpr std::array prefix{
        std::byte{'F'}, std::byte{0x55}, std::byte{'F'}, std::byte{0xaa}, std::byte{'D'}, std::byte{0x55},
        std::byte{'V'}, std::byte{0xaa}, std::byte{'S'}, std::byte{0x55}, std::byte{'L'}, std::byte{0xaa},
        std::byte{'S'}, std::byte{0x55}, std::byte{'P'}, std::byte{0xaa},
    };
    std::copy(prefix.begin(), prefix.end(), bytes.begin() + 15U * sector_size);
    return bytes;
}

class TrackingReader final : public axk::RandomAccessReader {
  public:
    explicit TrackingReader(std::vector<std::byte> bytes) : memory_{std::move(bytes)} {}

    [[nodiscard]] std::uint64_t size() const noexcept override { return memory_.size(); }

    [[nodiscard]] axk::Result<void> read_exact_at(std::uint64_t offset,
                                                  std::span<std::byte> destination) const override {
        reads.emplace_back(offset, destination.size());
        return memory_.read_exact_at(offset, destination);
    }

    mutable std::vector<std::pair<std::uint64_t, std::size_t>> reads;

  private:
    axk::MemoryReader memory_;
};

class SparseReader final : public axk::RandomAccessReader {
  public:
    explicit SparseReader(std::uint64_t size) : size_{size} {}

    void add(std::uint64_t offset, std::vector<std::byte> bytes) { patches_.emplace_back(offset, std::move(bytes)); }

    [[nodiscard]] std::uint64_t size() const noexcept override { return size_; }

    [[nodiscard]] axk::Result<void> read_exact_at(std::uint64_t offset,
                                                  std::span<std::byte> destination) const override {
        const auto end = axk::checked_add(offset, destination.size());
        if (!end || *end > size_) {
            return std::unexpected{
                axk::make_error(axk::ErrorCode::io_short_read, axk::ErrorCategory::io, "sparse fixture short read")};
        }
        std::fill(destination.begin(), destination.end(), std::byte{});
        for (const auto &[patch_offset, patch] : patches_) {
            const auto patch_end = patch_offset + patch.size();
            const auto overlap_start = std::max(offset, patch_offset);
            const auto overlap_end = std::min(*end, patch_end);
            if (overlap_start >= overlap_end) {
                continue;
            }
            std::copy(patch.begin() + static_cast<std::ptrdiff_t>(overlap_start - patch_offset),
                      patch.begin() + static_cast<std::ptrdiff_t>(overlap_end - patch_offset),
                      destination.begin() + static_cast<std::ptrdiff_t>(overlap_start - offset));
        }
        return {};
    }

  private:
    std::uint64_t size_{};
    std::vector<std::pair<std::uint64_t, std::vector<std::byte>>> patches_;
};

std::shared_ptr<SparseReader> sparse_geometry_fixture(std::uint64_t total_sectors, std::uint8_t partition_count) {
    auto sparse = std::make_shared<SparseReader>(total_sectors * sector_size);
    std::vector<std::byte> superblock(sector_size);
    axk::ByteWriter superblock_writer{superblock};
    write_magic(superblock, 0);
    EXPECT_TRUE(superblock_writer.write_be32(0x9c, sector_size));
    EXPECT_TRUE(superblock_writer.write_be32(0xa0, static_cast<std::uint32_t>(total_sectors)));
    const auto slot_span = std::min<std::uint64_t>((total_sectors - 2U) / partition_count, 2'097'151U);
    for (std::uint8_t index = 0; index < partition_count; ++index) {
        const auto start = 3U + static_cast<std::uint64_t>(index) * slot_span;
        const auto count = slot_span - 1U;
        EXPECT_TRUE(superblock_writer.write_be32(0xa8U + index * 8U, static_cast<std::uint32_t>(start)));
        EXPECT_TRUE(superblock_writer.write_be32(0xacU + index * 8U, static_cast<std::uint32_t>(count)));
        std::vector<std::byte> header(1024);
        axk::ByteWriter header_writer{header};
        write_magic(header, 0);
        write_ascii(header, 0x40, "Partition " + std::to_string(index));
        EXPECT_TRUE(header_writer.write_be32(0x80, 2));
        EXPECT_TRUE(header_writer.write_be32(0x98, 2));
        EXPECT_TRUE(header_writer.write_be32(0x90, static_cast<std::uint32_t>(count / 2U)));
        EXPECT_TRUE(header_writer.write_be32(0x94, 2));
        const auto bitmap_bytes = (count / 2U + 7U) / 8U;
        const auto bitmap_clusters = (bitmap_bytes + 1023U) / 1024U;
        EXPECT_TRUE(header_writer.write_be32(0x9c, static_cast<std::uint32_t>(2U + bitmap_clusters)));
        EXPECT_TRUE(header_writer.write_be32(0xa4, static_cast<std::uint32_t>(2U + 2U * bitmap_clusters)));
        EXPECT_TRUE(header_writer.write_be32(0xa8, 358));
        const auto header_offset = start * sector_size;
        sparse->add(header_offset, header);
        sparse->add(header_offset + 1024U, std::move(header));
    }
    sparse->add(0, superblock);
    sparse->add(sector_size, std::move(superblock));
    return sparse;
}

TEST(SfsReader, MatchesMaintainedSemanticContractsOnFixtures) {
    struct Expected {
        std::string_view filename;
        std::uint32_t allocated;
        std::uint64_t free_kib;
        std::size_t record_count;
        std::string_view last_known_type;
        std::string_view last_known_name;
    };
    constexpr std::array cases{
        Expected{"HD00_512_single_sbnk_authored.hds", 447, 213, 26, "SBNK", "_NewSample"},
        Expected{"HD00_512_multi_sbnk_authored.hds", 477, 183, 41, "SBNK", "JS03   *********"},
    };
    const auto root = std::filesystem::path{AXK_SOURCE_ROOT} / "tests/fixtures/images/sampler-authored";

    for (const auto &expected : cases) {
        const auto result = axk::open_image(root / expected.filename);
        ASSERT_TRUE(result) << expected.filename;
        ASSERT_EQ(result->partitions().size(), 1U) << expected.filename;
        const auto &partition = result->partitions()[0];
        EXPECT_EQ(partition.cluster_count, 1022U);
        EXPECT_EQ(partition.directory_index_span_clusters, 358U);
        EXPECT_EQ(partition.allocation.bitmap_copy1.used_cluster_count, expected.allocated);
        EXPECT_EQ(partition.allocation.bitmap_copy2.used_cluster_count, expected.allocated);
        EXPECT_TRUE(partition.allocation.stored_copies_match);
        EXPECT_EQ(partition.allocation.reconstructed_used_cluster_count, expected.allocated);
        ASSERT_TRUE(partition.allocation.free_space);
        EXPECT_EQ(partition.allocation.free_space->sampler_visible_free_kib, expected.free_kib);
        ASSERT_EQ(partition.records.size(), expected.record_count);
        const auto &last = partition.records.back();
        EXPECT_EQ(last.object_type, expected.last_known_type);
        EXPECT_EQ(last.object_name, expected.last_known_name);
        EXPECT_TRUE(partition.allocation.bitmap_copy1.marked_used_without_index_extent.empty());
        EXPECT_TRUE(partition.allocation.bitmap_copy1.index_extent_marked_free.empty());
        EXPECT_TRUE(partition.allocation.bitmap_copy2.marked_used_without_index_extent.empty());
        EXPECT_TRUE(partition.allocation.bitmap_copy2.index_extent_marked_free.empty());
    }
}

} // namespace

TEST(SfsFreeSpace, MatchesHardwareFormulaAndRejectsImpossibleGeometry) {
    const auto result = axk::calculate_sfs_free_space(1000, 100, 305, 1024);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->reserved_cluster_count, 100U);
    EXPECT_EQ(result->free_cluster_count, 595U);
    EXPECT_EQ(result->sampler_visible_free_kib, 595U);
    EXPECT_FALSE(axk::calculate_sfs_free_space(100, 101, 0));
    EXPECT_FALSE(axk::calculate_sfs_free_space(100, 50, 51));
}

TEST(SfsReader, ParsesDuplicatedGeometryDirectoriesAllocationAndFreeSpace) {
    auto reader = std::make_shared<axk::MemoryReader>(image_fixture());
    const auto result = axk::open_image(reader, "fixture.hds");
    ASSERT_TRUE(result) << axk::render_error(result.error());
    EXPECT_EQ(result->image_size_bytes(), 2048U * sector_size);
    EXPECT_TRUE(result->backup_superblock_matches());
    ASSERT_EQ(result->partitions().size(), 1U);
    const auto &partition = result->partitions()[0];
    EXPECT_EQ(partition.name, "Test Partition");
    EXPECT_TRUE(partition.backup_header_matches);
    ASSERT_EQ(partition.records.size(), 1U);
    EXPECT_EQ(partition.records[0].payload_kind, axk::PayloadKind::directory);
    ASSERT_EQ(partition.records[0].directory_entries.size(), 3U);
    EXPECT_EQ(partition.records[0].directory_entries[2].name, "Samples");
    EXPECT_EQ(partition.allocation.bitmap_copy1.used_cluster_count, 1U);
    EXPECT_EQ(partition.allocation.bitmap_copy2.used_cluster_count, 1U);
    EXPECT_TRUE(partition.allocation.stored_copies_match);
    EXPECT_EQ(partition.allocation.reconstructed_used_cluster_count, 1U);
    ASSERT_TRUE(partition.allocation.free_space);
    EXPECT_EQ(partition.allocation.free_space->reserved_cluster_count, 6U);
    EXPECT_EQ(partition.allocation.free_space->free_cluster_count, 1015U);
}

TEST(SfsReader, RejectsHeaderClusterCountBeyondPhysicalPartitionCapacity) {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    constexpr auto primary_partition_header = 3U * sector_size;
    constexpr auto backup_partition_header = primary_partition_header + 1024U;
    ASSERT_TRUE(writer.write_be32(primary_partition_header + 0x90U, std::numeric_limits<std::uint32_t>::max()));
    ASSERT_TRUE(writer.write_be32(backup_partition_header + 0x90U, std::numeric_limits<std::uint32_t>::max()));

    auto reader = std::make_shared<axk::MemoryReader>(std::move(bytes));
    const auto result = axk::open_image(reader, "oversized-cluster-count.hds");
    ASSERT_TRUE(result);
    EXPECT_TRUE(result->partitions().empty());
    EXPECT_TRUE(std::ranges::any_of(result->diagnostics(), [](const axk::Error &error) {
        return error.code == axk::ErrorCode::container_invalid_geometry &&
               error.message.find("physical sector capacity") != std::string::npos;
    }));
}

TEST(SfsReader, RejectsAllocationBitmapThatPointsIntoANeighboringPartition) {
    constexpr std::uint64_t total_sectors = 20'002U;
    constexpr std::uint32_t neighboring_partition_cluster = 5'000U;
    constexpr std::uint64_t first_partition_start = 3U;
    constexpr std::uint64_t partition_slot_sectors = 10'000U;
    auto reader = sparse_geometry_fixture(total_sectors, 2U);
    const auto encoded_cluster = std::vector{
        static_cast<std::byte>((neighboring_partition_cluster >> 24U) & 0xffU),
        static_cast<std::byte>((neighboring_partition_cluster >> 16U) & 0xffU),
        static_cast<std::byte>((neighboring_partition_cluster >> 8U) & 0xffU),
        static_cast<std::byte>(neighboring_partition_cluster & 0xffU),
    };
    reader->add(first_partition_start * sector_size + 0x9cU, encoded_cluster);
    reader->add(first_partition_start * sector_size + 1024U + 0x9cU, encoded_cluster);

    const auto result = axk::open_image(reader, "cross-partition-bitmap.hds");
    ASSERT_TRUE(result);
    ASSERT_EQ(result->partitions().size(), 1U);
    EXPECT_EQ(result->partitions().front().index.value, 1U);
    EXPECT_TRUE(std::ranges::any_of(result->diagnostics(), [](const axk::Error &error) {
        return error.code == axk::ErrorCode::container_invalid_geometry &&
               error.message.find("bitmap/index regions overlap or exceed") != std::string::npos;
    }));
    EXPECT_EQ(first_partition_start + neighboring_partition_cluster * 2U,
              first_partition_start + partition_slot_sectors);
}

TEST(SfsReader, AppliesConfiguredDirectoryRecordAndDepthBounds) {
    axk::OpenOptions record_options;
    record_options.max_directory_records = 0;
    auto record_reader = std::make_shared<axk::MemoryReader>(image_fixture());
    const auto record_result = axk::open_image(record_reader, "directory-record-limit.hds", record_options);
    ASSERT_TRUE(record_result);
    EXPECT_TRUE(std::ranges::any_of(record_result->partitions()[0].diagnostics, [](const axk::Error &error) {
        return error.code == axk::ErrorCode::object_malformed &&
               error.message.find("directory record count") != std::string::npos;
    }));

    auto deep_bytes = deep_directory_fixture(1'500U);
    auto depth_reader = std::make_shared<axk::MemoryReader>(deep_bytes);
    const auto depth_result = axk::open_image(depth_reader, "deep-directory-chain.hds");
    ASSERT_TRUE(depth_result);
    ASSERT_EQ(depth_result->partitions().size(), 1U);
    EXPECT_TRUE(std::ranges::any_of(depth_result->partitions()[0].diagnostics, [](const axk::Error &error) {
        return error.code == axk::ErrorCode::object_malformed &&
               error.message.find("directory depth") != std::string::npos;
    }));

    axk::OpenOptions expanded_options;
    expanded_options.max_directory_depth = 2'000U;
    auto expanded_reader = std::make_shared<axk::MemoryReader>(std::move(deep_bytes));
    const auto expanded_result = axk::open_image(expanded_reader, "allowed-deep-directory-chain.hds", expanded_options);
    ASSERT_TRUE(expanded_result);
    ASSERT_EQ(expanded_result->partitions().size(), 1U);
    EXPECT_FALSE(std::ranges::any_of(expanded_result->partitions()[0].diagnostics, [](const axk::Error &error) {
        return error.message.find("directory depth") != std::string::npos;
    }));
}

TEST(SfsReader, AppliesConfiguredAllocationBitmapMemoryBound) {
    axk::OpenOptions options;
    options.max_allocation_bitmap_bytes = 1U;
    auto reader = std::make_shared<axk::MemoryReader>(image_fixture());
    const auto result = axk::open_image(reader, "bitmap-memory-limit.hds", options);
    ASSERT_TRUE(result);
    EXPECT_TRUE(result->partitions().empty());
    EXPECT_TRUE(std::ranges::any_of(result->diagnostics(), [](const axk::Error &error) {
        return error.code == axk::ErrorCode::container_invalid_geometry &&
               error.message.find("configured memory bound") != std::string::npos;
    }));
}

TEST(SfsReader, KeepsBackupDisagreementAsDiagnostic) {
    auto bytes = image_fixture();
    bytes[sector_size + 0x80] = std::byte{0x55};
    auto reader = std::make_shared<axk::MemoryReader>(std::move(bytes));
    const auto result = axk::open_image(reader, "fixture.hds");
    ASSERT_TRUE(result);
    EXPECT_FALSE(result->backup_superblock_matches());
    ASSERT_FALSE(result->diagnostics().empty());
    EXPECT_EQ(result->diagnostics()[0].code, axk::ErrorCode::container_backup_mismatch);
    const auto validation = axk::validate_semantics(*result, {}, {});
    EXPECT_NE(std::ranges::find(validation.issues, "SFS_SUPERBLOCK_BACKUP_MISMATCH", &axk::ValidationIssue::code),
              validation.issues.end());
    EXPECT_EQ(std::ranges::find(validation.issues, "SFS_CONTAINER_METADATA_INVALID", &axk::ValidationIssue::code),
              validation.issues.end());
}

TEST(SfsReader, InventoryReadsOnlyAnObjectPrefixNotWaveformPayload) {
    auto reader = std::make_shared<TrackingReader>(large_object_fixture());
    const auto result = axk::open_image(reader, "large-object.hds");
    ASSERT_TRUE(result);
    ASSERT_EQ(result->partitions().size(), 1U);
    ASSERT_EQ(result->partitions()[0].records.size(), 1U);
    EXPECT_EQ(result->partitions()[0].records[0].object_name, "Large waveform");

    constexpr std::uint64_t payload_offset = 15U * sector_size;
    std::vector<std::size_t> payload_read_sizes;
    for (const auto &[offset, count] : reader->reads) {
        if (offset >= payload_offset) {
            payload_read_sizes.push_back(count);
        }
    }
    ASSERT_EQ(payload_read_sizes.size(), 1U);
    EXPECT_EQ(payload_read_sizes[0], 512U);
}

TEST(SfsReader, KeepsThirdPartyAlternatingByteRecordUnknown) {
    auto reader = std::make_shared<axk::MemoryReader>(alternating_object_fixture());
    const auto result = axk::open_image(reader, "alternating-object.hds");
    ASSERT_TRUE(result);
    ASSERT_EQ(result->partitions().size(), 1U);
    ASSERT_EQ(result->partitions()[0].records.size(), 1U);
    const auto &record = result->partitions()[0].records[0];
    EXPECT_EQ(record.payload_kind, axk::PayloadKind::unknown);
    EXPECT_TRUE(record.object_type.empty());
    EXPECT_TRUE(record.object_name.empty());
}

TEST(SfsReader, KeepsLiveEmptyFilesWithoutAllocatingPayloadClusters) {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    constexpr auto index = 11U * sector_size + 4U * 72U;
    ASSERT_TRUE(writer.write_be32(index + 0x42U, 0x9e000000U));
    ASSERT_TRUE(writer.write_be16(index + 0x46U, 1U));
    auto reader = std::make_shared<axk::MemoryReader>(std::move(bytes));
    const auto image = axk::open_image(reader, "empty-file.hds");
    ASSERT_TRUE(image) << image.error().message;
    const auto &partition = image->partitions().front();
    const auto file = std::ranges::find(partition.records, axk::SfsId{4U}, &axk::IndexRecord::sfs_id);
    ASSERT_NE(file, partition.records.end());
    EXPECT_EQ(file->data_size, 0U);
    EXPECT_EQ(file->cluster_count, 0U);
    EXPECT_TRUE(file->extents.empty());
    EXPECT_EQ(file->attributes, 0x9e000000U);
    EXPECT_EQ(file->link_count, 1U);
    EXPECT_EQ(partition.allocation.reconstructed_used_cluster_count, 1U);
    EXPECT_TRUE(partition.diagnostics.empty());
    const auto payload = image->read_record_data(partition.index, file->sfs_id, 0U);
    ASSERT_TRUE(payload) << payload.error().message;
    EXPECT_TRUE(payload->empty());
    EXPECT_FALSE(image->read_record_range(partition.index, file->sfs_id, 0U, 1U));
}

TEST(SfsReader, DoesNotTreatDeletedOrMalformedEmptySlotsAsLiveFiles) {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    constexpr auto index = 11U * sector_size + 4U * 72U;
    ASSERT_TRUE(writer.write_be32(index + 0x42U, 0x1e000000U));
    ASSERT_TRUE(writer.write_be32(index + 72U + 0x42U, 0x9e000000U));
    ASSERT_TRUE(writer.write_be32(index + 72U + 6U, 1U));
    const auto image = axk::open_image(std::make_shared<axk::MemoryReader>(std::move(bytes)), "invalid-empty.hds");
    ASSERT_TRUE(image);
    const auto &partition = image->partitions().front();
    EXPECT_EQ(partition.records.size(), 1U);
    EXPECT_TRUE(std::ranges::any_of(partition.diagnostics, [](const axk::Error &error) {
        return error.code == axk::ErrorCode::object_malformed && error.context.raw_offset == index + 72U;
    }));
}

TEST(SfsReader, EnumeratesEverySupportedPartitionCountAtMinimumAndTwoGiB) {
    constexpr std::uint64_t two_gib_sectors = (std::uint64_t{2} * 1024U * 1024U * 1024U) / sector_size;
    for (std::uint8_t count = 1; count <= 8; ++count) {
        for (const auto total_sectors : {
                 2U + static_cast<std::uint64_t>(count) * 2046U,
                 two_gib_sectors,
             }) {
            const auto reader = sparse_geometry_fixture(total_sectors, count);
            const auto result = axk::open_image(reader, "sparse-geometry.hds");
            ASSERT_TRUE(result) << "partitions=" << static_cast<unsigned int>(count) << " sectors=" << total_sectors;
            ASSERT_EQ(result->partitions().size(), count);
            for (std::uint8_t index = 0; index < count; ++index) {
                EXPECT_EQ(result->partitions()[index].index.value, index);
                EXPECT_EQ(result->partitions()[index].name, "Partition " + std::to_string(index));
            }
        }
    }
}

TEST(SfsReader, ResolvesFragmentedFortyEightExtentDirectoryAndListAllocation) {
    auto reader = std::make_shared<axk::MemoryReader>(continuation_fixture(false));
    const auto result = axk::open_image(reader, "fragmented.hds");
    ASSERT_TRUE(result);
    ASSERT_EQ(result->partitions().size(), 1U);
    const auto &partition = result->partitions()[0];
    ASSERT_EQ(partition.records.size(), 1U);
    const auto &record = partition.records[0];
    EXPECT_EQ(record.extents.size(), 48U);
    EXPECT_EQ(record.continuation_clusters, std::vector<std::uint32_t>{6});
    EXPECT_EQ(record.payload_kind, axk::PayloadKind::directory);
    ASSERT_EQ(record.directory_entries.size(), 3U);
    EXPECT_EQ(record.directory_entries[2].name, "Samples");
    EXPECT_EQ(partition.allocation.bitmap_copy1.used_cluster_count, 49U);
    EXPECT_EQ(partition.allocation.bitmap_copy2.used_cluster_count, 49U);
    ASSERT_EQ(partition.allocation.bitmap_copy2.used_cluster_ranges.size(), 1U);
    EXPECT_EQ(partition.allocation.bitmap_copy2.used_cluster_ranges[0].start_cluster, 6U);
    EXPECT_EQ(partition.allocation.bitmap_copy2.used_cluster_ranges[0].end_cluster, 54U);
    EXPECT_TRUE(partition.allocation.stored_copies_match);
    EXPECT_EQ(partition.allocation.reconstructed_used_cluster_count, 49U);
    EXPECT_TRUE(partition.allocation.bitmap_copy1.marked_used_without_index_extent.empty());
    EXPECT_TRUE(partition.allocation.bitmap_copy1.index_extent_marked_free.empty());
    EXPECT_TRUE(partition.allocation.bitmap_copy2.marked_used_without_index_extent.empty());
    EXPECT_TRUE(partition.allocation.bitmap_copy2.index_extent_marked_free.empty());

    const auto complete = result->read_record_data(partition.index, record.sfs_id, record.data_size);
    ASSERT_TRUE(complete) << complete.error().message;
    const auto range = result->read_record_range(partition.index, record.sfs_id, 1U, 7U);
    ASSERT_TRUE(range) << range.error().message;
    ASSERT_EQ(range->size(), 7U);
    EXPECT_TRUE(std::ranges::equal(*range, std::span{*complete}.subspan(1U, 7U)));
    const auto invalid = result->read_record_range(partition.index, record.sfs_id, record.data_size - 2U, 4U);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error().code, axk::ErrorCode::out_of_bounds);
}

TEST(SfsReader, ReportsContinuationCycleAndBitmapMismatchWithoutRepair) {
    auto cycle_reader = std::make_shared<axk::MemoryReader>(continuation_fixture(true));
    const auto cycle = axk::open_image(cycle_reader, "cycle.hds");
    ASSERT_TRUE(cycle);
    ASSERT_EQ(cycle->partitions().size(), 1U);
    const auto &cycle_partition = cycle->partitions()[0];
    EXPECT_EQ(cycle_partition.allocation.invalid_extent_record_count, 1U);
    EXPECT_TRUE(std::any_of(cycle_partition.diagnostics.begin(), cycle_partition.diagnostics.end(),
                            [](const axk::Error &error) { return error.code == axk::ErrorCode::allocation_cycle; }));

    auto mismatch_bytes = continuation_fixture(false);
    const auto bitmap = 9U * sector_size;
    mismatch_bytes[bitmap + 54U / 8U] &= static_cast<std::byte>(0xffU ^ (0x80U >> (54U & 7U)));
    auto mismatch_reader = std::make_shared<axk::MemoryReader>(std::move(mismatch_bytes));
    const auto mismatch = axk::open_image(mismatch_reader, "mismatch.hds");
    ASSERT_TRUE(mismatch);
    const auto &allocation = mismatch->partitions()[0].allocation;
    const auto &ranges = allocation.bitmap_copy2.index_extent_marked_free;
    ASSERT_EQ(ranges.size(), 1U);
    EXPECT_EQ(ranges[0].start_cluster, 54U);
    EXPECT_EQ(ranges[0].end_cluster, 54U);
    EXPECT_FALSE(allocation.stored_copies_match);
    ASSERT_EQ(allocation.copy1_not_copy2.size(), 1U);
    EXPECT_EQ(allocation.copy1_not_copy2[0].start_cluster, 54U);
    const auto validation = axk::validate_semantics(*mismatch, {}, {});
    const auto issue = std::ranges::find(validation.issues, "SFS_ALLOCATION_MISMATCH", &axk::ValidationIssue::code);
    ASSERT_NE(issue, validation.issues.end());
    EXPECT_NE(issue->message.find("bitmap copy 2 has 0 used-without-extent and 1 extent-marked-free"),
              std::string::npos);
    EXPECT_NE(std::ranges::find(validation.issues, "SFS_ALLOCATION_BITMAP_COPIES_DIFFER", &axk::ValidationIssue::code),
              validation.issues.end());
}

TEST(SfsReader, MutationSafetyDoesNotDependOnRetainedMismatchRanges) {
    auto bytes = continuation_fixture(false);
    constexpr auto cluster = std::size_t{54U};
    const auto clear_cluster = static_cast<std::byte>(0xffU ^ (0x80U >> (cluster & 7U)));
    bytes[9U * sector_size + cluster / 8U] &= clear_cluster;
    bytes[3U * sector_size + 2048U + cluster / 8U] &= clear_cluster;
    axk::OpenOptions options;
    options.max_mismatch_ranges = 0U;
    const auto result = axk::open_image(std::make_shared<axk::MemoryReader>(std::move(bytes)), "mismatch.hds", options);
    ASSERT_TRUE(result) << result.error().message;

    const auto &allocation = result->partitions().front().allocation;
    EXPECT_TRUE(allocation.stored_copies_match);
    EXPECT_EQ(allocation.stored_copy_mismatch_byte_count, 0U);
    EXPECT_TRUE(allocation.copy1_not_copy2.empty());
    EXPECT_TRUE(allocation.copy2_not_copy1.empty());
    EXPECT_TRUE(allocation.bitmap_copy1.index_extent_marked_free.empty());
    EXPECT_TRUE(allocation.bitmap_copy2.index_extent_marked_free.empty());
    EXPECT_EQ(allocation.bitmap_copy1.index_extent_marked_free_count, 1U);
    EXPECT_EQ(allocation.bitmap_copy2.index_extent_marked_free_count, 1U);
    EXPECT_FALSE(axk::allocation_is_safe_for_mutation(allocation));
    const auto validation = axk::validate_semantics(*result, {}, {});
    EXPECT_NE(std::ranges::find(validation.issues, "SFS_ALLOCATION_MISMATCH", &axk::ValidationIssue::code),
              validation.issues.end());
}

TEST(SfsReader, ReportsExtentByteTotalsThatExceedTheLogicalRecordSize) {
    const auto opened = axk::open_image(std::make_shared<axk::MemoryReader>(extent_byte_total_mismatch_fixture()),
                                        "extent-byte-total-mismatch.hds");

    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_EQ(opened->partitions().size(), 1U);
    const auto &partition = opened->partitions().front();
    EXPECT_EQ(partition.allocation.extent_total_mismatch_count, 0U);
    EXPECT_EQ(partition.allocation.extent_byte_total_mismatch_count, 1U);
    EXPECT_FALSE(axk::allocation_is_safe_for_mutation(partition.allocation));

    const auto validation = axk::validate_semantics(*opened, {}, {});
    EXPECT_NE(std::ranges::find(validation.issues, "SFS_EXTENT_BYTE_TOTAL_MISMATCH", &axk::ValidationIssue::code),
              validation.issues.end());
}

TEST(SfsRepair, RejectsExtentNormalizationWhenAnotherAllocationMismatchExists) {
    auto bytes = extent_byte_total_mismatch_fixture();
    constexpr auto cluster = std::size_t{6U};
    const auto clear_cluster = static_cast<std::byte>(0xffU ^ (0x80U >> (cluster & 7U)));
    bytes[9U * sector_size + cluster / 8U] &= clear_cluster;
    bytes[3U * sector_size + 2048U + cluster / 8U] &= clear_cluster;

    const auto opened =
        axk::open_image(std::make_shared<axk::MemoryReader>(std::move(bytes)), "extent-and-bitmap-mismatch.hds");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto &allocation = opened->partitions().front().allocation;
    EXPECT_TRUE(allocation.stored_copies_match);
    EXPECT_EQ(allocation.extent_byte_total_mismatch_count, 1U);
    EXPECT_EQ(allocation.bitmap_copy1.index_extent_marked_free_count, 1U);
    EXPECT_EQ(allocation.bitmap_copy2.index_extent_marked_free_count, 1U);

    const auto plan = axk::inspect_sfs_extent_layout_repair(*opened);
    ASSERT_FALSE(plan);
    EXPECT_EQ(plan.error().code, axk::ErrorCode::transaction_rejected);
    EXPECT_EQ(plan.error().message, "extent byte totals are not the only allocation inconsistency");
}

TEST(SfsRepair, NormalizesOneMalformedRecordInPlaceAndPreservesItsLogicalPayload) {
    const auto root = std::filesystem::temp_directory_path() / "axklib-sfs-extent-layout-repair";
    const auto source = root / "source.hds";
    const auto output = root / "repaired.hds";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root);
    const auto fixture = extent_byte_total_mismatch_fixture();
    {
        std::ofstream stream{source, std::ios::binary};
        ASSERT_TRUE(stream);
        stream.write(reinterpret_cast<const char *>(fixture.data()), static_cast<std::streamsize>(fixture.size()));
    }

    const auto repaired = axk::repair_sfs_extent_layout(source, output);
    ASSERT_TRUE(repaired) << repaired.error().message;
    ASSERT_EQ(repaired->repairs.size(), 1U);
    EXPECT_EQ(repaired->repairs.front().source_extents.size(), 2U);
    ASSERT_EQ(repaired->repairs.front().replacement_extents.size(), 1U);
    EXPECT_EQ(repaired->repairs.front().replacement_extents.front().cluster_offset, 6U);
    EXPECT_EQ(repaired->repairs.front().replacement_extents.front().cluster_count, 1U);
    EXPECT_EQ(repaired->repairs.front().replacement_extents.front().byte_count, 96U);

    const auto opened = axk::open_image(output);
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_EQ(opened->partitions().front().allocation.extent_byte_total_mismatch_count, 0U);
    EXPECT_TRUE(axk::allocation_is_safe_for_mutation(opened->partitions().front().allocation));
    const auto record =
        std::ranges::find(opened->partitions().front().records, axk::SfsId{0U}, &axk::IndexRecord::sfs_id);
    ASSERT_NE(record, opened->partitions().front().records.end());
    ASSERT_EQ(record->extents.size(), 1U);
    EXPECT_EQ(record->extent_byte_count_total, record->data_size);
    std::filesystem::remove_all(root, error);
}

TEST(SfsRepair, NormalizesMultipleDirectAndContinuationRecordsInOneCopy) {
    const auto root = std::filesystem::temp_directory_path() / "axklib-sfs-multi-extent-layout-repair";
    const auto source = root / "source.hds";
    const auto output = root / "repaired.hds";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root);
    const auto fixture = multiple_extent_byte_total_mismatch_fixture();
    {
        std::ofstream stream{source, std::ios::binary};
        ASSERT_TRUE(stream);
        stream.write(reinterpret_cast<const char *>(fixture.data()), static_cast<std::streamsize>(fixture.size()));
    }

    const auto source_image = axk::open_image(source);
    ASSERT_TRUE(source_image) << source_image.error().message;
    const auto plan = axk::inspect_sfs_extent_layout_repair(*source_image);
    ASSERT_TRUE(plan) << plan.error().message;
    ASSERT_EQ(plan->targets.size(), 2U);
    EXPECT_EQ(plan->targets[0].replacement_extents.size(), 48U);
    EXPECT_EQ(plan->targets[0].replacement_continuation_clusters, std::vector<std::uint32_t>{6U});
    EXPECT_EQ(plan->targets[1].replacement_extents.size(), 1U);

    const auto repaired = axk::repair_sfs_extent_layout(source, output);
    ASSERT_TRUE(repaired) << repaired.error().message;
    ASSERT_EQ(repaired->repairs.size(), 2U);

    const auto opened = axk::open_image(output);
    ASSERT_TRUE(opened) << opened.error().message;
    const auto &partition = opened->partitions().front();
    EXPECT_EQ(partition.allocation.extent_byte_total_mismatch_count, 0U);
    EXPECT_TRUE(axk::allocation_is_safe_for_mutation(partition.allocation));
    const auto continued = std::ranges::find(partition.records, axk::SfsId{0U}, &axk::IndexRecord::sfs_id);
    ASSERT_NE(continued, partition.records.end());
    ASSERT_EQ(continued->extents.size(), 48U);
    EXPECT_EQ(continued->extents.back().byte_count, 2U);
    EXPECT_EQ(continued->continuation_clusters, std::vector<std::uint32_t>{6U});
    const auto direct = std::ranges::find(partition.records, axk::SfsId{1U}, &axk::IndexRecord::sfs_id);
    ASSERT_NE(direct, partition.records.end());
    ASSERT_EQ(direct->extents.size(), 1U);
    EXPECT_EQ(direct->extents.front().cluster_offset, 55U);
    EXPECT_EQ(direct->extents.front().byte_count, 4U);
    EXPECT_EQ(partition.allocation.bitmap_copy1.used_cluster_count, 50U);
    EXPECT_EQ(partition.allocation.bitmap_copy2.used_cluster_count, 50U);
    std::filesystem::remove_all(root, error);
}

TEST(SfsReader, ReportsEveryClusterWithMultipleAllocationOwners) {
    auto reader = std::make_shared<axk::MemoryReader>(cross_linked_fixture());
    const auto image = axk::open_image(reader, "cross-linked.hds");
    ASSERT_TRUE(image) << image.error().message;
    ASSERT_EQ(image->partitions().size(), 1U);
    const auto &partition = image->partitions().front();
    EXPECT_EQ(partition.allocation.conflicting_cluster_count, 1U);
    ASSERT_EQ(partition.allocation.conflicts.size(), 1U);
    const auto &conflict = partition.allocation.conflicts.front();
    EXPECT_EQ(conflict.cluster, 6U);
    ASSERT_TRUE(conflict.first.record);
    ASSERT_TRUE(conflict.second.record);
    EXPECT_EQ(conflict.first.record->value, 0U);
    EXPECT_EQ(conflict.second.record->value, 1U);
    EXPECT_EQ(conflict.first.kind, axk::AllocationClaimKind::data);
    EXPECT_EQ(conflict.second.kind, axk::AllocationClaimKind::data);
    EXPECT_FALSE(partition.allocation.conflicts_truncated);
    EXPECT_TRUE(std::ranges::any_of(partition.diagnostics, [](const axk::Error &error) {
        return error.code == axk::ErrorCode::allocation_cross_link;
    }));

    const auto validation = axk::validate_semantics(*image, {}, {});
    EXPECT_NE(std::ranges::find(validation.issues, "SFS_ALLOCATION_CROSS_LINK", &axk::ValidationIssue::code),
              validation.issues.end());
}

TEST(SfsReader, ReportsReservedAndContinuationListOwnershipConflicts) {
    const auto reserved = axk::open_image(std::make_shared<axk::MemoryReader>(reserved_cross_linked_fixture()),
                                          "reserved-cross-link.hds");
    ASSERT_TRUE(reserved) << reserved.error().message;
    const auto &reserved_conflicts = reserved->partitions().front().allocation.conflicts;
    ASSERT_EQ(reserved_conflicts.size(), 1U);
    EXPECT_EQ(reserved_conflicts.front().cluster, 5U);
    EXPECT_EQ(reserved_conflicts.front().first.kind, axk::AllocationClaimKind::reserved);
    EXPECT_FALSE(reserved_conflicts.front().first.record);
    EXPECT_EQ(reserved_conflicts.front().second.kind, axk::AllocationClaimKind::data);
    EXPECT_EQ(reserved_conflicts.front().second.record, axk::SfsId{0U});

    const auto continuation = axk::open_image(std::make_shared<axk::MemoryReader>(continuation_cross_linked_fixture()),
                                              "continuation-cross-link.hds");
    ASSERT_TRUE(continuation) << continuation.error().message;
    const auto &continuation_conflicts = continuation->partitions().front().allocation.conflicts;
    ASSERT_EQ(continuation_conflicts.size(), 1U);
    EXPECT_EQ(continuation_conflicts.front().cluster, 6U);
    EXPECT_EQ(continuation_conflicts.front().first.kind, axk::AllocationClaimKind::continuation);
    EXPECT_EQ(continuation_conflicts.front().first.record, axk::SfsId{0U});
    EXPECT_EQ(continuation_conflicts.front().second.kind, axk::AllocationClaimKind::data);
    EXPECT_EQ(continuation_conflicts.front().second.record, axk::SfsId{1U});
}

TEST(SfsReader, ReportsMissingDirectoryTargetsAndChildCycles) {
    auto missing_reader = std::make_shared<axk::MemoryReader>(image_fixture());
    const auto missing = axk::open_image(missing_reader, "missing-link.hds");
    ASSERT_TRUE(missing);
    const auto &missing_diagnostics = missing->partitions()[0].diagnostics;
    EXPECT_TRUE(std::any_of(missing_diagnostics.begin(), missing_diagnostics.end(), [](const axk::Error &error) {
        return error.code == axk::ErrorCode::relationship_unresolved && error.context.object_name == "Samples";
    }));
    const auto missing_validation = axk::validate_semantics(*missing, {}, {});
    EXPECT_NE(
        std::ranges::find(missing_validation.issues, "SFS_DIRECTORY_ENTRY_TARGET_MISSING", &axk::ValidationIssue::code),
        missing_validation.issues.end());

    auto cycle_bytes = image_fixture();
    axk::ByteWriter writer{cycle_bytes};
    const auto directory = 15U * sector_size;
    ASSERT_TRUE(writer.write_be32(directory + 64U + 4U, 0));
    auto cycle_reader = std::make_shared<axk::MemoryReader>(std::move(cycle_bytes));
    const auto cycle = axk::open_image(cycle_reader, "directory-cycle.hds");
    ASSERT_TRUE(cycle);
    const auto &cycle_diagnostics = cycle->partitions()[0].diagnostics;
    EXPECT_TRUE(std::any_of(cycle_diagnostics.begin(), cycle_diagnostics.end(), [](const axk::Error &error) {
        return error.code == axk::ErrorCode::relationship_cycle && error.context.object_name == "Samples";
    }));
}

TEST(SfsReader, PreservesDeletedDirectoryRowsWithoutTreatingThemAsMissingTargets) {
    auto reader = std::make_shared<axk::MemoryReader>(deleted_directory_entry_fixture());
    const auto image = axk::open_image(reader, "deleted-directory-entry.hds");
    ASSERT_TRUE(image) << image.error().message;
    ASSERT_EQ(image->partitions().size(), 1U);
    const auto &partition = image->partitions().front();
    ASSERT_EQ(partition.records.size(), 1U);
    const auto &entries = partition.records.front().directory_entries;
    ASSERT_EQ(entries.size(), 3U);
    EXPECT_EQ(entries[2].state, axk::DirectoryEntryState::deleted);
    EXPECT_EQ(entries[2].raw_link_id, axk::LinkId{0xf0000004U});
    EXPECT_FALSE(entries[2].target_link_id);
    EXPECT_EQ(entries[2].name, "Samples");
    EXPECT_FALSE(std::ranges::any_of(partition.diagnostics, [](const axk::Error &error) {
        return error.code == axk::ErrorCode::relationship_unresolved && error.context.object_name == "Samples";
    }));

    const auto validation = axk::validate_semantics(*image, {}, {});
    EXPECT_EQ(std::ranges::find(validation.issues, "SFS_DIRECTORY_ENTRY_TARGET_MISSING", &axk::ValidationIssue::code),
              validation.issues.end());
}

TEST(SfsReader, PermitsMissingFormatterSupportTargetsOnlyAtThePartitionRoot) {
    auto reader = std::make_shared<axk::MemoryReader>(missing_root_support_entry_fixture());
    const auto image = axk::open_image(reader, "missing-root-support-entry.hds");
    ASSERT_TRUE(image) << image.error().message;
    ASSERT_EQ(image->partitions().size(), 1U);
    const auto &partition = image->partitions().front();
    EXPECT_FALSE(std::ranges::any_of(partition.diagnostics, [](const axk::Error &error) {
        return error.code == axk::ErrorCode::relationship_unresolved && error.context.object_name == "sfserrlog";
    }));

    const auto validation = axk::validate_semantics(*image, {}, {});
    EXPECT_EQ(std::ranges::find(validation.issues, "SFS_DIRECTORY_ENTRY_TARGET_MISSING", &axk::ValidationIssue::code),
              validation.issues.end());
}

TEST(SfsReader, ReadsNativeAttributesSeparatelyFromDirectoryEntrySize) {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    constexpr auto index = 11U * sector_size;
    ASSERT_TRUE(writer.write_be32(index + 0x42U, 0x94646972U));
    ASSERT_TRUE(writer.write_be16(index + 0x46U, 3U));
    const auto image = axk::open_image(std::make_shared<axk::MemoryReader>(std::move(bytes)), "attributes.hds");
    ASSERT_TRUE(image) << image.error().message;
    const auto &record = image->partitions().front().records.front();
    EXPECT_EQ(record.attributes, 0x94646972U);
    EXPECT_EQ(record.link_count, 3U);
    ASSERT_FALSE(record.directory_entries.empty());
    EXPECT_EQ(record.directory_entries.front().entry_size_bytes, 32U);
}

TEST(SfsReader, RejectsNonSfsAndCancellationWithoutPartialContainer) {
    auto bytes = image_fixture();
    std::fill_n(bytes.begin(), 11, std::byte{});
    auto invalid = std::make_shared<axk::MemoryReader>(std::move(bytes));
    const auto rejected = axk::open_image(invalid, "invalid.hds");
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, axk::ErrorCode::container_unrecognized);

    axk::OpenOptions options;
    axk::CancellationSource source;
    source.cancel();
    options.cancellation = source.token();
    auto valid = std::make_shared<axk::MemoryReader>(image_fixture());
    const auto cancelled = axk::open_image(valid, "fixture.hds", options);
    ASSERT_FALSE(cancelled);
    EXPECT_EQ(cancelled.error().code, axk::ErrorCode::operation_cancelled);
}

TEST(SfsReader, ReportsShrunkSuperblockOutOfRangeAndOverlappingPartitionsInDiagnosticsAndValidation) {
    // Two-partition 4096-sector disk truncated by 1 sector so partition 0 fits and partition 1 extends past EOF.
    constexpr std::uint64_t original_sectors = 4096U;
    constexpr std::uint64_t truncated_sectors = 4095U;
    auto full_sparse = sparse_geometry_fixture(original_sectors, 2U);
    std::vector<std::byte> truncated(truncated_sectors * sector_size);
    ASSERT_TRUE(full_sparse->read_exact_at(0U, truncated));

    const auto truncated_reader = std::make_shared<axk::MemoryReader>(truncated);
    const auto opened = axk::open_image(truncated_reader, "shrunk-target.hds");
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_EQ(opened->partitions().size(), 1U);
    EXPECT_EQ(opened->partitions().front().index.value, 0U);
    EXPECT_TRUE(std::ranges::any_of(opened->diagnostics(), [](const axk::Error &error) {
        return error.code == axk::ErrorCode::container_invalid_geometry &&
               error.message.find("SFS superblock declares 4096 sectors") != std::string::npos;
    }));
    EXPECT_TRUE(std::ranges::any_of(opened->diagnostics(), [](const axk::Error &error) {
        return error.code == axk::ErrorCode::container_partition_out_of_range && error.context.partition_index == 1U &&
               error.message.find("partition 1 extends beyond the input image") != std::string::npos;
    }));
    // Raw SFS filesystem editing must also reject shrunk containers even for surviving partition 0.
    const auto raw_shrunk = axk::detail::inspect_sfs_file_edit_support(*opened, axk::PartitionIndex{0U});
    EXPECT_FALSE(raw_shrunk);

    const auto validation = axk::validate_semantics(*opened, {}, {});
    const auto out_of_range =
        std::ranges::find(validation.issues, "SFS_PARTITION_OUT_OF_RANGE", &axk::ValidationIssue::code);
    ASSERT_NE(out_of_range, validation.issues.end());
    EXPECT_EQ(out_of_range->severity, axk::ValidationSeverity::error);
    EXPECT_EQ(out_of_range->sampler_path, "partition 1");
    EXPECT_NE(std::ranges::find(validation.issues, "SFS_CONTAINER_METADATA_INVALID", &axk::ValidationIssue::code),
              validation.issues.end());

    // Overlapping active partition entries in superblock must also be diagnosed and rejected for raw SFS editing.
    auto overlapping = image_fixture();
    axk::ByteWriter writer{overlapping};
    for (const std::size_t sector : {0U, 1U}) {
        const auto base = sector * sector_size;
        ASSERT_TRUE(writer.write_be32(base + 0xb0U, 10U));
        ASSERT_TRUE(writer.write_be32(base + 0xb4U, 100U));
    }
    const auto overlap_reader = std::make_shared<axk::MemoryReader>(std::move(overlapping));
    const auto overlap_opened = axk::open_image(overlap_reader, "overlapping.hds");
    ASSERT_TRUE(overlap_opened) << overlap_opened.error().message;
    EXPECT_TRUE(std::ranges::any_of(overlap_opened->diagnostics(), [](const axk::Error &error) {
        return error.code == axk::ErrorCode::container_invalid_geometry &&
               error.message.find("overlaps partition 0") != std::string::npos;
    }));
    const auto raw_overlap = axk::detail::inspect_sfs_file_edit_support(*overlap_opened, axk::PartitionIndex{0U});
    EXPECT_FALSE(raw_overlap);
}

TEST(SfsReader, ReadsDirectoriesLargerThan64KiBWithDefaultOptions) {
    auto bytes = image_fixture();
    axk::ByteWriter writer{bytes};
    constexpr std::size_t entry_count = 2102U; // '.' + '..' + 2,100 entries = 67,264 bytes (> 64 KiB)
    constexpr std::uint32_t dir_bytes = static_cast<std::uint32_t>(entry_count * 32U);
    constexpr std::uint32_t dir_clusters = (dir_bytes + 1023U) / 1024U; // 66 clusters of 1,024 bytes

    constexpr auto index = 11U * sector_size;
    ASSERT_TRUE(writer.write_be16(index + 4U, static_cast<std::uint16_t>(dir_clusters)));
    ASSERT_TRUE(writer.write_be32(index + 6U, dir_bytes));
    ASSERT_TRUE(writer.write_be32(index + 0x0eU, dir_clusters));
    ASSERT_TRUE(writer.write_be32(index + 0x12U, dir_bytes));
    ASSERT_TRUE(writer.write_be16(index + 0x46U, 2U));

    constexpr auto directory = 15U * sector_size;
    write_directory_entry(writer, bytes, directory, ".", 0U);
    write_directory_entry(writer, bytes, directory + 32U, "..", 0U);
    for (std::size_t i = 2U; i < entry_count; ++i) {
        write_directory_entry(writer, bytes, directory + i * 32U, "Obj_" + std::to_string(i),
                              static_cast<std::uint32_t>(100U + i));
    }
    constexpr auto partition = 3U * sector_size;
    constexpr auto bitmap = 9U * sector_size;
    for (std::uint32_t c = 6U; c < 6U + dir_clusters; ++c) {
        bytes[bitmap + c / 8U] |= static_cast<std::byte>(0x80U >> (c & 7U));
    }
    mirror_fixture_allocation_bitmap(bytes, partition, bitmap);

    const auto reader = std::make_shared<axk::MemoryReader>(std::move(bytes));
    const auto image = axk::open_image(reader, "large-dir.hds");
    ASSERT_TRUE(image) << image.error().message;
    ASSERT_EQ(image->partitions().size(), 1U);
    const auto &opened_partition = image->partitions().front();
    EXPECT_EQ(opened_partition.allocation.extent_total_mismatch_count, 0U);
    const auto &record = opened_partition.records.front();
    EXPECT_EQ(record.directory_entries.size(), entry_count);
    EXPECT_EQ(record.directory_entries.back().name, "Obj_" + std::to_string(entry_count - 1U));
    EXPECT_FALSE(std::ranges::any_of(opened_partition.diagnostics, [](const axk::Error &err) {
        return err.message.find("directory payload exceeds") != std::string::npos;
    }));

    // Verify per-directory and cumulative partition bounds still reject directories exceeding configured caps.
    axk::OpenOptions tight_single;
    tight_single.max_directory_bytes = 64U * 1024U;
    const auto limited_single = axk::open_image(reader, "large-dir.hds", tight_single);
    ASSERT_TRUE(limited_single) << limited_single.error().message;
    ASSERT_EQ(limited_single->partitions().size(), 1U);
    EXPECT_EQ(limited_single->partitions().front().records.front().directory_entries.size(), 16U);
    EXPECT_TRUE(std::ranges::any_of(limited_single->partitions().front().diagnostics, [](const axk::Error &err) {
        return err.message.find("directory payload exceeds") != std::string::npos;
    }));

    axk::OpenOptions tight_total;
    tight_total.max_total_directory_bytes = 64U * 1024U;
    const auto limited_total = axk::open_image(reader, "large-dir.hds", tight_total);
    ASSERT_TRUE(limited_total) << limited_total.error().message;
    ASSERT_EQ(limited_total->partitions().size(), 1U);
    EXPECT_EQ(limited_total->partitions().front().records.front().directory_entries.size(), 16U);
    EXPECT_TRUE(std::ranges::any_of(limited_total->partitions().front().diagnostics, [](const axk::Error &err) {
        return err.message.find("cumulative directory payload exceeds") != std::string::npos;
    }));
}
