#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/application/jobs.hpp"
#include "jobs_test_access.hpp"

namespace {

using namespace std::chrono_literals;

axk::app::OperationRegistry test_registry(
    std::function<axk::app::Result<nlohmann::json>(const nlohmann::json &, const axk::app::OperationContext &)> handler,
    axk::app::OperationClass operation_class = axk::app::OperationClass::read, bool requires_idempotency = false) {
    axk::app::OperationRegistry registry;
    EXPECT_TRUE(registry.declare({"test.job",
                                  "axklib test job",
                                  axk::app::HttpMethod::post,
                                  "/api/v1/test-jobs",
                                  axk::app::ExecutionMode::job,
                                  {},
                                  "TestRequest",
                                  "TestResult",
                                  operation_class,
                                  requires_idempotency}));
    EXPECT_TRUE(registry.bind("test.job", std::move(handler)));
    EXPECT_TRUE(registry.bind_path_accesses(
        "test.job",
        [](const nlohmann::json &request,
           const axk::app::OperationContext &) -> axk::app::Result<std::vector<axk::app::PathAccess>> {
            std::vector<axk::app::PathAccess> result;
            if (const auto source = request.find("source"); source != request.end() && source->is_object()) {
                result.push_back(
                    {{source->at("rootId").get<std::string>(), source->at("relativePath").get<std::string>()},
                     axk::app::PathAccessMode::shared});
            }
            if (const auto output = request.find("output"); output != request.end() && output->is_object()) {
                result.push_back(
                    {{output->at("rootId").get<std::string>(), output->at("relativePath").get<std::string>()},
                     axk::app::PathAccessMode::exclusive});
            }
            return result;
        }));
    return registry;
}

axk::app::JobSnapshot wait_terminal(axk::app::JobManager &jobs, std::string_view job_id,
                                    std::string_view owner = "owner") {
    for (std::size_t attempt = 0; attempt < 2000U; ++attempt) {
        auto status = jobs.status(job_id, owner);
        EXPECT_TRUE(status) << status.error().message;
        if (status && axk::app::is_terminal(status->state))
            return *status;
        std::this_thread::sleep_for(1ms);
    }
    ADD_FAILURE() << "job did not reach a terminal state";
    return {};
}

TEST(JobManager, DiagnosticsCarryServerJobAndRequestIdentityWithoutAffectingResults) {
    auto registry = test_registry([](const nlohmann::json &, const axk::app::OperationContext &context) {
        context.diagnostic({{"event", "library_phase"}, {"source", "objects"}, {"level", "debug"}});
        return axk::app::Result<nlohmann::json>{nlohmann::json{{"ok", true}}};
    });
    std::mutex mutex;
    std::vector<nlohmann::json> events;
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 8U};
    axk::app::OperationContext context{};
    context.owner_id = "owner";
    context.request_id = "correlated-request";
    context.diagnostic = [&](const auto &event) {
        const std::scoped_lock lock{mutex};
        events.push_back(event);
    };
    auto submitted = jobs.submit("test.job", {}, context);
    ASSERT_TRUE(submitted);
    EXPECT_EQ(wait_terminal(jobs, submitted->job_id).state, axk::app::JobState::completed);
    const std::scoped_lock lock{mutex};
    ASSERT_EQ(events.size(), 2U);
    for (const auto &event : events) {
        EXPECT_EQ(event.at("jobId").get<std::string>(), submitted->job_id);
        EXPECT_EQ(event.at("requestId"), "correlated-request");
        EXPECT_EQ(event.at("operation"), "test.job");
    }
    EXPECT_EQ(events.back().at("event"), "operation_completed");
    EXPECT_EQ(events.back().at("level"), "info");
}

TEST(JobManager, RoutineReadJobsLogSuccessAtDebugAndFailureAtWarning) {
    axk::app::OperationRegistry registry;
    for (const auto *operation_id : {"images.preview", "auditions.prepare"}) {
        ASSERT_TRUE(registry.declare({operation_id,
                                      {},
                                      axk::app::HttpMethod::post,
                                      std::string{"/api/v1/test/"} + operation_id,
                                      axk::app::ExecutionMode::job,
                                      {},
                                      "TestRequest",
                                      "TestResult",
                                      axk::app::OperationClass::read,
                                      false,
                                      false,
                                      true}));
        ASSERT_TRUE(registry.bind(operation_id, [](const nlohmann::json &input, const axk::app::OperationContext &) {
            if (input.value("fail", false))
                return axk::app::Result<nlohmann::json>{std::unexpected(axk::app::Error{"read_failed", "boom"})};
            return axk::app::Result<nlohmann::json>{nlohmann::json{{"ok", true}}};
        }));
    }
    std::mutex mutex;
    std::vector<nlohmann::json> events;
    axk::app::JobManager jobs{registry, 1U, 1U, 8U, 16U};
    axk::app::OperationContext context{};
    context.owner_id = "owner";
    context.request_id = "routine-request";
    context.diagnostic = [&](const auto &event) {
        const std::scoped_lock lock{mutex};
        events.push_back(event);
    };
    for (const auto *operation_id : {"images.preview", "auditions.prepare"}) {
        auto ok_job = jobs.submit(operation_id, nlohmann::json::object(), context);
        ASSERT_TRUE(ok_job);
        EXPECT_EQ(wait_terminal(jobs, ok_job->job_id).state, axk::app::JobState::completed);
        {
            const std::scoped_lock lock{mutex};
            ASSERT_FALSE(events.empty());
            EXPECT_EQ(events.back().at("event"), "operation_completed");
            EXPECT_EQ(events.back().at("level"), "debug");
            EXPECT_EQ(events.back().at("outcome"), "success");
        }
        auto failed_job = jobs.submit(operation_id, nlohmann::json{{"fail", true}}, context);
        ASSERT_TRUE(failed_job);
        EXPECT_EQ(wait_terminal(jobs, failed_job->job_id).state, axk::app::JobState::failed);
        {
            const std::scoped_lock lock{mutex};
            ASSERT_FALSE(events.empty());
            EXPECT_EQ(events.back().at("event"), "operation_completed");
            EXPECT_EQ(events.back().at("level"), "warning");
            EXPECT_EQ(events.back().at("outcome"), "failed");
            EXPECT_EQ(events.back().at("code"), "read_failed");
            EXPECT_EQ(events.back().at("error"), "boom");
        }
    }
}

