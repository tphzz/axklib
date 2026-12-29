#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace axk::app::job_runtime_detail {

class OutputFlushScheduler {
  public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;
    using FlushCallback = std::function<void(const std::shared_ptr<void> &)>;

    OutputFlushScheduler(Now now_function, Clock::duration flush_interval, FlushCallback on_flush);
    ~OutputFlushScheduler();

    OutputFlushScheduler(const OutputFlushScheduler &) = delete;
    OutputFlushScheduler &operator=(const OutputFlushScheduler &) = delete;
    OutputFlushScheduler(OutputFlushScheduler &&) = delete;
    OutputFlushScheduler &operator=(OutputFlushScheduler &&) = delete;

    void schedule(const std::string &job_id, const std::shared_ptr<void> &record, Clock::time_point due_at);
    void cancel(const std::string &job_id) noexcept;
    void shutdown() noexcept;

  private:
    struct PendingEntry {
        std::weak_ptr<void> record;
        Clock::time_point due_at;
    };

    void run() noexcept;

    Now now_;
    Clock::duration flush_interval_;
    FlushCallback on_flush_;
    std::mutex shutdown_mutex_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::unordered_map<std::string, PendingEntry> pending_;
    bool has_next_wakeup_{};
    Clock::time_point next_wakeup_{};
    std::uint64_t generation_{};
    bool stopping_{};
    std::thread worker_;
};

} // namespace axk::app::job_runtime_detail
