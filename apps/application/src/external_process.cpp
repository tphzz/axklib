#include "axklib/application/external_process.hpp"

#include <expected>
#include <string_view>

#include "external_process_internal.hpp"

namespace axk::app {
namespace {

bool has_embedded_nul(std::string_view text) noexcept { return text.find('\0') != std::string_view::npos; }

Result<void> validate_request(const ExternalProcessRequest &request) {
    if (request.executable.empty())
        return std::unexpected(Error{"invalid_process_request", "executable path must not be empty"});
    if (request.timeout.count() <= 0)
        return std::unexpected(Error{"invalid_process_request", "process timeout must be positive"});
    for (const auto &argument : request.arguments) {
        if (has_embedded_nul(argument))
            return std::unexpected(Error{"invalid_process_request", "process arguments must not contain NUL bytes"});
    }
    for (const auto &entry : request.environment_overrides) {
        if (entry.name.empty() || entry.name.find('=') != std::string::npos || has_embedded_nul(entry.name)) {
            return std::unexpected(
                Error{"invalid_process_request", "environment variable name is empty or contains invalid characters"});
        }
        if (entry.value && has_embedded_nul(*entry.value)) {
            return std::unexpected(
                Error{"invalid_process_request", "environment variable value must not contain NUL bytes"});
        }
    }
    return {};
}

} // namespace

Result<ExternalProcessResult> run_external_process(const ExternalProcessRequest &request,
                                                   const axk::CancellationToken &cancellation) {
    if (auto valid = validate_request(request); !valid)
        return std::unexpected(valid.error());
#if defined(_WIN32)
    return external_process_internal::run_windows_process(request, cancellation);
#else
    return external_process_internal::run_posix_process(request, cancellation);
#endif
}

} // namespace axk::app
