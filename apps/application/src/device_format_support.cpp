#include "device_sessions_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace axk::app::device_detail {

std::int64_t operation_timestamp_ms() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool is_ignored_host_metadata_entry(const std::filesystem::directory_entry &entry, std::error_code &error) {
    if (entry.is_symlink(error) || error)
        return false;
    if (!entry.is_regular_file(error) || error)
        return false;
    const auto name = entry.path().filename().string();
    return !name.empty() && (name.front() == '.' || name == "Thumbs.db" || name == "desktop.ini");
}

void prune_terminal_operations(const std::filesystem::path &root, std::size_t max_terminal) {
    struct TerminalEntry {
        std::int64_t updated_at{};
        std::filesystem::path path;
    };
    std::vector<TerminalEntry> terminals;
    std::vector<std::filesystem::path> empty_debris;
    std::error_code error;
    for (std::filesystem::directory_iterator at{root, error}, end; !error && at != end; at.increment(error)) {
        std::error_code entry_error;
        if (is_ignored_host_metadata_entry(*at, entry_error) || entry_error)
            continue;
        if (at->is_symlink(entry_error) || !at->is_directory(entry_error) || entry_error)
            continue;
        bool has_journal = false;
        for (std::filesystem::directory_iterator child{at->path(), entry_error}, child_end;
             !entry_error && child != child_end; child.increment(entry_error)) {
            if (child->path().extension() == ".axkjournal") {
                has_journal = true;
                break;
            }
        }
        if (entry_error || has_journal)
            continue; // Never prune a directory that still holds a journal.
        const auto record_path = at->path() / "operation.json";
        const bool has_record = std::filesystem::exists(record_path, entry_error);
        if (entry_error)
            continue;
        if (!has_record) {
            empty_debris.push_back(at->path());
            continue;
        }
        auto record = load_json(record_path);
        if (!record)
            continue; // Never silently discard an unreadable record.
        try {
            const auto state = record->at("state").get<std::string>();
            const bool is_terminal =
                state == "committed" || state == "rolled_back" || state == "abandoned" ||
                ((state == "no_write" || state == "cancelled_partial" || state == "failed_partial") &&
                 record->value("fenced", false));
            if (!is_terminal)
                continue;
            std::int64_t ts = 0;
            if (record->contains("updatedAt") && record->at("updatedAt").is_number_integer()) {
                ts = record->at("updatedAt").get<std::int64_t>();
            } else {
                const auto mtime = std::filesystem::last_write_time(record_path, entry_error);
                if (!entry_error) {
                    ts = std::chrono::duration_cast<std::chrono::milliseconds>(mtime.time_since_epoch()).count();
                }
            }
            terminals.push_back({ts, at->path()});
        } catch (const Json::exception &) {
            continue;
        }
    }
    for (const auto &debris : empty_debris) {
        std::error_code rm_error;
        std::filesystem::remove_all(debris, rm_error);
    }
    if (terminals.size() <= max_terminal)
        return;
    std::ranges::sort(terminals, [](const TerminalEntry &a, const TerminalEntry &b) {
        if (a.updated_at != b.updated_at)
            return a.updated_at < b.updated_at;
        return a.path.filename().string() < b.path.filename().string();
    });
    const std::size_t to_remove = terminals.size() - max_terminal;
    for (std::size_t i = 0U; i < to_remove; ++i) {
        std::error_code rm_error;
        std::filesystem::remove_all(terminals[i].path, rm_error);
    }
}

std::string carrier_fence(const Connection &connection) {
    const auto &candidate = connection.device.candidate;
    const auto text = Json{{"model", candidate.model},
                           {"serial", candidate.serial},
                           {"size", candidate.size_bytes},
                           {"sector", candidate.sector_size}}
                          .dump();
    return *digest(std::as_bytes(std::span{text.data(), text.size()}));
}

