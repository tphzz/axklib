#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "axklib/application/external_process.hpp"

namespace {

std::filesystem::path helper_path() { return std::filesystem::path{AXK_EXTERNAL_PROCESS_TEST_HELPER}; }

TEST(ExternalProcessTest, PassesArgumentsWithSpacesQuotesAndBackslashesLiterally) {
    axk::app::ExternalProcessRequest request;
    request.executable = helper_path();
    request.arguments = {"--echo-args",    "plain", "two words", R"(quote"inside)", R"(trailing\backslash\)",
                         R"(slash\"quote)"};
    auto result = axk::app::run_external_process(request);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ(result->exit_code, 0);
    EXPECT_FALSE(result->timed_out);
    EXPECT_FALSE(result->cancelled);
    const std::string expected_backslashes = std::string{"trailing"} + '\\' + "backslash" + '\\';
    const std::string expected_slash_quote = std::string{"slash"} + '\\' + "\"quote";
    EXPECT_EQ(result->stdout_text,
              "plain\ntwo words\nquote\"inside\n" + expected_backslashes + "\n" + expected_slash_quote + "\n");
}

TEST(ExternalProcessTest, AppliesEnvironmentSetAndUnsetOverrides) {
    axk::app::ExternalProcessRequest set_req;
    set_req.executable = helper_path();
    set_req.arguments = {"--env", "AXK_TEST_ENV_KEY"};
    set_req.environment_overrides = {{"AXK_TEST_ENV_KEY", std::string{"hello-cwm"}}};
    auto set_res = axk::app::run_external_process(set_req);
    ASSERT_TRUE(set_res.has_value()) << set_res.error().message;
    EXPECT_EQ(set_res->stdout_text, "hello-cwm\n");

    axk::app::ExternalProcessRequest unset_req;
    unset_req.executable = helper_path();
    unset_req.arguments = {"--env", "AXK_TEST_INHERITED_VAR"};
#if defined(_WIN32)
    _putenv_s("AXK_TEST_INHERITED_VAR", "from-parent");
#else
    ::setenv("AXK_TEST_INHERITED_VAR", "from-parent", 1);
#endif
    auto inherited_res = axk::app::run_external_process(unset_req);
    ASSERT_TRUE(inherited_res.has_value()) << inherited_res.error().message;
    EXPECT_EQ(inherited_res->stdout_text, "from-parent\n");

    unset_req.environment_overrides = {{"AXK_TEST_INHERITED_VAR", std::nullopt}};
    auto unset_res = axk::app::run_external_process(unset_req);
#if defined(_WIN32)
    _putenv_s("AXK_TEST_INHERITED_VAR", "");
#else
    ::unsetenv("AXK_TEST_INHERITED_VAR");
#endif
    ASSERT_TRUE(unset_res.has_value()) << unset_res.error().message;
    EXPECT_EQ(unset_res->stdout_text, "<UNSET>\n");
}

TEST(ExternalProcessTest, StreamsStderrLinesAndPropagatesExitCode) {
    std::vector<std::string> lines;
    axk::app::ExternalProcessRequest request;
    request.executable = helper_path();
    request.arguments = {"--stderr-lines"};
    request.on_stderr_line = [&lines](std::string_view line) { lines.emplace_back(line); };
    auto result = axk::app::run_external_process(request);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ(result->exit_code, 0);
    ASSERT_EQ(lines.size(), 3U);
    EXPECT_EQ(lines[0], "CWM_PROGRESS pct=0 phase=start detail=begin");
    EXPECT_EQ(lines[1], "CWM_PROGRESS pct=50 phase=sample detail=kick.wav");
    EXPECT_EQ(lines[2], "CWM_PROGRESS pct=100 phase=done detail=");

    axk::app::ExternalProcessRequest exit_req;
    exit_req.executable = helper_path();
    exit_req.arguments = {"--exit-code", "7"};
    auto exit_res = axk::app::run_external_process(exit_req);
    ASSERT_TRUE(exit_res.has_value());
    EXPECT_EQ(exit_res->exit_code, 7);
}

TEST(ExternalProcessTest, DrainsLargeSimultaneousStdoutAndStderrWithoutDeadlockAndEnforcesCaps) {
    axk::app::ExternalProcessRequest request;
    request.executable = helper_path();
    request.arguments = {"--flood", "262144"};
    request.maximum_stdout_bytes = 16384U;
    request.maximum_stderr_bytes = 8192U;
    auto result = axk::app::run_external_process(request);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ(result->exit_code, 0);
    EXPECT_TRUE(result->stdout_truncated);
    EXPECT_TRUE(result->stderr_truncated);
    EXPECT_EQ(result->stdout_text.size(), 16384U);
    EXPECT_EQ(result->stderr_text.size(), 8192U);
}

TEST(ExternalProcessTest, EnforcesTimeoutAndCooperativeCancellationPromptly) {
    axk::app::ExternalProcessRequest timeout_req;
    timeout_req.executable = helper_path();
    timeout_req.arguments = {"--sleep-ms", "10000"};
    timeout_req.timeout = std::chrono::milliseconds{200};
    auto timeout_res = axk::app::run_external_process(timeout_req);
    ASSERT_TRUE(timeout_res.has_value()) << timeout_res.error().message;
    EXPECT_TRUE(timeout_res->timed_out);
    EXPECT_FALSE(timeout_res->cancelled);

    axk::CancellationSource cancel_source;
    std::thread canceller([&cancel_source]() {
        std::this_thread::sleep_for(std::chrono::milliseconds{150});
        cancel_source.cancel();
    });
    axk::app::ExternalProcessRequest cancel_req;
    cancel_req.executable = helper_path();
    cancel_req.arguments = {"--sleep-ms", "10000"};
    cancel_req.timeout = std::chrono::seconds{10};
    auto cancel_res = axk::app::run_external_process(cancel_req, cancel_source.token());
    canceller.join();
    ASSERT_TRUE(cancel_res.has_value()) << cancel_res.error().message;
    EXPECT_TRUE(cancel_res->cancelled);
    EXPECT_FALSE(cancel_res->timed_out);
}

} // namespace
