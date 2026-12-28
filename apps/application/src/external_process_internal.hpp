#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include "axklib/application/external_process.hpp"

namespace axk::app::external_process_internal {

inline constexpr std::size_t kMaxPendingLineBytes = 64U * 1024U;
inline constexpr auto kPollInterval = std::chrono::milliseconds{50};

struct StreamAccumulator {
    std::size_t max_bytes{};
    std::function<void(std::string_view)> on_line;
    std::string buffer;
    bool truncated{};
    std::string pending_line;

    StreamAccumulator(std::size_t max_bytes_in, std::function<void(std::string_view)> on_line_in)
        : max_bytes(max_bytes_in), on_line(std::move(on_line_in)) {}

    void append(std::string_view chunk) {
        if (chunk.empty())
            return;
        if (buffer.size() < max_bytes) {
            const auto remaining = max_bytes - buffer.size();
            const auto take = std::min(remaining, chunk.size());
            buffer.append(chunk.data(), take);
            if (take < chunk.size())
                truncated = true;
        } else {
            truncated = true;
        }
        if (!on_line)
            return;
        for (const char ch : chunk) {
            if (ch == '\n') {
                if (!pending_line.empty() && pending_line.back() == '\r')
                    pending_line.pop_back();
                on_line(pending_line);
                pending_line.clear();
            } else if (pending_line.size() < kMaxPendingLineBytes) {
                pending_line.push_back(ch);
            }
        }
    }

    void flush() {
        if (!on_line || pending_line.empty())
            return;
        if (pending_line.back() == '\r')
            pending_line.pop_back();
        on_line(pending_line);
        pending_line.clear();
    }
};

#if defined(_WIN32)
[[nodiscard]] Result<ExternalProcessResult> run_windows_process(const ExternalProcessRequest &request,
                                                                const axk::CancellationToken &cancellation);
#else
[[nodiscard]] Result<ExternalProcessResult> run_posix_process(const ExternalProcessRequest &request,
                                                              const axk::CancellationToken &cancellation);
#endif

} // namespace axk::app::external_process_internal