TEST(JobManager, DiagnosticWriterFailureCannotFailTheJob) {
    auto registry = test_registry([](const nlohmann::json &, const axk::app::OperationContext &context) {
        context.diagnostic({{"event", "phase"}, {"level", "debug"}});
        return axk::app::Result<nlohmann::json>{nlohmann::json{{"ok", true}}};
    });
    axk::app::OperationContext context{};
    context.owner_id = "owner";
    context.diagnostic = [](const auto &) { throw std::runtime_error{"log unavailable"}; };
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 8U};
    const auto submitted = jobs.submit("test.job", {}, context);
    ASSERT_TRUE(submitted);
    EXPECT_EQ(wait_terminal(jobs, submitted->job_id).state, axk::app::JobState::completed);
}

TEST(JobManager, CompletesOperationsAndRetainsOrderedReplay) {
    auto registry = test_registry([](const nlohmann::json &request, const axk::app::OperationContext &context) {
        if (context.progress != nullptr)
            context.progress->report({axk::ProgressPhase::reading, 1U, 2U, "reading", std::nullopt});
        return axk::app::Result<nlohmann::json>{nlohmann::json{{"echo", request.at("value")}}};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 8U};
    std::mutex event_mutex;
    std::vector<axk::app::JobEvent> observed;
    const auto subscription = jobs.subscribe([&](const axk::app::JobEvent &event) {
        const std::scoped_lock lock{event_mutex};
        observed.push_back(event);
    });

    auto submitted = jobs.submit(
        "test.job", {{"value", 7}},
        {.owner_id = "owner", .request_id = "request", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(submitted) << submitted.error().message;
    EXPECT_EQ(submitted->state, axk::app::JobState::queued);
    EXPECT_EQ(submitted->job_id.size(), 36U);
    EXPECT_TRUE(submitted->job_id.starts_with("job-"));
    const auto terminal = wait_terminal(jobs, submitted->job_id);
    ASSERT_EQ(terminal.state, axk::app::JobState::completed);
    ASSERT_TRUE(terminal.result);
    EXPECT_EQ(terminal.result->at("echo"), 7);

    const auto replay = jobs.replay(submitted->job_id, "owner", 0U);
    ASSERT_TRUE(replay) << replay.error().message;
    ASSERT_GE(replay->size(), 3U);
    for (std::size_t index = 1; index < replay->size(); ++index)
        EXPECT_EQ((*replay)[index].sequence, (*replay)[index - 1U].sequence + 1U);
    EXPECT_EQ(replay->front().state, axk::app::JobState::queued);
    EXPECT_EQ(replay->back().state, axk::app::JobState::completed);
    jobs.unsubscribe(subscription);
}

TEST(JobManager, CancelsQueuedWorkAndEnforcesOwnership) {
    std::mutex mutex;
    std::condition_variable condition;
    bool release{};
    std::atomic_uint32_t calls{};
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &context) {
        calls.fetch_add(1U);
        std::unique_lock lock{mutex};
        condition.wait(lock, [&] { return release || context.cancellation.is_cancelled(); });
        if (auto active = context.cancellation.check(); !active)
            return axk::app::Result<nlohmann::json>{
                std::unexpected(axk::app::Error{"cancelled", "operation was cancelled"})};
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 2U, 8U};
    auto first = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(first);
    while (calls.load() == 0U)
        std::this_thread::sleep_for(1ms);
    auto second = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "two", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(second);

    const auto hidden = jobs.status(second->job_id, "different-owner");
    ASSERT_FALSE(hidden);
    EXPECT_EQ(hidden.error().code, "job_not_found");
    EXPECT_TRUE(jobs.cancel(second->job_id, "owner"));
    EXPECT_TRUE(jobs.cancel(second->job_id, "owner"));
    EXPECT_EQ(wait_terminal(jobs, second->job_id).state, axk::app::JobState::cancelled);
    EXPECT_EQ(calls.load(), 1U);

    {
        const std::scoped_lock lock{mutex};
        release = true;
    }
    condition.notify_all();
    EXPECT_EQ(wait_terminal(jobs, first->job_id).state, axk::app::JobState::completed);
}

TEST(JobManager, CancellationAfterQueuePopPreventsOperationExecution) {
    std::atomic_uint32_t calls{};
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &) {
        calls.fetch_add(1U);
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 2U, 8U};
    std::mutex mutex;
    std::condition_variable condition;
    bool worker_waiting{};
    bool release_worker{};
    axk::app::JobManagerTestAccess::set_before_running_claim(jobs, [&] {
        std::unique_lock lock{mutex};
        worker_waiting = true;
        condition.notify_all();
        condition.wait(lock, [&] { return release_worker; });
    });

    const auto submitted = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "race", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(submitted);
    {
        std::unique_lock lock{mutex};
        condition.wait(lock, [&] { return worker_waiting; });
    }
    ASSERT_TRUE(jobs.cancel(submitted->job_id, "owner"));
    {
        const std::scoped_lock lock{mutex};
        release_worker = true;
    }
    condition.notify_all();

    EXPECT_EQ(wait_terminal(jobs, submitted->job_id).state, axk::app::JobState::cancelled);
    EXPECT_EQ(calls.load(), 0U);
}

TEST(JobManager, CancellationDoesNotHideRecoveryFailure) {
    std::atomic_bool started{};
    auto registry = test_registry(
        [&](const nlohmann::json &, const axk::app::OperationContext &context) -> axk::app::Result<nlohmann::json> {
            started = true;
            while (!context.cancellation.is_cancelled())
                std::this_thread::sleep_for(1ms);
            return std::unexpected(axk::app::Error{"device_recovery_required", "restoration could not be verified"});
        });
    axk::app::JobManager jobs{registry, 1U, 1U, 2U, 8U};
    const auto submitted = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "recovery", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(submitted);
    while (!started.load())
        std::this_thread::sleep_for(1ms);
    ASSERT_TRUE(jobs.cancel(submitted->job_id, "owner"));
    const auto terminal = wait_terminal(jobs, submitted->job_id);
    EXPECT_EQ(terminal.state, axk::app::JobState::failed);
    ASSERT_TRUE(terminal.error);
    EXPECT_EQ(terminal.error->code, "device_recovery_required");
}

TEST(JobManager, QueuedSubscriberCanSubmitAnotherJobReentrantly) {
    std::atomic_uint32_t calls{};
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &) {
        calls.fetch_add(1U);
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 8U};
    std::optional<axk::app::JobSnapshot> nested;
    bool submitted_nested{};
    const auto subscription = jobs.subscribe([&](const axk::app::JobEvent &event) {
        if (event.type != "queued" || submitted_nested)
            return;
        submitted_nested = true;
        auto result = jobs.submit(
            "test.job", {},
            {.owner_id = "owner", .request_id = "nested", .cancellation = {}, .progress = nullptr, .display_path = {}});
        ASSERT_TRUE(result) << result.error().message;
        nested = *result;
    });

    const auto outer = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "outer", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(outer);
    ASSERT_TRUE(nested);
    EXPECT_EQ(wait_terminal(jobs, outer->job_id).state, axk::app::JobState::completed);
    EXPECT_EQ(wait_terminal(jobs, nested->job_id).state, axk::app::JobState::completed);
    EXPECT_EQ(calls.load(), 2U);
    jobs.unsubscribe(subscription);
}

