#include "job_output_flusher.hpp"

#include <utility>
#include <vector>

namespace axk::app::job_runtime_detail {
namespace {

OutputFlushScheduler::Clock::duration clamp_positive_interval(OutputFlushScheduler::Clock::duration interval) noexcept {
    const auto minimum = OutputFlushScheduler::Clock::duration{std::chrono::milliseconds{1}};
    return interval < minimum ? minimum : interval;
}

OutputFlushScheduler::Clock::duration clamp_wait_duration(OutputFlushScheduler::Clock::duration remaining,
                                                          OutputFlushScheduler::Clock::duration maximum) noexcept {
    const auto minimum = OutputFlushScheduler::Clock::duration{std::chrono::milliseconds{1}};
    if (remaining < minimum)
        return minimum;
    if (remaining > maximum)
        return maximum;
    return remaining;
}

} // namespace

OutputFlushScheduler::OutputFlushScheduler(Now now_function, Clock::duration flush_interval, FlushCallback on_flush)
    : now_(now_function ? std::move(now_function) : Now{[] { return Clock::now(); }}),
      flush_interval_(clamp_positive_interval(flush_interval)), on_flush_(std::move(on_flush)),
      worker_([this] { run(); }) {}

OutputFlushScheduler::~OutputFlushScheduler() { shutdown(); }

void OutputFlushScheduler::schedule(const std::string &job_id, const std::shared_ptr<void> &record,
                                    Clock::time_point due_at) {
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
        if (!has_next_wakeup_ || due_at < next_wakeup_) {
            ++generation_;
            should_notify = true;
        }
    }
    if (should_notify)
        cv_.notify_one();
}

void OutputFlushScheduler::cancel(const std::string &job_id) noexcept {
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

void OutputFlushScheduler::shutdown() noexcept {
    const std::scoped_lock serialization{shutdown_mutex_};
    {
        const std::scoped_lock lock{mutex_};
        if (stopping_ && !worker_.joinable())
            return;
        stopping_ = true;
        pending_.clear();
        has_next_wakeup_ = false;
        ++generation_;
    }
    cv_.notify_all();
    if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id())
        worker_.join();
}

void OutputFlushScheduler::run() noexcept {
    for (;;) {
        std::vector<std::shared_ptr<void>> due_records;
        try {
            {
                std::unique_lock lock{mutex_};
                has_next_wakeup_ = false;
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
                    has_next_wakeup_ = true;
                    next_wakeup_ = earliest;
                    const auto seen_generation = generation_;
                    const auto remaining = clamp_wait_duration(earliest - current, flush_interval_);
                    cv_.wait_for(lock, remaining,
                                 [this, seen_generation] { return stopping_ || generation_ != seen_generation; });
                    has_next_wakeup_ = false;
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
        } catch (...) {
            std::unique_lock lock{mutex_};
            has_next_wakeup_ = false;
            if (stopping_)
                return;
            cv_.wait_for(lock, flush_interval_, [this] { return stopping_; });
            if (stopping_)
                return;
            continue;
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

} // namespace axk::app::job_runtime_detail
