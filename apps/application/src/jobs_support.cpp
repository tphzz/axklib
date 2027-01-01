#include "jobs_support.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

namespace axk::app::job_runtime_detail {

std::uint64_t timestamp_unix_ms() {
    const auto duration = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(duration).count());
}

std::uint64_t elapsed_ms(std::chrono::steady_clock::time_point start,
                         std::chrono::steady_clock::time_point end) noexcept {
    return static_cast<std::uint64_t>(
        std::max<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(end - start).count(), 0));
}

std::string progress_phase_name(ProgressPhase phase) {
    switch (phase) {
    case ProgressPhase::opening:
        return "opening";
    case ProgressPhase::reading:
        return "reading";
    case ProgressPhase::resolving:
        return "resolving";
    case ProgressPhase::validating:
        return "validating";
    case ProgressPhase::exporting:
        return "exporting";
    case ProgressPhase::writing:
        return "writing";
    case ProgressPhase::allocating:
        return "allocating";
    case ProgressPhase::publishing:
        return "publishing";
    }
    return "unknown";
}

Error job_error(std::string code, std::string message, bool retryable) {
    return {std::move(code), std::move(message), {}, retryable};
}

std::string sanitize_utf8_line(std::string_view raw, std::size_t max_bytes) {
    while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n'))
        raw.remove_suffix(1U);

    constexpr std::string_view kReplacement = "\xEF\xBF\xBD";
    std::string cleaned;
    cleaned.reserve(max_bytes > 0U ? std::min(raw.size(), max_bytes) : raw.size());
    bool truncated = false;

    const auto append_piece = [&](std::string_view piece) {
        if (max_bytes > 0U && cleaned.size() + piece.size() > max_bytes) {
            truncated = true;
            return false;
        }
        cleaned.append(piece);
        return true;
    };

    const auto is_cont = [](unsigned char byte) noexcept { return (byte & 0xC0U) == 0x80U; };
    std::size_t i = 0U;
    while (i < raw.size()) {
        const auto b0 = static_cast<unsigned char>(raw[i]);
        if (b0 < 0x80U) {
            const char mapped = (b0 < 0x20U || b0 == 0x7FU) ? ' ' : static_cast<char>(b0);
            if (!append_piece(std::string_view{&mapped, 1U}))
                break;
            ++i;
            continue;
        }
        if (b0 >= 0xC2U && b0 <= 0xDFU && i + 1U < raw.size() && is_cont(static_cast<unsigned char>(raw[i + 1U]))) {
            if (!append_piece(raw.substr(i, 2U)))
                break;
            i += 2U;
            continue;
        }
        if (b0 >= 0xE0U && b0 <= 0xEFU && i + 2U < raw.size()) {
            const auto b1 = static_cast<unsigned char>(raw[i + 1U]);
            const auto b2 = static_cast<unsigned char>(raw[i + 2U]);
            const bool b1_ok = (b0 == 0xE0U)   ? (b1 >= 0xA0U && b1 <= 0xBFU)
                               : (b0 == 0xEDU) ? (b1 >= 0x80U && b1 <= 0x9FU)
                                               : is_cont(b1);
            if (b1_ok && is_cont(b2)) {
                if (!append_piece(raw.substr(i, 3U)))
                    break;
                i += 3U;
                continue;
            }
        }
        if (b0 >= 0xF0U && b0 <= 0xF4U && i + 3U < raw.size()) {
            const auto b1 = static_cast<unsigned char>(raw[i + 1U]);
            const auto b2 = static_cast<unsigned char>(raw[i + 2U]);
            const auto b3 = static_cast<unsigned char>(raw[i + 3U]);
            const bool b1_ok = (b0 == 0xF0U)   ? (b1 >= 0x90U && b1 <= 0xBFU)
                               : (b0 == 0xF4U) ? (b1 >= 0x80U && b1 <= 0x8FU)
                                               : is_cont(b1);
            if (b1_ok && is_cont(b2) && is_cont(b3)) {
                if (!append_piece(raw.substr(i, 4U)))
                    break;
                i += 4U;
                continue;
            }
        }
        if (!append_piece(kReplacement))
            break;
        ++i;
    }

    if (truncated && max_bytes >= 3U) {
        const std::size_t target = max_bytes - 3U;
        while (cleaned.size() > target) {
            while (!cleaned.empty() && is_cont(static_cast<unsigned char>(cleaned.back())))
                cleaned.pop_back();
            if (!cleaned.empty())
                cleaned.pop_back();
        }
        cleaned.append("...");
    }
    return cleaned;
}

} // namespace axk::app::job_runtime_detail

std::string_view axk::app::job_state_name(JobState state) noexcept {
    switch (state) {
    case JobState::queued:
        return "QUEUED";
    case JobState::running:
        return "RUNNING";
    case JobState::completed:
        return "COMPLETED";
    case JobState::failed:
        return "FAILED";
    case JobState::cancelled:
        return "CANCELLED";
    }
    return "FAILED";
}

bool axk::app::is_terminal(JobState state) noexcept {
    return state == JobState::completed || state == JobState::failed || state == JobState::cancelled;
}