TEST(JobManager, RetainsReferencedUploadsWhileWorkWaitsInTheQueue) {
    const auto directory = std::filesystem::temp_directory_path() / "axklib-job-upload-lease-test";
    std::error_code error;
    std::filesystem::remove_all(directory, error);
    auto upload_now = std::chrono::steady_clock::now();
    axk::app::UploadStore uploads{directory, 32U, 16U, 2U, 16U, 5s, [&] { return upload_now; }};
    const std::string manifest{"{}"};
    const auto created = uploads.create({.owner_id = "owner",
                                         .filename = "manifest.json",
                                         .kind = axk::app::UploadKind::manifest,
                                         .media_type = "application/json",
                                         .declared_size = manifest.size(),
                                         .sha256 = std::nullopt});
    ASSERT_TRUE(created) << created.error().message;
    ASSERT_TRUE(uploads.append(created->reference, "owner", 0U, std::as_bytes(std::span{manifest})));
    ASSERT_TRUE(uploads.complete(created->reference, "owner"));

    std::atomic_bool first_running{};
    std::atomic_bool release_first{};
    auto registry = test_registry([&](const nlohmann::json &request, const axk::app::OperationContext &) {
        if (request.value("block", false)) {
            first_running = true;
            while (!release_first.load())
                std::this_thread::sleep_for(1ms);
        }
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 2U, 8U, 2048U, 15min, [] { return axk::app::JobManager::Clock::now(); },
                              &uploads};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "request", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto first = jobs.submit("test.job", {{"block", true}}, context);
    ASSERT_TRUE(first);
    while (!first_running.load())
        std::this_thread::sleep_for(1ms);

    const auto queued =
        jobs.submit("test.job", {{"manifest", {{"uploadRef", {{"uploadId", created->reference.upload_id}}}}}}, context);
    ASSERT_TRUE(queued) << queued.error().message;
    upload_now += 6s;
    uploads.cleanup();
    EXPECT_TRUE(uploads.inspect(created->reference, "owner"));

    release_first = true;
    EXPECT_EQ(wait_terminal(jobs, first->job_id).state, axk::app::JobState::completed);
    EXPECT_EQ(wait_terminal(jobs, queued->job_id).state, axk::app::JobState::completed);
    EXPECT_TRUE(uploads.remove(created->reference, "owner"));
    jobs.shutdown();
    std::filesystem::remove_all(directory, error);
}

TEST(JobManager, ReleasesUploadLeasesForFailureAndBothCancellationPaths) {
    const auto directory = std::filesystem::temp_directory_path() / "axklib-job-terminal-upload-lease-test";
    std::error_code error;
    std::filesystem::remove_all(directory, error);
    axk::app::UploadStore uploads{directory, 64U, 16U, 4U, 16U, 5min};
    const std::string payload{"{}"};
    const auto create_upload = [&](std::string filename) {
        auto created = uploads.create({.owner_id = "owner",
                                       .filename = std::move(filename),
                                       .kind = axk::app::UploadKind::manifest,
                                       .media_type = "application/json",
                                       .declared_size = payload.size(),
                                       .sha256 = std::nullopt});
        EXPECT_TRUE(created) << created.error().message;
        if (!created)
            return axk::app::UploadRef{};
        EXPECT_TRUE(uploads.append(created->reference, "owner", 0U, std::as_bytes(std::span{payload})));
        EXPECT_TRUE(uploads.complete(created->reference, "owner"));
        return created->reference;
    };
    const auto failed_upload = create_upload("failed.json");
    const auto running_upload = create_upload("running.json");
    const auto queued_upload = create_upload("queued.json");

    std::atomic_bool running{};
    std::atomic_bool occupying{};
    std::atomic_bool release_occupier{};
    auto registry = test_registry([&](const nlohmann::json &request, const axk::app::OperationContext &context) {
        const auto mode = request.value("mode", "");
        if (mode == "fail")
            return axk::app::Result<nlohmann::json>{std::unexpected(axk::app::Error{"injected", "failed"})};
        if (mode == "cancel") {
            running = true;
            while (!context.cancellation.is_cancelled())
                std::this_thread::sleep_for(1ms);
            return axk::app::Result<nlohmann::json>{
                std::unexpected(axk::app::Error{"operation_cancelled", "cancelled"})};
        }
        if (mode == "occupy") {
            occupying = true;
            while (!release_occupier.load())
                std::this_thread::sleep_for(1ms);
        }
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 8U, 16U, 15min, [] { return axk::app::JobManager::Clock::now(); },
                              &uploads};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "request", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto upload_request = [](std::string mode, const axk::app::UploadRef &reference) {
        return nlohmann::json{{"mode", std::move(mode)},
                              {"manifest", {{"uploadRef", {{"uploadId", reference.upload_id}}}}}};
    };

    const auto failed = jobs.submit("test.job", upload_request("fail", failed_upload), context);
    ASSERT_TRUE(failed) << failed.error().message;
    EXPECT_EQ(wait_terminal(jobs, failed->job_id).state, axk::app::JobState::failed);
    EXPECT_TRUE(uploads.remove(failed_upload, "owner"));

    const auto cancelled = jobs.submit("test.job", upload_request("cancel", running_upload), context);
    ASSERT_TRUE(cancelled) << cancelled.error().message;
    while (!running.load())
        std::this_thread::sleep_for(1ms);
    ASSERT_TRUE(jobs.cancel(cancelled->job_id, "owner"));
    EXPECT_EQ(wait_terminal(jobs, cancelled->job_id).state, axk::app::JobState::cancelled);
    EXPECT_TRUE(uploads.remove(running_upload, "owner"));

    const auto occupier = jobs.submit("test.job", {{"mode", "occupy"}}, context);
    ASSERT_TRUE(occupier) << occupier.error().message;
    while (!occupying.load())
        std::this_thread::sleep_for(1ms);
    const auto queued = jobs.submit("test.job", upload_request("queued", queued_upload), context);
    ASSERT_TRUE(queued) << queued.error().message;
    ASSERT_TRUE(jobs.cancel(queued->job_id, "owner"));
    EXPECT_EQ(wait_terminal(jobs, queued->job_id).state, axk::app::JobState::cancelled);
    EXPECT_TRUE(uploads.remove(queued_upload, "owner"));
    release_occupier = true;
    EXPECT_EQ(wait_terminal(jobs, occupier->job_id).state, axk::app::JobState::completed);

    jobs.shutdown();
    std::filesystem::remove_all(directory, error);
}

TEST(JobManager, PathReservationLinearizesAdmissionWithMutationsInBothOrders) {
    std::atomic_bool running{};
    std::atomic_bool release{};
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &context) {
        running = true;
        while (!release.load() && !context.cancellation.is_cancelled())
            std::this_thread::sleep_for(1ms);
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::PathReservationCoordinator reservations;
    axk::app::JobManager jobs{registry, 1U,           1U,    2U,
                              8U,       2048U,        15min, [] { return axk::app::JobManager::Clock::now(); },
                              nullptr,  &reservations};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "request", .cancellation = {}, .progress = nullptr, .display_path = {}};

    auto mutation = reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "fixture.hds"}, axk::app::PathAccessMode::exclusive});
    ASSERT_TRUE(mutation) << mutation.error().message;
    const auto blocked =
        jobs.submit("test.job", {{"source", {{"rootId", "workspace"}, {"relativePath", "fixture.hds"}}}}, context);
    ASSERT_FALSE(blocked);
    EXPECT_EQ(blocked.error().code, "entry_in_use");
    mutation = {};

    const auto submitted =
        jobs.submit("test.job", {{"source", {{"rootId", "workspace"}, {"relativePath", "fixture.hds"}}}}, context);
    ASSERT_TRUE(submitted) << submitted.error().message;
    while (!running.load())
        std::this_thread::sleep_for(1ms);
    EXPECT_FALSE(
        reservations.try_acquire(axk::app::PathAccess{{"workspace", ""}, axk::app::PathAccessMode::exclusive}));
    release = true;
    EXPECT_EQ(wait_terminal(jobs, submitted->job_id).state, axk::app::JobState::completed);
    EXPECT_TRUE(reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "fixture.hds"}, axk::app::PathAccessMode::exclusive}));
}

