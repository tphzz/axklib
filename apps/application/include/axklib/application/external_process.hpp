#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "axklib/application/contracts.hpp"
#include "axklib/io.hpp"

namespace axk::app {

struct ExternalProcessEnvironmentOverride {
    std::string name;
    // std::nullopt removes the variable from the child environment.
    std::optional<std::string> value;
};

struct ExternalProcessRequest {
    std::filesystem::path executable;
    std::vector<std::string> arguments;
    std::optional<std::filesystem::path> working_directory;
    std::vector<ExternalProcessEnvironmentOverride> environment_overrides;
    std::chrono::milliseconds timeout{std::chrono::seconds{30}};
    std::size_t maximum_stdout_bytes{4U * 1024U * 1024U};
    std::size_t maximum_stderr_bytes{4U * 1024U * 1024U};
    std::function<void(std::string_view)> on_stdout_line;
    std::function<void(std::string_view)> on_stderr_line;
};

struct ExternalProcessResult {
    int exit_code{-1};
    bool timed_out{};
    bool cancelled{};
    bool stdout_truncated{};
    bool stderr_truncated{};
    std::string stdout_text;
    std::string stderr_text;
};

[[nodiscard]] Result<ExternalProcessResult> run_external_process(const ExternalProcessRequest &request,
                                                                 const axk::CancellationToken &cancellation = {});

} // namespace axk::app
