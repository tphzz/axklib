#if !defined(_WIN32)

#include "external_process_internal.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstring>
#include <expected>
#include <fcntl.h>
#include <map>
#include <poll.h>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "axklib/utf8.hpp"

#if defined(__APPLE__)
#include <crt_externs.h>
#else
extern char **environ;
#endif

namespace axk::app::external_process_internal {
namespace {

struct UniqueFd {
    int fd{-1};
    UniqueFd() = default;
    explicit UniqueFd(int descriptor) noexcept : fd(descriptor) {}
    ~UniqueFd() { reset(); }
    UniqueFd(const UniqueFd &) = delete;
    UniqueFd &operator=(const UniqueFd &) = delete;
    UniqueFd(UniqueFd &&other) noexcept : fd(std::exchange(other.fd, -1)) {}
    UniqueFd &operator=(UniqueFd &&other) noexcept {
        if (this != &other) {
            reset();
            fd = std::exchange(other.fd, -1);
        }
        return *this;
    }
    void reset(int replacement = -1) noexcept {
        if (fd >= 0)
            ::close(fd);
        fd = replacement;
    }
    [[nodiscard]] bool valid() const noexcept { return fd >= 0; }
};

Result<std::pair<UniqueFd, UniqueFd>> make_cloexec_pipe() {
    int fds[2]{-1, -1};
#if defined(__linux__)
    if (::pipe2(fds, O_CLOEXEC) != 0) {
        return std::unexpected(
            Error{"external_process_spawn_failed", std::string{"pipe2 failed: "} + std::strerror(errno)});
    }
#else
    if (::pipe(fds) != 0) {
        return std::unexpected(
            Error{"external_process_spawn_failed", std::string{"pipe failed: "} + std::strerror(errno)});
    }
    if (::fcntl(fds[0], F_SETFD, FD_CLOEXEC) != 0 || ::fcntl(fds[1], F_SETFD, FD_CLOEXEC) != 0) {
        const int err = errno;
        ::close(fds[0]);
        ::close(fds[1]);
        return std::unexpected(
            Error{"external_process_spawn_failed", std::string{"fcntl(FD_CLOEXEC) failed: "} + std::strerror(err)});
    }
#endif
    return std::pair<UniqueFd, UniqueFd>{UniqueFd{fds[0]}, UniqueFd{fds[1]}};
}

bool set_nonblocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

std::vector<std::string> build_posix_environment(const std::vector<ExternalProcessEnvironmentOverride> &overrides) {
    std::map<std::string, std::string> env_map;
#if defined(__APPLE__)
    char **raw_env = *_NSGetEnviron();
#else
    char **raw_env = environ;
#endif
    if (raw_env != nullptr) {
        for (char **cursor = raw_env; *cursor != nullptr; ++cursor) {
            const std::string_view entry{*cursor};
            const auto eq = entry.find('=');
            if (eq != std::string_view::npos)
                env_map[std::string{entry.substr(0, eq)}] = std::string{entry.substr(eq + 1U)};
        }
    }
    for (const auto &entry : overrides) {
        if (!entry.value.has_value())
            env_map.erase(entry.name);
        else
            env_map[entry.name] = *entry.value;
    }
    std::vector<std::string> entries;
    entries.reserve(env_map.size());
    for (const auto &[key, value] : env_map)
        entries.push_back(key + "=" + value);
    return entries;
}

void terminate_process_group(pid_t pid, int &wait_status, bool &reaped, bool &have_wait_status) noexcept {
    if (pid <= 0)
        return;
    if (reaped) {
        (void)::kill(-pid, SIGKILL);
        return;
    }
    (void)::kill(-pid, SIGTERM);
    const auto grace_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{500};
    while (std::chrono::steady_clock::now() < grace_deadline) {
        const pid_t status_pid = ::waitpid(pid, &wait_status, WNOHANG);
        if (status_pid == pid) {
            reaped = true;
            have_wait_status = true;
            return;
        }
        if (status_pid < 0 && errno != EINTR) {
            reaped = true;
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{20});
    }
    (void)::kill(-pid, SIGKILL);
    while (!reaped) {
        const pid_t status_pid = ::waitpid(pid, &wait_status, 0);
        if (status_pid == pid) {
            reaped = true;
            have_wait_status = true;
        } else if (status_pid < 0 && errno != EINTR) {
            reaped = true;
        }
    }
}

void drain_nonblocking_fd(UniqueFd &fd, StreamAccumulator &acc) {
    if (!fd.valid())
        return;
    std::array<char, 8192> chunk{};
    while (true) {
        const ssize_t count = ::read(fd.fd, chunk.data(), chunk.size());
        if (count > 0) {
            acc.append(std::string_view{chunk.data(), static_cast<std::size_t>(count)});
            continue;
        }
        if (count == 0) {
            acc.flush();
            fd.reset();
            return;
        }
        if (errno == EINTR)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return;
        acc.flush();
        fd.reset();
        return;
    }
}

} // namespace

Result<ExternalProcessResult> run_posix_process(const ExternalProcessRequest &request,
                                                const axk::CancellationToken &cancellation) {
    if (cancellation.is_cancelled()) {
        ExternalProcessResult cancelled_result;
        cancelled_result.cancelled = true;
        return cancelled_result;
    }

    auto stdout_pipe = make_cloexec_pipe();
    if (!stdout_pipe)
        return std::unexpected(stdout_pipe.error());
    auto stderr_pipe = make_cloexec_pipe();
    if (!stderr_pipe)
        return std::unexpected(stderr_pipe.error());
    UniqueFd dev_null{::open("/dev/null", O_RDONLY | O_CLOEXEC)};
    if (!dev_null.valid()) {
        return std::unexpected(
            Error{"external_process_spawn_failed", std::string{"open(/dev/null) failed: "} + std::strerror(errno)});
    }
    if (!set_nonblocking(stdout_pipe->first.fd) || !set_nonblocking(stderr_pipe->first.fd)) {
        return std::unexpected(Error{"external_process_spawn_failed", "failed to mark process pipes non-blocking"});
    }

    posix_spawn_file_actions_t file_actions{};
    if (posix_spawn_file_actions_init(&file_actions) != 0)
        return std::unexpected(Error{"external_process_spawn_failed", "posix_spawn_file_actions_init failed"});
    struct FileActionsGuard {
        posix_spawn_file_actions_t *actions;
        ~FileActionsGuard() { posix_spawn_file_actions_destroy(actions); }
    } actions_guard{&file_actions};

    if (posix_spawn_file_actions_adddup2(&file_actions, dev_null.fd, STDIN_FILENO) != 0 ||
        posix_spawn_file_actions_adddup2(&file_actions, stdout_pipe->second.fd, STDOUT_FILENO) != 0 ||
        posix_spawn_file_actions_adddup2(&file_actions, stderr_pipe->second.fd, STDERR_FILENO) != 0) {
        return std::unexpected(Error{"external_process_spawn_failed", "failed to bind child stdio descriptors"});
    }
    if (request.working_directory.has_value()) {
        const std::string cwd_utf8 = axk::text::path_to_utf8(*request.working_directory);
#if defined(__APPLE__) || (defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 29)))
        if (posix_spawn_file_actions_addchdir_np(&file_actions, cwd_utf8.c_str()) != 0) {
            return std::unexpected(
                Error{"external_process_spawn_failed", "failed to set working directory for child process"});
        }
#else
        return std::unexpected(
            Error{"external_process_spawn_failed", "working directory override is not supported on this libc"});
#endif
    }

    posix_spawnattr_t spawn_attr{};
    if (posix_spawnattr_init(&spawn_attr) != 0)
        return std::unexpected(Error{"external_process_spawn_failed", "posix_spawnattr_init failed"});
    struct AttrGuard {
        posix_spawnattr_t *attr;
        ~AttrGuard() { posix_spawnattr_destroy(attr); }
    } attr_guard{&spawn_attr};

    short spawn_flags = POSIX_SPAWN_SETPGROUP;
#if defined(POSIX_SPAWN_CLOEXEC_DEFAULT)
    spawn_flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    if (posix_spawnattr_setflags(&spawn_attr, spawn_flags) != 0 || posix_spawnattr_setpgroup(&spawn_attr, 0) != 0)
        return std::unexpected(Error{"external_process_spawn_failed", "failed to configure posix_spawn attributes"});

    const std::string exec_utf8 = axk::text::path_to_utf8(request.executable);
    std::vector<std::string> argv_storage;
    argv_storage.reserve(request.arguments.size() + 1U);
    argv_storage.push_back(exec_utf8);
    argv_storage.insert(argv_storage.end(), request.arguments.begin(), request.arguments.end());
    std::vector<char *> argv_ptrs;
    argv_ptrs.reserve(argv_storage.size() + 1U);
    for (auto &arg : argv_storage)
        argv_ptrs.push_back(arg.data());
    argv_ptrs.push_back(nullptr);

    auto env_storage = build_posix_environment(request.environment_overrides);
    std::vector<char *> env_ptrs;
    env_ptrs.reserve(env_storage.size() + 1U);
    for (auto &entry : env_storage)
        env_ptrs.push_back(entry.data());
    env_ptrs.push_back(nullptr);

    pid_t child_pid = -1;
    const int spawn_err =
        ::posix_spawn(&child_pid, exec_utf8.c_str(), &file_actions, &spawn_attr, argv_ptrs.data(), env_ptrs.data());
    if (spawn_err != 0) {
        return std::unexpected(Error{"external_process_spawn_failed",
                                     std::string{"failed to launch external process: "} + std::strerror(spawn_err)});
    }

    dev_null.reset();
    stdout_pipe->second.reset();
    stderr_pipe->second.reset();

    StreamAccumulator stdout_acc{request.maximum_stdout_bytes, request.on_stdout_line};
    StreamAccumulator stderr_acc{request.maximum_stderr_bytes, request.on_stderr_line};
    const auto deadline = std::chrono::steady_clock::now() + request.timeout;
    int wait_status = 0;
    bool reaped = false;
    bool have_wait_status = false;
    bool timed_out = false;
    bool cancelled = false;

    while (!reaped || stdout_pipe->first.valid() || stderr_pipe->first.valid()) {
        if (cancellation.is_cancelled()) {
            cancelled = true;
            terminate_process_group(child_pid, wait_status, reaped, have_wait_status);
            drain_nonblocking_fd(stdout_pipe->first, stdout_acc);
            drain_nonblocking_fd(stderr_pipe->first, stderr_acc);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timed_out = true;
            terminate_process_group(child_pid, wait_status, reaped, have_wait_status);
            drain_nonblocking_fd(stdout_pipe->first, stdout_acc);
            drain_nonblocking_fd(stderr_pipe->first, stderr_acc);
            break;
        }

        std::array<pollfd, 2> fds{};
        nfds_t nfds = 0;
        if (stdout_pipe->first.valid())
            fds[nfds++] = pollfd{stdout_pipe->first.fd, POLLIN | POLLHUP | POLLERR, 0};
        if (stderr_pipe->first.valid())
            fds[nfds++] = pollfd{stderr_pipe->first.fd, POLLIN | POLLHUP | POLLERR, 0};

        if (nfds > 0) {
            const int poll_rc = ::poll(fds.data(), nfds, static_cast<int>(kPollInterval.count()));
            if (poll_rc > 0) {
                drain_nonblocking_fd(stdout_pipe->first, stdout_acc);
                drain_nonblocking_fd(stderr_pipe->first, stderr_acc);
            }
        } else if (!reaped) {
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
        }

        if (!reaped) {
            const pid_t status_pid = ::waitpid(child_pid, &wait_status, WNOHANG);
            if (status_pid == child_pid) {
                reaped = true;
                have_wait_status = true;
                drain_nonblocking_fd(stdout_pipe->first, stdout_acc);
                drain_nonblocking_fd(stderr_pipe->first, stderr_acc);
            } else if (status_pid < 0 && errno != EINTR) {
                reaped = true;
            }
        }
    }

    if (!reaped)
        terminate_process_group(child_pid, wait_status, reaped, have_wait_status);

    stdout_acc.flush();
    stderr_acc.flush();

    ExternalProcessResult result;
    result.timed_out = timed_out;
    result.cancelled = cancelled;
    result.stdout_truncated = stdout_acc.truncated;
    result.stderr_truncated = stderr_acc.truncated;
    result.stdout_text = std::move(stdout_acc.buffer);
    result.stderr_text = std::move(stderr_acc.buffer);
    if (!have_wait_status)
        result.exit_code = -1;
    else if (WIFEXITED(wait_status))
        result.exit_code = WEXITSTATUS(wait_status);
    else if (WIFSIGNALED(wait_status))
        result.exit_code = 128 + WTERMSIG(wait_status);
    else
        result.exit_code = -1;
    return result;
}

} // namespace axk::app::external_process_internal

#endif