TEST(JobManager, QueuedCancellationReleasesItsPathReservation) {
    std::atomic_bool first_running{};
    std::atomic_bool release_first{};
    auto registry = test_registry([&](const nlohmann::json &request, const axk::app::OperationContext &context) {
        if (request.value("block", false)) {
            first_running = true;
            while (!release_first.load() && !context.cancellation.is_cancelled())
                std::this_thread::sleep_for(1ms);
        }
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::PathReservationCoordinator reservations;
    axk::app::JobManager jobs{registry, 1U,           1U,    2U,
                              8U,       2048U,        15min, [] { return axk::app::JobManager::Clock::now(); },
                              nullptr,  &reservations};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "request", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto first = jobs.submit(
        "test.job", {{"block", true}, {"source", {{"rootId", "workspace"}, {"relativePath", "first.hds"}}}}, context);
    ASSERT_TRUE(first) << first.error().message;
    while (!first_running.load())
        std::this_thread::sleep_for(1ms);

    const auto queued =
        jobs.submit("test.job", {{"source", {{"rootId", "workspace"}, {"relativePath", "second.hds"}}}}, context);
    ASSERT_TRUE(queued) << queued.error().message;
    EXPECT_FALSE(reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "second.hds"}, axk::app::PathAccessMode::exclusive}));
    ASSERT_TRUE(jobs.cancel(queued->job_id, "owner"));
    EXPECT_EQ(wait_terminal(jobs, queued->job_id).state, axk::app::JobState::cancelled);
    EXPECT_TRUE(reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "second.hds"}, axk::app::PathAccessMode::exclusive}));

    release_first = true;
    EXPECT_EQ(wait_terminal(jobs, first->job_id).state, axk::app::JobState::completed);
}

TEST(JobManager, IdempotentReplayDoesNotReacquireAnActiveExclusiveReservation) {
    std::atomic_bool running{};
    std::atomic_bool release{};
    auto registry = test_registry(
        [&](const nlohmann::json &request, const axk::app::OperationContext &context) {
            running = true;
            while (!release.load() && !context.cancellation.is_cancelled())
                std::this_thread::sleep_for(1ms);
            return axk::app::Result<nlohmann::json>{request};
        },
        axk::app::OperationClass::write, true);
    axk::app::PathReservationCoordinator reservations;
    axk::app::JobManager jobs{registry, 1U,           1U,    2U,
                              8U,       2048U,        15min, [] { return axk::app::JobManager::Clock::now(); },
                              nullptr,  &reservations};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "request", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto request = nlohmann::json{{"output", {{"rootId", "workspace"}, {"relativePath", "result.hds"}}}};
    const auto first = jobs.submit("test.job", request, context, "same-request");
    ASSERT_TRUE(first) << first.error().message;
    while (!running.load())
        std::this_thread::sleep_for(1ms);

    const auto replay = jobs.submit("test.job", request, context, "same-request");
    ASSERT_TRUE(replay) << replay.error().message;
    EXPECT_EQ(replay->job_id, first->job_id);
    EXPECT_FALSE(reservations.try_acquire(
        axk::app::PathAccess{{"workspace", "result.hds"}, axk::app::PathAccessMode::exclusive}));
    release = true;
    EXPECT_EQ(wait_terminal(jobs, first->job_id).state, axk::app::JobState::completed);
}

