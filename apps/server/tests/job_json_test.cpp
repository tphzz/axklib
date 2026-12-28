#include <gtest/gtest.h>

#include "axklib/server/job_json.hpp"

namespace {

TEST(ServerJobJson, SerializesStableSnapshotWithoutOwnerOrNativeState) {
    const axk::app::JobSnapshot snapshot{
        .job_id = "job-one",
        .operation_id = "test.operation",
        .state = axk::app::JobState::completed,
        .latest_sequence = 3U,
        .progress = axk::app::JobProgress{"writing", 2U, 2U, "done"},
        .result = std::optional<nlohmann::json>{nlohmann::json{{"value", 7}}},
        .error = std::nullopt,
        .output = axk::app::JobOutputSnapshot{
            .lines = {{1U, axk::app::JobOutputStream::stdout_stream, "Analyzing: disc.iso"},
                      {2U, axk::app::JobOutputStream::stderr_stream, "Warning: skipped empty zone"}},
            .total_line_count = 2U,
            .truncated = false}};
    const auto document = axk::server::job_snapshot_json(snapshot);
    EXPECT_EQ(document.at("state"), "COMPLETED");
    EXPECT_EQ(document.at("progress").at("phase"), "writing");
    EXPECT_EQ(document.at("result").at("value"), 7);
    EXPECT_TRUE(document.at("error").is_null());
    ASSERT_TRUE(document.at("output").is_object());
    EXPECT_EQ(document.at("output").at("totalLineCount"), 2U);
    EXPECT_FALSE(document.at("output").at("truncated").get<bool>());
    ASSERT_EQ(document.at("output").at("lines").size(), 2U);
    EXPECT_EQ(document.at("output").at("lines").at(0).at("stream"), "STDOUT");
    EXPECT_EQ(document.at("output").at("lines").at(1).at("stream"), "STDERR");
    EXPECT_FALSE(document.contains("ownerId"));
}

TEST(ServerJobJson, SerializesVersionedEventWithoutOwner) {
    const axk::app::JobEvent event{
        .event_id = "event-one",
        .sequence = 4U,
        .job_id = "job-one",
        .operation_id = "test.operation",
        .owner_id = "private-principal",
        .type = "output",
        .state = axk::app::JobState::running,
        .timestamp_unix_ms = 123U,
        .progress = axk::app::JobProgress{"reading", 1U, 3U, "read"},
        .output_lines = {{1U, axk::app::JobOutputStream::stdout_stream, "Writing program 1"}}};
    const auto document = axk::server::job_event_json(event);
    EXPECT_EQ(document.at("schemaVersion"), "1");
    EXPECT_EQ(document.at("state"), "RUNNING");
    EXPECT_EQ(document.at("jobUrl"), "/api/v1/jobs/job-one");
    ASSERT_TRUE(document.at("outputLines").is_array());
    ASSERT_EQ(document.at("outputLines").size(), 1U);
    EXPECT_EQ(document.at("outputLines").at(0).at("lineNumber"), 1U);
    EXPECT_EQ(document.at("outputLines").at(0).at("stream"), "STDOUT");
    EXPECT_EQ(document.at("outputLines").at(0).at("text"), "Writing program 1");
    EXPECT_FALSE(document.contains("ownerId"));
    EXPECT_NO_THROW((void)document.dump());
}

TEST(ServerJobJson, DumpsSanitizedUtf8ReplacementLinesWithoutThrowing) {
    const axk::app::JobSnapshot snapshot{
        .job_id = "job-utf8",
        .operation_id = "test.operation",
        .state = axk::app::JobState::running,
        .latest_sequence = 2U,
        .progress = std::nullopt,
        .result = std::nullopt,
        .error = std::nullopt,
        .output = axk::app::JobOutputSnapshot{
            .lines = {{1U, axk::app::JobOutputStream::stdout_stream, "Patch \xEF\xBF\xBD Caf\xC3\xA9"}},
            .total_line_count = 1U,
            .truncated = false}};
    const auto serialized = axk::server::job_snapshot_json(snapshot);
    EXPECT_NO_THROW((void)serialized.dump());
}

} // namespace
