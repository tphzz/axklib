#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "axklib/error.hpp"
#include "axklib/export.hpp"
#include "axklib/io.hpp"
#include "axklib/types.hpp"

namespace axk {

inline constexpr std::uint32_t sfs_default_sector_size = 512;
inline constexpr std::size_t sfs_partition_limit = 8;

struct OpenOptions {
    std::size_t max_index_bytes{4U * 1024U * 1024U};
    std::size_t max_directory_bytes{2U * 1024U * 1024U};
    std::size_t max_total_directory_bytes{16U * 1024U * 1024U};
    std::size_t max_directory_records{65'536U};
    std::size_t max_directory_depth{1'024U};
    std::size_t max_allocation_bitmap_bytes{64U * 1024U * 1024U};
    std::size_t max_allocation_owner_bytes{64U * 1024U * 1024U};
    std::size_t max_mismatch_ranges{512};
    std::size_t max_allocation_conflicts{1'024U};
    CancellationToken cancellation;
    ProgressSink *progress{};
};

struct PartitionEntry {
    PartitionIndex index;
    std::uint32_t start_sector{};
    std::uint32_t sector_count{};

    [[nodiscard]] bool active() const noexcept { return start_sector != 0 || sector_count != 0; }
};

struct Superblock {
    std::uint32_t sector_size_bytes{};
    std::uint32_t total_sector_count{};
    std::array<std::byte, 0x1c> unresolved_formatter_words{};
    std::array<PartitionEntry, sfs_partition_limit> partition_entries{};
};

struct Extent {
    std::uint32_t cluster_offset{};
    std::uint32_t cluster_count{};
    std::uint32_t byte_count{};
};

enum class DirectoryEntryState : std::uint8_t { live, deleted };

inline constexpr std::uint32_t sfs_deleted_directory_link_prefix = 0xf0000000U;

[[nodiscard]] constexpr DirectoryEntryState directory_entry_state(LinkId raw_link_id) noexcept {
    return (raw_link_id.value & sfs_deleted_directory_link_prefix) == sfs_deleted_directory_link_prefix
               ? DirectoryEntryState::deleted
               : DirectoryEntryState::live;
}

struct DirectoryEntry {
    std::uint16_t entry_size_bytes{};
    LinkId raw_link_id;
    std::optional<LinkId> target_link_id;
    DirectoryEntryState state{DirectoryEntryState::live};
    std::string name;
    std::uint64_t payload_relative_offset{};
};

enum class PayloadKind : std::uint8_t {
    unknown,
    directory,
    object,
};

struct IndexRecord {
    SfsId sfs_id;
    ByteOffset record_offset;
    std::uint16_t extent_count{};
    std::uint16_t cluster_count{};
    std::uint32_t data_size{};
    std::uint64_t extent_byte_count_total{};
    std::vector<Extent> extents;
    std::vector<std::uint32_t> continuation_clusters;
    PayloadKind payload_kind{PayloadKind::unknown};
    std::string object_type;
    std::string object_name;
    std::optional<LinkId> directory_id;
    std::optional<LinkId> parent_directory_id;
    std::vector<DirectoryEntry> directory_entries;
    std::uint32_t attributes{};
    std::uint16_t link_count{};
};

struct AllocationMismatchRange {
    std::uint32_t start_cluster{};
    std::uint32_t end_cluster{};
};

enum class AllocationClaimKind : std::uint8_t { reserved, data, continuation };

struct AllocationClaim {
    AllocationClaimKind kind{AllocationClaimKind::reserved};
    std::optional<SfsId> record;
};

struct AllocationConflict {
    std::uint32_t cluster{};
    AllocationClaim first;
    AllocationClaim second;
};

struct SfsFreeSpace {
    std::uint32_t total_cluster_count{};
    std::uint32_t reserved_cluster_count{};
    std::uint32_t allocated_cluster_count{};
    std::uint32_t free_cluster_count{};
    std::uint32_t cluster_size_bytes{};
    std::uint64_t free_bytes{};
    std::uint64_t sampler_visible_free_kib{};
};

struct AllocationBitmapSummary {
    std::uint32_t used_cluster_count{};
    std::vector<AllocationMismatchRange> used_cluster_ranges;
    std::uint32_t marked_used_without_index_extent_count{};
    std::uint32_t index_extent_marked_free_count{};
    std::vector<AllocationMismatchRange> marked_used_without_index_extent;
    std::vector<AllocationMismatchRange> index_extent_marked_free;
};

struct AllocationSummary {
    bool bitmap_copy1_valid{true};
    bool bitmap_copy2_valid{true};
    std::uint8_t active_bitmap_copy{1};
    AllocationBitmapSummary bitmap_copy1;
    AllocationBitmapSummary bitmap_copy2;
    bool stored_copies_match{};
    std::uint64_t stored_copy_mismatch_byte_count{};
    std::vector<AllocationMismatchRange> copy1_not_copy2;
    std::vector<AllocationMismatchRange> copy2_not_copy1;
    std::uint32_t reconstructed_used_cluster_count{};
    std::uint32_t invalid_extent_record_count{};
    std::uint32_t extent_total_mismatch_count{};
    std::uint32_t extent_byte_total_mismatch_count{};
    std::uint32_t conflicting_cluster_count{};
    std::vector<AllocationConflict> conflicts;
    bool conflicts_truncated{};
    std::optional<SfsFreeSpace> free_space;
};

struct Partition {
    PartitionIndex index;
    std::string name;
    std::uint32_t start_sector{};
    std::uint32_t sector_count{};
    std::uint32_t cluster_count{};
    std::uint32_t sectors_per_cluster{};
    std::uint32_t large_allocation_unit_clusters{};
    std::uint32_t active_bitmap_cluster{};
    std::uint32_t bitmap_copy1_cluster{};
    std::uint32_t bitmap_copy2_cluster{};
    std::uint32_t directory_index_cluster{};
    std::uint32_t directory_index_span_clusters{};
    bool backup_header_matches{};
    std::array<std::byte, 0x154> unresolved_header_tail{};
    std::vector<IndexRecord> records;
    AllocationSummary allocation;
    std::vector<Error> diagnostics;
};

struct SfsLayoutPartition {
    PartitionIndex index;
    std::string name;
    std::uint32_t start_sector{};
    std::uint32_t sector_count{};
};

struct SfsLayout {
    std::uint32_t sector_size_bytes{};
    std::uint64_t declared_size_bytes{};
    std::vector<SfsLayoutPartition> partitions;
};

// Validates mirrored headers, disjoint partition bounds and metadata geometry.
// Header-only inspection does not inventory files or establish allocation safety.
[[nodiscard]] AXK_API Result<SfsLayout> inspect_sfs_layout(const RandomAccessReader &reader,
                                                           const CancellationToken &cancellation = {});

class AXK_API Container {
  public:
    [[nodiscard]] const std::filesystem::path &source_path() const noexcept;
    [[nodiscard]] std::uint64_t image_size_bytes() const noexcept;
    [[nodiscard]] const Superblock &superblock() const noexcept;
    [[nodiscard]] bool backup_superblock_matches() const noexcept;
    [[nodiscard]] const std::vector<Partition> &partitions() const noexcept;
    [[nodiscard]] const std::vector<Error> &diagnostics() const noexcept;
    [[nodiscard]] Result<std::vector<std::byte>> read_record_data(PartitionIndex partition, SfsId record,
                                                                  std::size_t maximum_bytes,
                                                                  const CancellationToken &cancellation = {}) const;
    [[nodiscard]] Result<std::vector<std::byte>> read_record_range(PartitionIndex partition, SfsId record,
                                                                   std::uint64_t offset, std::size_t size,
                                                                   const CancellationToken &cancellation = {}) const;

  private:
    std::filesystem::path source_path_;
    std::shared_ptr<const RandomAccessReader> reader_;
    Superblock superblock_;
    bool backup_superblock_matches_{};
    std::vector<Partition> partitions_;
    std::vector<Error> diagnostics_;

    friend AXK_API Result<Container> open_image(const std::filesystem::path &, const OpenOptions &);
    friend AXK_API Result<Container> open_image(std::shared_ptr<const RandomAccessReader>, std::filesystem::path,
                                                const OpenOptions &);
};

AXK_API Result<SfsFreeSpace> calculate_sfs_free_space(std::uint32_t cluster_count, std::uint32_t first_payload_cluster,
                                                      std::uint32_t allocated_cluster_count,
                                                      std::uint32_t cluster_size_bytes = 1024);

[[nodiscard]] AXK_API bool allocation_is_safe_for_mutation(const AllocationSummary &allocation) noexcept;

[[nodiscard]] AXK_API bool is_partition_support_root_entry(std::string_view name) noexcept;
[[nodiscard]] AXK_API Result<SfsId> locate_partition_root_record(const Partition &partition);

AXK_API Result<Container> open_image(const std::filesystem::path &path, const OpenOptions &options = {});
AXK_API Result<Container> open_image(std::shared_ptr<const RandomAccessReader> reader,
                                     std::filesystem::path source_path, const OpenOptions &options = {});

} // namespace axk