TEST(JobManager, RejectsQueueOverflowAndNonJobOperations) {
    std::atomic_bool release{};
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &context) {
        while (!release.load() && !context.cancellation.is_cancelled())
            std::this_thread::sleep_for(1ms);
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 1U, 4U};
    auto first = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(first);
    for (;;) {
        auto state = jobs.status(first->job_id, "owner");
        ASSERT_TRUE(state);
        if (state->state == axk::app::JobState::running)
            break;
        std::this_thread::sleep_for(1ms);
    }
    auto second = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "two", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(second);
    const auto overflow = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "three", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_FALSE(overflow);
    EXPECT_EQ(overflow.error().code, "job_queue_full");
    EXPECT_TRUE(overflow.error().retryable);

    const auto wrong_mode = jobs.submit(
        "missing", {},
        {.owner_id = "owner", .request_id = "request", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_FALSE(wrong_mode);
    EXPECT_EQ(wrong_mode.error().code, "unknown_operation");
    release = true;
}

TEST(JobManager, RequiresAndReplaysIdempotentWriteSubmission) {
    std::atomic_uint32_t calls{};
    auto registry = test_registry(
        [&](const nlohmann::json &request, const axk::app::OperationContext &) {
            calls.fetch_add(1U);
            return axk::app::Result<nlohmann::json>{request};
        },
        axk::app::OperationClass::write, true);
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 8U};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto missing = jobs.submit("test.job", {{"value", 1}}, context);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, "idempotency_key_required");

    const auto first = jobs.submit("test.job", {{"value", 1}}, context, "write-one");
    ASSERT_TRUE(first) << first.error().message;
    const auto replay = jobs.submit("test.job", {{"value", 1}}, context, "write-one");
    ASSERT_TRUE(replay) << replay.error().message;
    EXPECT_EQ(replay->job_id, first->job_id);
    EXPECT_EQ(wait_terminal(jobs, first->job_id).state, axk::app::JobState::completed);
    EXPECT_EQ(calls.load(), 1U);

    const auto conflict = jobs.submit("test.job", {{"value", 2}}, context, "write-one");
    ASSERT_FALSE(conflict);
    EXPECT_EQ(conflict.error().code, "idempotency_conflict");
}

TEST(JobManager, ExpiresTerminalJobsAndBoundsRetainedRecords) {
    auto now = axk::app::JobManager::Clock::time_point{};
    auto registry = test_registry([](const nlohmann::json &, const axk::app::OperationContext &) {
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 2U, 4U, 1U, 5s, [&] { return now; }};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto first = jobs.submit("test.job", {}, context);
    ASSERT_TRUE(first);
    EXPECT_EQ(wait_terminal(jobs, first->job_id).state, axk::app::JobState::completed);

    const auto full = jobs.submit("test.job", {}, context);
    ASSERT_FALSE(full);
    EXPECT_EQ(full.error().code, "job_capacity_full");
    EXPECT_TRUE(full.error().retryable);
    now += 5s;
    const auto expired = jobs.status(first->job_id, "owner");
    ASSERT_FALSE(expired);
    EXPECT_EQ(expired.error().code, "job_not_found");
    EXPECT_TRUE(jobs.submit("test.job", {}, context));
}

TEST(JobManager, RunsReadAndWriteClassesIndependently) {
    std::atomic_bool release_read{};
    axk::app::OperationRegistry registry;
    ASSERT_TRUE(registry.declare({"test.read",
                                  "axklib test read",
                                  axk::app::HttpMethod::post,
                                  "/api/v1/test-read",
                                  axk::app::ExecutionMode::job,
                                  {},
                                  "TestRequest",
                                  "TestResult",
                                  axk::app::OperationClass::read,
                                  false}));
    ASSERT_TRUE(registry.declare({"test.write",
                                  "axklib test write",
                                  axk::app::HttpMethod::post,
                                  "/api/v1/test-write",
                                  axk::app::ExecutionMode::job,
                                  {},
                                  "TestRequest",
                                  "TestResult",
                                  axk::app::OperationClass::write,
                                  true}));
    ASSERT_TRUE(registry.bind("test.read", [&](const nlohmann::json &, const axk::app::OperationContext &context) {
        while (!release_read.load() && !context.cancellation.is_cancelled())
            std::this_thread::sleep_for(1ms);
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    }));
    ASSERT_TRUE(registry.bind("test.write", [](const nlohmann::json &, const axk::app::OperationContext &) {
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    }));
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 4U};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto read = jobs.submit("test.read", {}, context);
    ASSERT_TRUE(read);
    for (;;) {
        const auto status = jobs.status(read->job_id, "owner");
        ASSERT_TRUE(status);
        if (status->state == axk::app::JobState::running)
            break;
        std::this_thread::sleep_for(1ms);
    }
    const auto write = jobs.submit("test.write", {}, context, "write-one");
    ASSERT_TRUE(write);
    EXPECT_EQ(wait_terminal(jobs, write->job_id).state, axk::app::JobState::completed);
    release_read = true;
    EXPECT_EQ(wait_terminal(jobs, read->job_id).state, axk::app::JobState::completed);
}

TEST(JobManager, ReservesConflictingWriteDestinationsUntilTheActiveJobTerminates) {
    std::atomic_bool release{};
    auto registry = test_registry(
        [&](const nlohmann::json &, const axk::app::OperationContext &context) {
            while (!release.load() && !context.cancellation.is_cancelled())
                std::this_thread::sleep_for(1ms);
            return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
        },
        axk::app::OperationClass::write, true);
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 8U};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const nlohmann::json request{{"destination", {{"rootId", "workspace"}, {"relativePath", "exports/result"}}}};
    const auto first = jobs.submit("test.job", request, context, "write-one");
    ASSERT_TRUE(first) << first.error().message;
    for (;;) {
        const auto state = jobs.status(first->job_id, "owner");
        ASSERT_TRUE(state);
        if (state->state == axk::app::JobState::running)
            break;
        std::this_thread::sleep_for(1ms);
    }

    const auto same = jobs.submit("test.job", request, context, "write-two");
    ASSERT_FALSE(same);
    EXPECT_EQ(same.error().code, "destination_reserved");
    EXPECT_TRUE(same.error().retryable);
    const auto child = jobs.submit(
        "test.job", {{"output", {{"rootId", "workspace"}, {"relativePath", "exports/result/child.axkpkg"}}}}, context,
        "write-three");
    ASSERT_FALSE(child);
    EXPECT_EQ(child.error().code, "destination_reserved");

    release = true;
    EXPECT_EQ(wait_terminal(jobs, first->job_id).state, axk::app::JobState::completed);
    const auto after = jobs.submit("test.job", request, context, "write-four");
    ASSERT_TRUE(after) << after.error().message;
    EXPECT_EQ(wait_terminal(jobs, after->job_id).state, axk::app::JobState::completed);
}