Result<void> require_clear_carrier(const std::filesystem::path &directory, std::string_view fence,
                                   std::string_view except_directory) {
    std::error_code error;
    std::size_t count{};
    for (std::filesystem::directory_iterator at{directory, error}, end; !error && at != end; at.increment(error)) {
        std::error_code meta_error;
        if (is_ignored_host_metadata_entry(*at, meta_error))
            continue;
        if (meta_error || at->is_symlink(error) || !at->is_directory(error) || error)
            return std::unexpected(
                Error{"device_state_unavailable", "Device operation storage cannot be safely inspected"});
        const auto record_path = at->path() / "operation.json";
        if (!std::filesystem::exists(record_path, error)) {
            for (std::filesystem::directory_iterator entry{at->path(), error}, last; !error && entry != last;
                 entry.increment(error))
                if (entry->path().extension() == ".axkjournal")
                    return std::unexpected(
                        Error{"device_recovery_required", "An orphan device journal requires review"});
            if (error)
                return std::unexpected(
                    Error{"device_state_unavailable", "Unpublished device operation cannot be inspected"});
            continue; // Unpublished crash debris without a journal does not consume capacity.
        }
        if (++count > 4096U)
            return std::unexpected(
                Error{"device_state_unavailable", "Device operation storage cannot be safely inspected"});
        auto record = load_json(record_path);
        if (!record)
            return std::unexpected(record.error());
        try {
            (void)record->at("operationId").get<std::string>();
            (void)record->at("owner").get<std::string>();
            (void)record->at("kind").get<std::string>();
            const auto state = record->at("state").get<std::string>();
            if (state == "committed" || state == "rolled_back" || state == "abandoned" ||
                ((state == "no_write" || state == "cancelled_partial" || state == "failed_partial") &&
                 record->value("fenced", false)))
                continue;
            if (at->path().filename().string() == except_directory)
                continue;
            if (record->at("carrierFence").get<std::string>() == fence)
                return std::unexpected(
                    Error{"device_recovery_required", "Resolve the existing carrier operation before writing"});
        } catch (const Json::exception &error) {
            return std::unexpected(
                Error{"device_state_unavailable",
                      std::format("Device operation safety record {}/operation.json is malformed: {}",
                                  at->path().filename().string(), error.what())});
        }
    }
    if (error)
        return std::unexpected(Error{"device_state_unavailable", "Device operation storage is unavailable"});
    if (count >= 4096U && except_directory.empty())
        return std::unexpected(
            Error{"device_operation_capacity", "Device operation retention is full; no new write can be admitted"});
    return {};
}

std::string device_confirmation(const DeviceCandidate &candidate, const DeviceTargetDescription &target,
                                std::string_view verb) {
    auto locator = candidate.identity.device_path;
    if (locator.starts_with(R"(\\.\)"))
        locator.erase(0U, 4U);
    return std::string{verb} + " " + locator + (target.scsi ? " SCSI " + std::to_string(target.scsi->id) : "");
}

Result<void> verify_physical_guards(const Connection &connection, const Guards &guards, std::uint64_t target_offset,
                                    std::span<const AlterationJournalPatch> excluded,
                                    const CancellationToken &cancellation) {
    if (guards.size() > maximum_guard_sectors)
        return std::unexpected(Error{"device_guard_capacity", "Physical guard budget is exhausted"});
    for (auto at = guards.begin(); at != guards.end();) {
        if (cancellation.is_cancelled())
            return std::unexpected(Error{"operation_cancelled", "Device verification cancelled"});
        const auto base = at->first;
        auto end = std::next(at);
        while (end != guards.end() && end->first == std::prev(end)->first + 512U && end->first - base < 64U * 1024U)
            ++end;
        const auto size = std::prev(end)->first - base + 512U;
        if (base % 512U != 0U || base > connection.device.transport->size() ||
            size > connection.device.transport->size() - base)
            return std::unexpected(Error{"device_guard_invalid", "Physical guard range is invalid"});
        std::vector<std::byte> bytes(static_cast<std::size_t>(size));
        if (auto read = connection.device.transport->read_exact_at(base, bytes); !read)
            return std::unexpected(Error{"device_read_failed", read.error().message});
        for (; at != end; ++at) {
            const auto overwritten = std::ranges::any_of(excluded, [&](const auto &patch) {
                return at->first >= target_offset + patch.offset &&
                       at->first - target_offset - patch.offset < patch.replacement.size();
            });
            if (!overwritten &&
                *digest(std::span{bytes}.subspan(static_cast<std::size_t>(at->first - base), 512U)) != at->second)
                return std::unexpected(
                    Error{"device_changed", "Reviewed device metadata changed; review the device again"});
        }
    }
    return {};
}
} // namespace axk::app::device_detail
