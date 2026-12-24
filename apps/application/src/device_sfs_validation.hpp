#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "axklib/sfs.hpp"
#include "axklib/sfs_allocation.hpp"

namespace axk::app::device_detail {

struct SfsConsistencyReport {
    std::vector<std::string> write_blockers;
    std::vector<std::string> warnings;

    [[nodiscard]] bool writable() const noexcept { return write_blockers.empty(); }

    [[nodiscard]] std::vector<std::string> all_warnings() const {
        std::vector<std::string> result = write_blockers;
        result.insert(result.end(), warnings.begin(), warnings.end());
        return result;
    }
};

inline std::string sentence_case_diagnostic(std::string text) {
    if (!text.empty()) {
        const auto ch = static_cast<unsigned char>(text.front());
        if (std::islower(ch) != 0)
            text.front() = static_cast<char>(std::toupper(ch));
        if (text.back() != '.')
            text.push_back('.');
    }
    return text;
}

inline void append_unique_message(std::vector<std::string> &target, std::string message) {
    if (!message.empty() && std::ranges::find(target, message) == target.end())
        target.push_back(std::move(message));
}

inline std::optional<std::string> sfs_container_fatal_blocker(const Container &container) {
    for (const auto &diagnostic : container.diagnostics()) {
        if (diagnostic.code != ErrorCode::container_backup_mismatch)
            return sentence_case_diagnostic(diagnostic.message);
    }
    if (container.partitions().empty())
        return std::string{"No readable Yamaha SFS partitions were found."};
    const auto active_entries = static_cast<std::size_t>(std::ranges::count_if(
        container.superblock().partition_entries, [](const auto &entry) { return entry.active(); }));
    if (active_entries != container.partitions().size())
        return std::string{"One or more active Yamaha SFS partition entries could not be read."};
    return std::nullopt;
}

inline SfsConsistencyReport inspect_sfs_consistency(const Container &container) {
    SfsConsistencyReport report;
    if (container.superblock().sector_size_bytes != 512U) {
        append_unique_message(report.write_blockers,
                              std::format("SFS sector size ({} bytes) is outside the supported 512-byte write profile.",
                                          container.superblock().sector_size_bytes));
    }
    for (const auto &diagnostic : container.diagnostics()) {
        if (diagnostic.code == ErrorCode::container_backup_mismatch) {
            append_unique_message(report.warnings, "Backup SFS superblock differs from the primary superblock.");
            continue;
        }
        std::string message = diagnostic.message;
        if (diagnostic.context.partition_index && message.find("partition ") == std::string::npos &&
            message.find("Partition ") == std::string::npos) {
            message = std::format("Partition {}: {}", *diagnostic.context.partition_index, message);
        }
        append_unique_message(report.write_blockers, sentence_case_diagnostic(std::move(message)));
    }
    if (container.partitions().empty()) {
        append_unique_message(report.write_blockers, "No readable Yamaha SFS partitions were found on this target.");
        return report;
    }
    const auto active_entries = static_cast<std::size_t>(std::ranges::count_if(
        container.superblock().partition_entries, [](const auto &entry) { return entry.active(); }));
    if (active_entries != container.partitions().size() && report.write_blockers.empty()) {
        append_unique_message(
            report.write_blockers,
            "One or more active Yamaha SFS partition entries could not be read; write access is disabled.");
    }
    for (const auto &partition : container.partitions()) {
        const auto label = partition.name.empty()
                               ? std::format("Partition {}", partition.index.value)
                               : std::format("Partition {} ({})", partition.index.value, partition.name);
        if (partition.sectors_per_cluster != 2U) {
            append_unique_message(report.write_blockers, std::format("{} uses {}-sector clusters, which are read-only.",
                                                                     label, partition.sectors_per_cluster));
        }
        if (!allocation_is_safe_for_mutation(partition.allocation)) {
            append_unique_message(
                report.write_blockers,
                std::format("{} has SFS allocation bitmap inconsistencies; write access is disabled.", label));
        }
        if (!locate_partition_root_record(partition)) {
            append_unique_message(
                report.write_blockers,
                std::format("{} does not have a valid readable root directory; write access is disabled.", label));
        }
        if (!partition.backup_header_matches) {
            append_unique_message(report.warnings,
                                  std::format("{} backup header differs from its primary header.", label));
        }
    }
    return report;
}

inline std::string format_sfs_write_block_reason(const SfsConsistencyReport &report) {
    if (report.write_blockers.empty())
        return {};
    std::string combined = "Read-only: ";
    const auto limit = std::min<std::size_t>(report.write_blockers.size(), 2U);
    for (std::size_t i = 0U; i < limit; ++i) {
        if (i > 0U)
            combined += ' ';
        combined += report.write_blockers[i];
    }
    if (report.write_blockers.size() > limit)
        combined += std::format(" (+{} more).", report.write_blockers.size() - limit);
    return combined;
}

inline bool valid_sfs_envelope(const Container &image, std::uint64_t extent) {
    if (image.superblock().sector_size_bytes != 512U || !image.backup_superblock_matches() ||
        static_cast<std::uint64_t>(image.superblock().total_sector_count) * 512U != extent ||
        !image.diagnostics().empty() || image.partitions().empty() ||
        static_cast<std::size_t>(std::ranges::count_if(image.superblock().partition_entries, [](const auto &entry) {
            return entry.active();
        })) != image.partitions().size())
        return false;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
    for (const auto &partition : image.partitions()) {
        const auto begin = static_cast<std::uint64_t>(partition.start_sector);
        const auto end = begin + partition.sector_count;
        if (begin < 3U || end > extent / 512U || begin >= end || !partition.backup_header_matches ||
            !partition.diagnostics.empty() || !allocation_is_safe_for_mutation(partition.allocation) ||
            std::ranges::any_of(ranges, [&](const auto &range) { return begin < range.second && range.first < end; }))
            return false;
        ranges.emplace_back(begin, end);
    }
    return true;
}
} // namespace axk::app::device_detail