TEST(JobManager, RejectsExpiredReplayAndKeepsTerminalStateImmutable) {
    auto registry = test_registry([](const nlohmann::json &, const axk::app::OperationContext &context) {
        for (std::uint64_t completed = 1U; completed <= 4U; ++completed) {
            if (context.progress != nullptr)
                context.progress->report({axk::ProgressPhase::reading, completed, 4U, "reading", std::nullopt});
        }
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 2U};
    const auto submitted = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(submitted);
    const auto terminal = wait_terminal(jobs, submitted->job_id);
    ASSERT_EQ(terminal.state, axk::app::JobState::completed);
    const auto expired = jobs.replay(submitted->job_id, "owner", 0U);
    ASSERT_FALSE(expired);
    EXPECT_EQ(expired.error().code, "job_event_replay_expired");

    ASSERT_TRUE(jobs.cancel(submitted->job_id, "owner"));
    const auto unchanged = jobs.status(submitted->job_id, "owner");
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(unchanged->state, axk::app::JobState::completed);
    EXPECT_EQ(unchanged->latest_sequence, terminal.latest_sequence);
}

TEST(JobManager, IgnoresRegressingProgressWithinAPhaseAndContainsSubscriberFailures) {
    auto registry = test_registry([](const nlohmann::json &, const axk::app::OperationContext &context) {
        if (context.progress == nullptr)
            return axk::app::Result<nlohmann::json>{
                std::unexpected(axk::app::Error{"missing_progress", "job progress adapter is missing"})};
        context.progress->report({axk::ProgressPhase::reading, 2U, 4U, "Reading", std::nullopt});
        context.progress->report({axk::ProgressPhase::reading, 1U, 4U, "Reading", std::nullopt});
        context.progress->report({axk::ProgressPhase::reading, 4U, 4U, "Reading", std::nullopt});
        context.progress->report({axk::ProgressPhase::writing, 0U, 1U, "writing", std::nullopt});
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 16U};
    const auto throwing = jobs.subscribe([](const axk::app::JobEvent &) { throw std::runtime_error{"sink"}; });
    ASSERT_NE(throwing, 0U);
    const auto submitted = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(submitted);
    EXPECT_EQ(wait_terminal(jobs, submitted->job_id).state, axk::app::JobState::completed);
    const auto replay = jobs.replay(submitted->job_id, "owner", 0U);
    ASSERT_TRUE(replay);
    std::vector<std::uint64_t> reading;
    for (const auto &event : *replay) {
        if (event.type == "progress" && event.progress && event.progress->phase == "reading")
            reading.push_back(event.progress->completed);
    }
    EXPECT_EQ(reading, (std::vector<std::uint64_t>{2U, 4U}));
    jobs.unsubscribe(throwing);
}

TEST(JobManager, CoalescesProgressBurstsKeepingLiveSnapshotsAndTerminalProgress) {
    for (const auto cancel : {false, true}) {
        std::atomic_bool ready{}, release{};
        auto registry = test_registry(
            [&](const nlohmann::json &, const axk::app::OperationContext &context) -> axk::app::Result<nlohmann::json> {
                for (std::uint64_t count = 0U; count <= 2000U; ++count)
                    context.progress->report({axk::ProgressPhase::reading, count, 4000U, "Reading metadata", {}});
                ready = true;
                while (!release && !context.cancellation.is_cancelled())
                    std::this_thread::sleep_for(1ms);
                if (context.cancellation.is_cancelled())
                    return std::unexpected(axk::app::Error{"operation_cancelled", "cancelled"});
                return nlohmann::json::object();
            });
        axk::app::JobManager jobs{registry, 1U,    1U,    4U,
                                  64U,      2048U, 15min, [] { return axk::app::JobManager::Clock::time_point{}; }};
        const auto submitted = jobs.submit(
            "test.job", {},
            {.owner_id = "owner", .request_id = "burst", .cancellation = {}, .progress = nullptr, .display_path = {}});
        ASSERT_TRUE(submitted);
        for (std::size_t attempt = 0; attempt < 2000U && !ready; ++attempt)
            std::this_thread::sleep_for(1ms);
        ASSERT_TRUE(ready);
        const auto live = jobs.status(submitted->job_id, "owner");
        ASSERT_TRUE(live);
        ASSERT_TRUE(live->progress);
        EXPECT_EQ(live->progress->completed, 2000U);
        EXPECT_EQ(live->latest_sequence, 3U);
        EXPECT_EQ(jobs.metrics().progress_events, 1U);
        if (cancel)
            ASSERT_TRUE(jobs.cancel(submitted->job_id, "owner"));
        else
            release = true;
        const auto terminal = wait_terminal(jobs, submitted->job_id);
        EXPECT_EQ(terminal.state, cancel ? axk::app::JobState::cancelled : axk::app::JobState::completed);
        const auto replay = jobs.replay(submitted->job_id, "owner", 0U);
        ASSERT_TRUE(replay);
        for (std::size_t index = 0; index < replay->size(); ++index)
            EXPECT_EQ((*replay)[index].sequence, index + 1U);
        ASSERT_TRUE(replay->back().progress);
        EXPECT_EQ(replay->back().progress->completed, 2000U);
        EXPECT_EQ(replay->back().state, terminal.state);
    }
}

TEST(JobManager, PublishesProgressAtTwentyHertzAndStageChangesWithoutDelay) {
    std::atomic<std::int64_t> milliseconds{};
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &context) {
        const auto report = [&](std::int64_t at, axk::ProgressPhase phase, std::uint64_t count, std::uint64_t total,
                                std::string label) {
            milliseconds = at;
            context.progress->report({phase, count, total, std::move(label), {}});
        };
        report(0, axk::ProgressPhase::reading, 0U, 100U, "Reading metadata");
        report(10, axk::ProgressPhase::reading, 1U, 100U, "Reading metadata");
        report(49, axk::ProgressPhase::reading, 2U, 100U, "Reading metadata");
        report(50, axk::ProgressPhase::reading, 3U, 100U, "Reading metadata");
        report(51, axk::ProgressPhase::reading, 3U, 100U, "Reading metadata");
        report(52, axk::ProgressPhase::reading, 4U, 100U, "Reading objects");
        report(53, axk::ProgressPhase::reading, 0U, 100U, "Reading next volume");
        report(54, axk::ProgressPhase::reading, 0U, 2U, "Reading next volume");
        report(55, axk::ProgressPhase::reading, 1U, 2U, "Reading next volume");
        report(56, axk::ProgressPhase::reading, 2U, 2U, "Reading next volume");
        report(57, axk::ProgressPhase::publishing, 0U, 1U, "Committing");
        report(58, axk::ProgressPhase::publishing, 1U, 1U, "Committed");
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry,
                              1U,
                              1U,
                              4U,
                              64U,
                              2048U,
                              15min,
                              [&] {
                                  return axk::app::JobManager::Clock::time_point{} +
                                         std::chrono::milliseconds{milliseconds.load()}; }};
    const auto submitted = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "throttle", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(submitted);
    ASSERT_EQ(wait_terminal(jobs, submitted->job_id).state, axk::app::JobState::completed);
    const auto replay = jobs.replay(submitted->job_id, "owner", 0U);
    ASSERT_TRUE(replay);
    std::vector<std::uint64_t> counts;
    for (const auto &event : *replay)
        if (event.type == "progress" && event.progress)
            counts.push_back(event.progress->completed);
    EXPECT_EQ(counts, (std::vector<std::uint64_t>{0U, 3U, 4U, 0U, 0U, 2U, 0U, 1U}));
}

TEST(JobManager, AllowsByteAndObjectCountersWithinTheSameReadingPhase) {
    auto registry = test_registry([](const nlohmann::json &, const axk::app::OperationContext &context) {
        if (context.progress) {
            context.progress->report({axk::ProgressPhase::reading, 4096U, 4096U, "Reading filesystem metadata", {}});
            context.progress->report({axk::ProgressPhase::reading, 0U, 2U, "Reading object metadata", {}});
            context.progress->report({axk::ProgressPhase::reading, 1U, 2U, "Reading object metadata", {}});
            context.progress->report({axk::ProgressPhase::reading, 0U, 2U, "Reading object metadata", {}});
            context.progress->report({axk::ProgressPhase::reading, 2U, 2U, "Reading object metadata", {}});
        }
        return axk::app::Result<nlohmann::json>{nlohmann::json::object()};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 16U};
    const auto submitted = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "counters", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(submitted);
    ASSERT_EQ(wait_terminal(jobs, submitted->job_id).state, axk::app::JobState::completed);
    const auto replay = jobs.replay(submitted->job_id, "owner", 0U);
    ASSERT_TRUE(replay);
    std::vector<std::uint64_t> counts;
    for (const auto &event : *replay) {
        if (event.type == "progress" && event.progress)
            counts.push_back(event.progress->completed);
    }
    EXPECT_EQ(counts, (std::vector<std::uint64_t>{4096U, 0U, 2U}));
}

TEST(JobManager, ConcurrentCancellationOfRunningWorkPublishesOneImmutableTerminalState) {
    std::atomic_bool entered{};
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &context) {
        entered = true;
        while (!context.cancellation.is_cancelled())
            std::this_thread::sleep_for(1ms);
        return axk::app::Result<nlohmann::json>{
            std::unexpected(axk::app::Error{"cancelled", "operation was cancelled"})};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 16U};
    const auto submitted = jobs.submit(
        "test.job", {},
        {.owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}});
    ASSERT_TRUE(submitted);
    while (!entered.load())
        std::this_thread::sleep_for(1ms);

    std::vector<std::thread> callers;
    for (std::size_t index = 0; index < 16U; ++index) {
        callers.emplace_back([&] { EXPECT_TRUE(jobs.cancel(submitted->job_id, "owner")); });
    }
    for (auto &caller : callers) {
        caller.join();
    }
    const auto terminal = wait_terminal(jobs, submitted->job_id);
    ASSERT_EQ(terminal.state, axk::app::JobState::cancelled);
    const auto replay = jobs.replay(submitted->job_id, "owner", 0U);
    ASSERT_TRUE(replay);
    EXPECT_EQ(std::ranges::count(*replay, "cancellation_requested", &axk::app::JobEvent::type), 1);
    EXPECT_EQ(std::ranges::count(*replay, "cancelled", &axk::app::JobEvent::type), 1);
    EXPECT_TRUE(jobs.cancel(submitted->job_id, "owner"));
    const auto unchanged = jobs.status(submitted->job_id, "owner");
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(unchanged->state, axk::app::JobState::cancelled);
    EXPECT_EQ(unchanged->latest_sequence, terminal.latest_sequence);

    const auto metrics = jobs.metrics();
    EXPECT_EQ(metrics.submitted_jobs, 1U);
    EXPECT_EQ(metrics.queued_jobs, 0U);
    EXPECT_EQ(metrics.running_jobs, 0U);
    EXPECT_EQ(metrics.cancelled_jobs, 1U);
    EXPECT_GE(metrics.published_events, 4U);
}

