#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "axklib/application/operation_registry.hpp"
#include "axklib/application/path_reservations.hpp"
#include "axklib/application/uploads.hpp"

namespace axk::app {

class JobManagerTestAccess;

enum class JobState : std::uint8_t { queued, running, completed, failed, cancelled };

struct JobProgress {
    std::string phase;
    std::uint64_t completed{};
    std::optional<std::uint64_t> total;
    std::string message;
};

struct JobOutputLine {
    std::uint64_t line_number{};
    JobOutputStream stream{JobOutputStream::stdout_stream};
    std::string text;
};

struct JobOutputSnapshot {
    std::vector<JobOutputLine> lines;
    std::uint64_t total_line_count{};
    bool truncated{};
};

struct JobEvent {
    std::string event_id;
    std::uint64_t sequence{};
    std::string job_id;
    std::string operation_id;
    std::string owner_id;
    std::string type;
    JobState state{JobState::queued};
    std::uint64_t timestamp_unix_ms{};
    std::optional<JobProgress> progress;
    std::vector<JobOutputLine> output_lines{};
};

struct JobSnapshot {
    std::string job_id;
    std::string operation_id;
    JobState state{JobState::queued};
    std::uint64_t latest_sequence{};
    std::optional<JobProgress> progress;
    std::optional<nlohmann::json> result;
    std::optional<Error> error;
    std::optional<JobOutputSnapshot> output{};
};

struct JobRuntimeMetrics {
    std::uint64_t submitted_jobs{};
    std::uint64_t queued_jobs{};
    std::uint64_t running_jobs{};
    std::uint64_t completed_jobs{};
    std::uint64_t failed_jobs{};
    std::uint64_t cancelled_jobs{};
    std::uint64_t published_events{};
    std::uint64_t progress_events{};
    std::uint64_t total_queue_wait_ms{};
    std::uint64_t total_execution_ms{};
    std::uint64_t total_phase_duration_ms{};
    std::uint64_t total_cancellation_latency_ms{};
};

class JobManager {
  public:
    using EventSink = std::function<void(const JobEvent &)>;
    using SubscriptionId = std::uint64_t;
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;

    JobManager(
        const OperationRegistry &registry, std::size_t read_worker_count, std::size_t write_worker_count,
        std::size_t maximum_queued_jobs, std::size_t replay_events_per_job, std::size_t maximum_retained_jobs = 2048U,
        std::chrono::seconds retention = std::chrono::minutes{15}, Now now = [] { return Clock::now(); },
        UploadStore *uploads = nullptr, PathReservationCoordinator *path_reservations = nullptr);
    ~JobManager();

    JobManager(const JobManager &) = delete;
    JobManager &operator=(const JobManager &) = delete;
    JobManager(JobManager &&) = delete;
    JobManager &operator=(JobManager &&) = delete;

    [[nodiscard]] Result<JobSnapshot> submit(std::string operation_id, nlohmann::json request, OperationContext context,
                                             std::optional<std::string> idempotency_key = std::nullopt);
    [[nodiscard]] Result<JobSnapshot> status(std::string_view job_id, std::string_view owner_id) const;
    [[nodiscard]] Result<void> cancel(std::string_view job_id, std::string_view owner_id);
    [[nodiscard]] Result<std::vector<JobEvent>> replay(std::string_view job_id, std::string_view owner_id,
                                                       std::uint64_t after_sequence) const;
    [[nodiscard]] JobRuntimeMetrics metrics() const noexcept;

    [[nodiscard]] SubscriptionId subscribe(EventSink sink);
    void unsubscribe(SubscriptionId subscription_id) noexcept;
    // Drains resource admission and workers. In-flight subscriber notifications
    // can finish afterward and retain the runtime. Call from a non-worker
    // thread; queued notifications on a submitting thread may reenter it.
    void shutdown() noexcept;

  private:
    friend class JobManagerTestAccess;

    struct Impl;
    std::shared_ptr<Impl> impl_;
};

[[nodiscard]] std::string_view job_state_name(JobState state) noexcept;
[[nodiscard]] std::string_view job_output_stream_name(JobOutputStream stream) noexcept;
[[nodiscard]] bool is_terminal(JobState state) noexcept;

} // namespace axk::app
