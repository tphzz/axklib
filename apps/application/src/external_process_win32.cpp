#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "external_process_internal.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <expected>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace axk::app::external_process_internal {
namespace {

struct UniqueHandle {
    HANDLE value{nullptr};
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE handle) noexcept : value(handle) {}
    ~UniqueHandle() { reset(); }
    UniqueHandle(const UniqueHandle &) = delete;
    UniqueHandle &operator=(const UniqueHandle &) = delete;
    UniqueHandle(UniqueHandle &&other) noexcept : value(std::exchange(other.value, nullptr)) {}
    UniqueHandle &operator=(UniqueHandle &&other) noexcept {
        if (this != &other) {
            reset();
            value = std::exchange(other.value, nullptr);
        }
        return *this;
    }
    void reset(HANDLE replacement = nullptr) noexcept {
        if (value != nullptr && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
        value = replacement;
    }
    [[nodiscard]] bool valid() const noexcept { return value != nullptr && value != INVALID_HANDLE_VALUE; }
};

Result<std::wstring> utf8_to_wide(std::string_view text) {
    if (text.empty())
        return std::wstring{};
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return std::unexpected(Error{"invalid_process_request", "string exceeds Windows API length limit"});
    const int needed =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0)
        return std::unexpected(Error{"invalid_process_request", "string is not valid UTF-8"});
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wide.data(),
                            needed) <= 0) {
        return std::unexpected(Error{"invalid_process_request", "UTF-8 to UTF-16 conversion failed"});
    }
    return wide;
}