TEST(JobManager, ShutdownCancelsRunningWorkAndRejectsNewAdmission) {
    std::atomic_bool entered{};
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &context) {
        entered = true;
        while (!context.cancellation.is_cancelled())
            std::this_thread::sleep_for(1ms);
        return axk::app::Result<nlohmann::json>{
            std::unexpected(axk::app::Error{"cancelled", "operation was cancelled"})};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 8U};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "one", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto submitted = jobs.submit("test.job", {}, context);
    ASSERT_TRUE(submitted);
    while (!entered.load())
        std::this_thread::sleep_for(1ms);
    jobs.shutdown();
    EXPECT_EQ(wait_terminal(jobs, submitted->job_id).state, axk::app::JobState::cancelled);
    const auto rejected = jobs.submit("test.job", {}, context);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, "job_runtime_stopping");
    EXPECT_TRUE(rejected.error().retryable);
}

TEST(JobManager, StreamsBoundedCoalescedConsoleOutputAndFlushesOnCompletion) {
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &context) {
        for (int i = 1; i <= 550; ++i) {
            if (context.output) {
                const auto stream =
                    (i % 50 == 0) ? axk::app::JobOutputStream::stderr_stream : axk::app::JobOutputStream::stdout_stream;
                context.output(stream, "line-" + std::to_string(i));
            }
        }
        return axk::app::Result<nlohmann::json>{nlohmann::json{{"ok", true}}};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 64U};
    std::vector<axk::app::JobOutputLine> streamed;
    std::mutex streamed_mutex;
    const auto sub = jobs.subscribe([&](const axk::app::JobEvent &event) {
        const std::scoped_lock lock{streamed_mutex};
        streamed.insert(streamed.end(), event.output_lines.begin(), event.output_lines.end());
    });
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "out-1", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto submitted = jobs.submit("test.job", {}, context);
    ASSERT_TRUE(submitted);
    const auto terminal = wait_terminal(jobs, submitted->job_id);
    jobs.unsubscribe(sub);

    ASSERT_EQ(terminal.state, axk::app::JobState::completed);
    ASSERT_TRUE(terminal.output.has_value());
    EXPECT_EQ(terminal.output->total_line_count, 550U);
    EXPECT_TRUE(terminal.output->truncated);
    EXPECT_EQ(terminal.output->lines.size(), 500U);
    EXPECT_EQ(terminal.output->lines.front().line_number, 51U);
    EXPECT_EQ(terminal.output->lines.back().line_number, 550U);
    EXPECT_EQ(terminal.output->lines.back().stream, axk::app::JobOutputStream::stderr_stream);
    EXPECT_EQ(terminal.output->lines.back().text, "line-550");

    // Every single emitted line (1..550) must have been delivered via coalesced events + terminal flush.
    const std::scoped_lock lock{streamed_mutex};
    ASSERT_EQ(streamed.size(), 550U);
    EXPECT_EQ(streamed.front().line_number, 1U);
    EXPECT_EQ(streamed.back().line_number, 550U);
}

