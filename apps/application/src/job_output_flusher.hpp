#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace axk::app::job_runtime_detail {

template <typename Record> class OutputFlushScheduler {
  public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;
    using FlushCallback = std::function<void(const std::shared_ptr<Record> &)>;

    OutputFlushScheduler(Now now_function, Clock::duration flush_interval)
        : now_(std::move(now_function)),
          flush_interval_(std::max(flush_interval, Clock::duration{std::chrono::milliseconds{1}})) {}

    ~OutputFlushScheduler() { shutdown(); }

    OutputFlushScheduler(const OutputFlushScheduler &) = delete;
    OutputFlushScheduler &operator=(const OutputFlushScheduler &) = delete;

    void start(FlushCallback on_flush) {
        const std::scoped_lock lock{mutex_};
        if (thread_.joinable() || stopping_)
            return;
        on_flush_ = std::move(on_flush);
        thread_ = std::thread{[this] { run(); }};
    }

    void schedule(const std::string &job_id, const std::shared_ptr<Record> &record, Clock::time_point due_at) {
        bool should_notify = false;
        {
            const std::scoped_lock lock{mutex_};
            if (stopping_)
                return;
            auto it = pending_.find(job_id);
            if (it == pending_.end()) {
                pending_.emplace(job_id, PendingEntry{record, due_at});
            } else {
                it->second.record = record;
                if (due_at < it->second.due_at)
                    it->second.due_at = due_at;
            }
            if (!next_wakeup_ || due_at < *next_wakeup_) {
                ++generation_;
                should_notify = true;
            }
        }
        if (should_notify)
            cv_.notify_one();
    }

    void cancel(const std::string &job_id) noexcept {
        bool should_notify = false;
        {
            const std::scoped_lock lock{mutex_};
            if (pending_.erase(job_id) > 0U && pending_.empty()) {
                ++generation_;
                should_notify = true;
            }
        }
        if (should_notify)
            cv_.notify_one();
    }

    void shutdown() noexcept {
        std::thread to_join;
        {
            const std::scoped_lock lock{mutex_};
            stopping_ = true;
            pending_.clear();
            next_wakeup_.reset();
            ++generation_;
            to_join = std::move(thread_);
        }
        cv_.notify_all();
        if (to_join.joinable())
            to_join.join();
    }

  private:
    struct PendingEntry {
        std::weak_ptr<Record> record;
        Clock::time_point due_at;
    };

    void run() {
        for (;;) {
            std::vector<std::shared_ptr<Record>> due_records;
            {
                std::unique_lock lock{mutex_};
                next_wakeup_.reset();
                cv_.wait(lock, [this] { return stopping_ || !pending_.empty(); });
                if (stopping_)
                    return;

                for (auto it = pending_.begin(); it != pending_.end();) {
                    if (it->second.record.expired())
                        it = pending_.erase(it);
                    else
                        ++it;
                }
                if (pending_.empty())
                    continue;

                const auto current = now_();
                auto earliest = pending_.begin()->second.due_at;
                for (const auto &[job_id, entry] : pending_) {
                    static_cast<void>(job_id);
                    if (entry.due_at < earliest)
                        earliest = entry.due_at;
                }

                if (earliest > current) {
                    next_wakeup_ = earliest;
                    const auto seen_generation = generation_;
                    const auto remaining =
                        std::clamp(earliest - current, Clock::duration{std::chrono::milliseconds{1}}, flush_interval_);
                    cv_.wait_for(lock, remaining,
                                 [this, seen_generation] { return stopping_ || generation_ != seen_generation; });
                    next_wakeup_.reset();
                    if (stopping_)
                        return;
                }

                const auto after_wait = now_();
                for (auto it = pending_.begin(); it != pending_.end();) {
                    if (it->second.record.expired()) {
                        it = pending_.erase(it);
                    } else if (it->second.due_at <= after_wait) {
                        if (auto record = it->second.record.lock())
                            due_records.push_back(std::move(record));
                        it = pending_.erase(it);
                    } else {
                        ++it;
                    }
                }
            }

            for (const auto &record : due_records) {
                if (!on_flush_)
                    continue;
                try {
                    on_flush_(record);
                } catch (...) {
                }
            }
        }
    }

    Now now_;
    Clock::duration flush_interval_;
    FlushCallback on_flush_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::unordered_map<std::string, PendingEntry> pending_;
    std::optional<Clock::time_point> next_wakeup_;
    std::uint64_t generation_{};
    bool stopping_{};
    std::thread thread_;
};

} // namespace axk::app::job_runtime_detail