std::wstring quote_windows_argument(std::wstring_view arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring_view::npos)
        return std::wstring{arg};
    std::wstring quoted;
    quoted.push_back(L'"');
    std::size_t backslashes = 0;
    for (const wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        if (ch == L'"') {
            quoted.append(backslashes * 2U + 1U, L'\\');
            quoted.push_back(L'"');
            backslashes = 0;
            continue;
        }
        if (backslashes > 0) {
            quoted.append(backslashes, L'\\');
            backslashes = 0;
        }
        quoted.push_back(ch);
    }
    if (backslashes > 0)
        quoted.append(backslashes * 2U, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

Result<std::vector<wchar_t>>
build_windows_environment_block(const std::vector<ExternalProcessEnvironmentOverride> &overrides) {
    if (overrides.empty())
        return std::vector<wchar_t>{};

    struct CaseInsensitiveLess {
        bool operator()(const std::wstring &left, const std::wstring &right) const noexcept {
            return CompareStringOrdinal(left.c_str(), static_cast<int>(left.size()), right.c_str(),
                                        static_cast<int>(right.size()), TRUE) == CSTR_LESS_THAN;
        }
    };

    std::map<std::wstring, std::wstring, CaseInsensitiveLess> env_map;
    LPWCH raw_env = GetEnvironmentStringsW();
    if (raw_env != nullptr) {
        for (const wchar_t *cursor = raw_env; *cursor != L'\0';) {
            const std::wstring_view entry{cursor};
            cursor += entry.size() + 1U;
            const auto eq = entry.find(L'=', entry.starts_with(L'=') ? 1U : 0U);
            if (eq != std::wstring_view::npos)
                env_map[std::wstring{entry.substr(0, eq)}] = std::wstring{entry.substr(eq + 1U)};
        }
        FreeEnvironmentStringsW(raw_env);
    }

    for (const auto &entry : overrides) {
        auto wide_name = utf8_to_wide(entry.name);
        if (!wide_name)
            return std::unexpected(wide_name.error());
        if (!entry.value.has_value()) {
            env_map.erase(*wide_name);
        } else {
            auto wide_value = utf8_to_wide(*entry.value);
            if (!wide_value)
                return std::unexpected(wide_value.error());
            env_map[*wide_name] = std::move(*wide_value);
        }
    }

    std::vector<wchar_t> block;
    for (const auto &[key, value] : env_map) {
        block.insert(block.end(), key.begin(), key.end());
        block.push_back(L'=');
        block.insert(block.end(), value.begin(), value.end());
        block.push_back(L'\0');
    }
    if (block.empty())
        block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

} // namespace

Result<ExternalProcessResult> run_windows_process(const ExternalProcessRequest &request,
                                                  const axk::CancellationToken &cancellation) {
    if (cancellation.is_cancelled()) {
        ExternalProcessResult cancelled_result;
        cancelled_result.cancelled = true;
        return cancelled_result;
    }

    const std::wstring app_path = request.executable.wstring();
    std::wstring command_line = quote_windows_argument(app_path);
    for (const auto &arg : request.arguments) {
        auto wide_arg = utf8_to_wide(arg);
        if (!wide_arg)
            return std::unexpected(wide_arg.error());
        command_line.push_back(L' ');
        command_line.append(quote_windows_argument(*wide_arg));
    }

    auto env_block = build_windows_environment_block(request.environment_overrides);
    if (!env_block)
        return std::unexpected(env_block.error());

    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = sizeof(inheritable);
    inheritable.bInheritHandle = TRUE;

    HANDLE stdout_read_raw = nullptr;
    HANDLE stdout_write_raw = nullptr;
    if (!CreatePipe(&stdout_read_raw, &stdout_write_raw, &inheritable, 0))
        return std::unexpected(Error{"external_process_spawn_failed", "failed to create stdout pipe"});
    UniqueHandle stdout_read{stdout_read_raw};
    UniqueHandle stdout_write{stdout_write_raw};
    SetHandleInformation(stdout_read.value, HANDLE_FLAG_INHERIT, 0);

    HANDLE stderr_read_raw = nullptr;
    HANDLE stderr_write_raw = nullptr;
    if (!CreatePipe(&stderr_read_raw, &stderr_write_raw, &inheritable, 0))
        return std::unexpected(Error{"external_process_spawn_failed", "failed to create stderr pipe"});
    UniqueHandle stderr_read{stderr_read_raw};
    UniqueHandle stderr_write{stderr_write_raw};
    SetHandleInformation(stderr_read.value, HANDLE_FLAG_INHERIT, 0);

    UniqueHandle nul_in{CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    if (!nul_in.valid())
        return std::unexpected(Error{"external_process_spawn_failed", "failed to open NUL for child stdin"});

    UniqueHandle job{CreateJobObjectW(nullptr, nullptr)};
    if (!job.valid())
        return std::unexpected(Error{"external_process_spawn_failed", "failed to create Windows job object"});
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
        return std::unexpected(Error{"external_process_spawn_failed", "failed to configure Windows job object"});

    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<std::byte> attr_storage(attr_size);
    auto *attr_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_storage.data());
    if (!InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_size))
        return std::unexpected(Error{"external_process_spawn_failed", "failed to initialize process attributes"});
    struct AttributeListGuard {
        LPPROC_THREAD_ATTRIBUTE_LIST list;
        ~AttributeListGuard() { DeleteProcThreadAttributeList(list); }
    } attr_guard{attr_list};

    std::array<HANDLE, 3> inherited_handles{nul_in.value, stdout_write.value, stderr_write.value};
    if (!UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited_handles.data(),
                                   inherited_handles.size() * sizeof(HANDLE), nullptr, nullptr)) {
        return std::unexpected(Error{"external_process_spawn_failed", "failed to bind child handle list"});
    }

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = nul_in.value;
    startup.StartupInfo.hStdOutput = stdout_write.value;
    startup.StartupInfo.hStdError = stderr_write.value;
    startup.lpAttributeList = attr_list;

    std::wstring cwd_wide;
    const wchar_t *cwd_ptr = nullptr;
    if (request.working_directory.has_value()) {
        cwd_wide = request.working_directory->wstring();
        cwd_ptr = cwd_wide.c_str();
    }

    PROCESS_INFORMATION proc_info{};
    const DWORD flags = CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT;
    const BOOL created = CreateProcessW(app_path.c_str(), command_line.data(), nullptr, nullptr, TRUE, flags,
                                        env_block->empty() ? nullptr : static_cast<LPVOID>(env_block->data()), cwd_ptr,
                                        &startup.StartupInfo, &proc_info);
    if (!created) {
        return std::unexpected(
            Error{"external_process_spawn_failed",
                  "failed to launch external process (Win32 error " + std::to_string(GetLastError()) + ")"});
    }

    UniqueHandle child_process{proc_info.hProcess};
    UniqueHandle child_thread{proc_info.hThread};
    nul_in.reset();
    stdout_write.reset();
    stderr_write.reset();

    if (!AssignProcessToJobObject(job.value, child_process.value)) {
        TerminateProcess(child_process.value, 1);
        WaitForSingleObject(child_process.value, 5000);
        return std::unexpected(Error{"external_process_spawn_failed", "failed to assign process to job object"});
    }
    if (ResumeThread(child_thread.value) == static_cast<DWORD>(-1)) {
        TerminateJobObject(job.value, 1);
        WaitForSingleObject(child_process.value, 5000);
        return std::unexpected(Error{"external_process_spawn_failed", "failed to resume child process"});
    }
    child_thread.reset();

    StreamAccumulator stdout_acc{request.maximum_stdout_bytes, request.on_stdout_line};
    StreamAccumulator stderr_acc{request.maximum_stderr_bytes, request.on_stderr_line};
    std::mutex callback_mutex;

    auto drain_pipe = [&callback_mutex](HANDLE pipe_handle, StreamAccumulator &acc) {
        std::array<char, 8192> chunk{};
        DWORD bytes_read = 0;
        while (ReadFile(pipe_handle, chunk.data(), static_cast<DWORD>(chunk.size()), &bytes_read, nullptr) &&
               bytes_read > 0) {
            std::scoped_lock lock{callback_mutex};
            acc.append(std::string_view{chunk.data(), static_cast<std::size_t>(bytes_read)});
        }
        std::scoped_lock lock{callback_mutex};
        acc.flush();
    };

    std::thread stdout_reader(drain_pipe, stdout_read.value, std::ref(stdout_acc));
    std::thread stderr_reader(drain_pipe, stderr_read.value, std::ref(stderr_acc));

    const auto deadline = std::chrono::steady_clock::now() + request.timeout;
    bool timed_out = false;
    bool cancelled = false;
    while (true) {
        const DWORD wait_status = WaitForSingleObject(child_process.value, static_cast<DWORD>(kPollInterval.count()));
        if (wait_status == WAIT_OBJECT_0)
            break;
        if (cancellation.is_cancelled()) {
            cancelled = true;
            TerminateJobObject(job.value, 1);
            WaitForSingleObject(child_process.value, 5000);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timed_out = true;
            TerminateJobObject(job.value, 1);
            WaitForSingleObject(child_process.value, 5000);
            break;
        }
    }

    job.reset();
    if (stdout_reader.joinable())
        stdout_reader.join();
    if (stderr_reader.joinable())
        stderr_reader.join();

    DWORD exit_code = 0;
    if (!GetExitCodeProcess(child_process.value, &exit_code))
        exit_code = 1;

    ExternalProcessResult result;
    result.exit_code = static_cast<int>(exit_code);
    result.timed_out = timed_out;
    result.cancelled = cancelled;
    result.stdout_truncated = stdout_acc.truncated;
    result.stderr_truncated = stderr_acc.truncated;
    result.stdout_text = std::move(stdout_acc.buffer);
    result.stderr_text = std::move(stderr_acc.buffer);
    return result;
}

} // namespace axk::app::external_process_internal

#endif