TEST(JobManager, FlushesBufferedConsoleOutputAutomaticallyAfterIdleIntervalWhileRunning) {
    std::mutex gate_mutex;
    std::condition_variable gate_cv;
    bool allow_finish = false;

    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &context) {
        if (context.output) {
            // Line 1 flushes immediately; lines 2 and 3 arrive within <200ms and sit in pending_output_lines
            // while the operation goes quiet (e.g. ConvertWithMoss scanning a large ISO).
            context.output(axk::app::JobOutputStream::stdout_stream, "startup-1");
            context.output(axk::app::JobOutputStream::stdout_stream, "startup-2");
            context.output(axk::app::JobOutputStream::stderr_stream, "startup-3");
        }
        std::unique_lock lock{gate_mutex};
        gate_cv.wait(lock, [&] { return allow_finish || context.cancellation.is_cancelled(); });
        return axk::app::Result<nlohmann::json>{nlohmann::json{{"ok", true}}};
    });

    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 32U};
    std::mutex streamed_mutex;
    std::condition_variable streamed_cv;
    std::vector<axk::app::JobOutputLine> streamed;
    const auto sub = jobs.subscribe([&](const axk::app::JobEvent &event) {
        if (event.output_lines.empty())
            return;
        {
            const std::scoped_lock lock{streamed_mutex};
            streamed.insert(streamed.end(), event.output_lines.begin(), event.output_lines.end());
        }
        streamed_cv.notify_all();
    });

    const auto context = axk::app::OperationContext{.owner_id = "owner",
                                                    .request_id = "out-idle-flush",
                                                    .cancellation = {},
                                                    .progress = nullptr,
                                                    .display_path = {}};
    const auto submitted = jobs.submit("test.job", {}, context);
    ASSERT_TRUE(submitted);

    // Wait for all 3 lines to arrive via the timer-triggered flush BEFORE releasing the running job.
    {
        std::unique_lock lock{streamed_mutex};
        const bool arrived = streamed_cv.wait_for(lock, 10s, [&] { return streamed.size() >= 3U; });
        EXPECT_TRUE(arrived) << "Expected buffered startup lines to flush automatically while job is still running; "
                                "received "
                             << streamed.size();
    }

    const auto mid_status = jobs.status(submitted->job_id, "owner");
    ASSERT_TRUE(mid_status);
    EXPECT_EQ(mid_status->state, axk::app::JobState::running);

    {
        const std::scoped_lock lock{gate_mutex};
        allow_finish = true;
    }
    gate_cv.notify_all();

    const auto terminal = wait_terminal(jobs, submitted->job_id);
    jobs.unsubscribe(sub);
    ASSERT_EQ(terminal.state, axk::app::JobState::completed);
    ASSERT_TRUE(terminal.output.has_value());
    EXPECT_EQ(terminal.output->total_line_count, 3U);

    // Verify exact order and zero duplicate emission on terminal flush.
    const std::scoped_lock lock{streamed_mutex};
    ASSERT_EQ(streamed.size(), 3U);
    EXPECT_EQ(streamed[0].line_number, 1U);
    EXPECT_EQ(streamed[0].text, "startup-1");
    EXPECT_EQ(streamed[1].line_number, 2U);
    EXPECT_EQ(streamed[1].text, "startup-2");
    EXPECT_EQ(streamed[2].line_number, 3U);
    EXPECT_EQ(streamed[2].stream, axk::app::JobOutputStream::stderr_stream);
    EXPECT_EQ(streamed[2].text, "startup-3");
}

TEST(JobManager, IdleLifecycleAndRepeatedShutdownDrainCleanlyWithoutSubmittedJobs) {
    auto registry = test_registry([](const nlohmann::json &, const axk::app::OperationContext &) {
        return axk::app::Result<nlohmann::json>{nlohmann::json{{"ok", true}}};
    });
    for (int iteration = 0; iteration < 16; ++iteration) {
        axk::app::JobManager jobs{registry, 1U, 1U, 4U, 8U};
        if (iteration % 2 == 0) {
            jobs.shutdown();
            jobs.shutdown();
        }
    }
}

TEST(JobManager, SanitizesInvalidUtf8AndTruncatesMultiByteLinesSafelyForJsonDump) {
    auto registry = test_registry([&](const nlohmann::json &, const axk::app::OperationContext &context) {
        if (context.output) {
            // Invalid UTF-8 lead/continuation bytes, overlong sequence, control characters, and >512B multi-byte line.
            const std::string bad_bytes = std::string{"Patch\x07\t"} + "\xFF\xFE\x80\xC0\xAF" + " Caf\xC3\xA9";
            context.output(axk::app::JobOutputStream::stdout_stream, bad_bytes);

            std::string long_utf8;
            for (int i = 0; i < 200; ++i)
                long_utf8 += "\xE2\x9C\x93"; // 3-byte U+2713 CHECK MARK -> 600 bytes
            context.output(axk::app::JobOutputStream::stderr_stream, long_utf8);
        }
        return axk::app::Result<nlohmann::json>{nlohmann::json{{"ok", true}}};
    });
    axk::app::JobManager jobs{registry, 1U, 1U, 4U, 16U};
    const auto context = axk::app::OperationContext{
        .owner_id = "owner", .request_id = "out-utf8", .cancellation = {}, .progress = nullptr, .display_path = {}};
    const auto submitted = jobs.submit("test.job", {}, context);
    ASSERT_TRUE(submitted);
    const auto terminal = wait_terminal(jobs, submitted->job_id);
    ASSERT_EQ(terminal.state, axk::app::JobState::completed);
    ASSERT_TRUE(terminal.output.has_value());
    ASSERT_EQ(terminal.output->lines.size(), 2U);

    for (const auto &line : terminal.output->lines) {
        EXPECT_LE(line.text.size(), 512U);
        const auto payload = nlohmann::json{{"text", line.text}};
        EXPECT_NO_THROW((void)payload.dump());
    }
    EXPECT_NE(terminal.output->lines[0].text.find("\xEF\xBF\xBD"), std::string::npos);
    EXPECT_NE(terminal.output->lines[0].text.find("Caf\xC3\xA9"), std::string::npos);
    EXPECT_EQ(terminal.output->lines[0].text.find('\x07'), std::string::npos);
    EXPECT_TRUE(terminal.output->lines[1].text.ends_with("..."));
}

} // namespace
