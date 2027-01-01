#include "axklib/server/workspaces.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "axklib/application/secure_random.hpp"
#include "axklib/utf8.hpp"
#include "environment.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using Json = nlohmann::json;

axk::app::Error workspace_error(std::string code, std::string message) { return {std::move(code), std::move(message)}; }

std::string path_component_key(const std::filesystem::path &component) {
    auto result = axk::text::path_to_utf8(component);
#if defined(_WIN32) || defined(__APPLE__)
    std::ranges::transform(result, result.begin(), [](char value) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(value)));
    });
#endif
    return result;
}

std::vector<std::string> workspace_path_components(const std::filesystem::path &path) {
    std::error_code error;
    auto normalized = std::filesystem::weakly_canonical(path, error);
    if (error)
        normalized = path.lexically_normal();
    std::vector<std::string> result;
    for (const auto &component : normalized)
        result.push_back(path_component_key(component));
    return result;
}

bool workspace_paths_overlap(const std::filesystem::path &left, const std::filesystem::path &right) {
    const auto left_components = workspace_path_components(left);
    const auto right_components = workspace_path_components(right);
    const auto is_prefix = [](const auto &prefix, const auto &value) {
        return prefix.size() <= value.size() && std::equal(prefix.begin(), prefix.end(), value.begin());
    };
    return is_prefix(left_components, right_components) || is_prefix(right_components, left_components);
}

axk::app::Result<void>
validate_non_overlapping_workspaces(const std::vector<axk::server::WorkspaceDefinition> &definitions,
                                    std::span<const std::filesystem::path> protected_paths) {
    for (const auto &definition : definitions) {
        if (std::ranges::any_of(protected_paths, [&definition](const auto &protected_path) {
                return workspace_paths_overlap(definition.path, protected_path);
            })) {
            return std::unexpected(workspace_error("workspace_protected_path",
                                                   "workspace directories must not overlap protected server state"));
        }
    }
    for (std::size_t left = 0U; left < definitions.size(); ++left) {
        for (std::size_t right = left + 1U; right < definitions.size(); ++right) {
            if (workspace_paths_overlap(definitions[left].path, definitions[right].path)) {
                return std::unexpected(
                    workspace_error("workspace_path_overlap", "workspace directories must not overlap"));
            }
        }
    }
    return {};
}

bool can_write(const std::filesystem::path &path) {
    auto suffix = axk::app::secure_random_hex(16U);
    if (!suffix)
        return false;
    const auto check_path = path / (".axkdeck-write-check-" + *suffix);
    {
        std::ofstream output{check_path, std::ios::binary | std::ios::trunc};
        if (!output)
            return false;
        output.put('\0');
        output.flush();
        output.close();
        if (!output) {
            std::error_code cleanup_error;
            std::filesystem::remove(check_path, cleanup_error);
            return false;
        }
    }
    std::error_code error;
    return std::filesystem::remove(check_path, error) && !error;
}

axk::server::WorkspaceInfo inspect(const axk::server::WorkspaceDefinition &definition) {
    axk::server::WorkspaceInfo result{.definition = definition,
                                      .status = axk::server::WorkspaceStatus::missing,
                                      .effective_writable = false,
                                      .issue = std::nullopt};
    std::error_code error;
    const auto status = std::filesystem::symlink_status(definition.path, error);
    if (error == std::errc::no_such_file_or_directory || !std::filesystem::exists(status)) {
        result.status = axk::server::WorkspaceStatus::missing;
        result.issue = "workspace directory does not exist";
        return result;
    }
    if (error) {
        result.status = axk::server::WorkspaceStatus::permission_denied;
        result.issue = "workspace path cannot be inspected";
        return result;
    }
    if (std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status)) {
        result.status = axk::server::WorkspaceStatus::not_directory;
        result.issue = "workspace path is not a directory";
        return result;
    }
    const auto canonical = std::filesystem::canonical(definition.path, error);
    if (error) {
        result.status = axk::server::WorkspaceStatus::permission_denied;
        result.issue = "workspace directory is inaccessible";
        return result;
    }
    result.definition.path = canonical;
    result.effective_writable = definition.writable && can_write(canonical);
    result.status = result.effective_writable || !definition.writable ? axk::server::WorkspaceStatus::available
                                                                      : axk::server::WorkspaceStatus::read_only;
    if (result.status == axk::server::WorkspaceStatus::read_only)
        result.issue = "workspace was requested as writable but is currently read-only";
    return result;
}

Json serialize(std::uint64_t revision, const std::vector<axk::server::WorkspaceDefinition> &workspaces) {
    Json values = Json::array();
    for (const auto &workspace : workspaces) {
        values.push_back({{"id", workspace.id},
                          {"displayName", workspace.display_name},
                          {"path", axk::text::path_to_utf8(workspace.path)},
                          {"writable", workspace.writable}});
    }
    return {{"schemaVersion", 1U}, {"revision", revision}, {"workspaces", std::move(values)}};
}

axk::app::Result<void> write_exclusive_file(const std::filesystem::path &path, std::string_view contents) {
#if defined(_WIN32)
    const auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        return std::unexpected(workspace_error(error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS
                                                   ? "workspace_store_staging_collision"
                                                   : "workspace_store_write_failed",
                                               "workspace store staging file cannot be created"));
    }
    auto remaining = std::as_bytes(std::span{contents});
    bool written_successfully = true;
    while (!remaining.empty()) {
        const auto count =
            static_cast<DWORD>(std::min<std::size_t>(remaining.size(), std::numeric_limits<DWORD>::max()));
        DWORD written{};
        if (WriteFile(handle, remaining.data(), count, &written, nullptr) == 0 || written == 0U) {
            written_successfully = false;
            break;
        }
        remaining = remaining.subspan(static_cast<std::size_t>(written));
    }
    if (written_successfully)
        written_successfully = FlushFileBuffers(handle) != 0;
    const auto closed = CloseHandle(handle) != 0;
    if (!written_successfully || !closed)
        return std::unexpected(
            workspace_error("workspace_store_write_failed", "workspace store write did not complete"));
#else
    const auto descriptor =
        ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
    if (descriptor < 0) {
        return std::unexpected(
            workspace_error(errno == EEXIST ? "workspace_store_staging_collision" : "workspace_store_write_failed",
                            "workspace store staging file cannot be created"));
    }
    auto remaining = std::as_bytes(std::span{contents});
    bool written_successfully = true;
    while (!remaining.empty()) {
        const auto written = ::write(descriptor, remaining.data(), remaining.size());
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0) {
            written_successfully = false;
            break;
        }
        remaining = remaining.subspan(static_cast<std::size_t>(written));
    }
    if (written_successfully)
        written_successfully = ::fsync(descriptor) == 0;
    const auto closed = ::close(descriptor) == 0;
    if (!written_successfully || !closed)
        return std::unexpected(
            workspace_error("workspace_store_write_failed", "workspace store write did not complete"));
#endif
    return {};
}

axk::app::Result<void> publish(const std::filesystem::path &path, std::uint64_t revision,
                               const std::vector<axk::server::WorkspaceDefinition> &workspaces) {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error)
        return std::unexpected(
            workspace_error("workspace_store_write_failed", "workspace store directory cannot be created"));
    auto identifier = axk::app::secure_random_hex(16U);
    if (!identifier)
        return std::unexpected(identifier.error());
    const auto temporary = path.parent_path() / (path.filename().string() + "." + *identifier + ".tmp");
    const auto contents = serialize(revision, workspaces).dump(2) + '\n';
    if (auto written = write_exclusive_file(temporary, contents); !written) {
        std::filesystem::remove(temporary, error);
        return std::unexpected(written.error());
    }
#if defined(_WIN32)
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temporary, error);
        return std::unexpected(
            workspace_error("workspace_store_write_failed", "workspace store cannot be replaced atomically"));
    }
#else
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return std::unexpected(
            workspace_error("workspace_store_write_failed", "workspace store cannot be replaced atomically"));
    }
    const auto parent = ::open(path.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (parent < 0)
        return std::unexpected(
            workspace_error("workspace_store_write_failed", "workspace store directory cannot be synchronized"));
    const auto synchronized = ::fsync(parent);
    const auto closed = ::close(parent);
    if (synchronized != 0 || closed != 0)
        return std::unexpected(
            workspace_error("workspace_store_write_failed", "workspace store directory cannot be synchronized"));
#endif
    return {};
}

} // namespace

struct axk::server::WorkspaceStore::State {
    std::mutex mutex;
    std::filesystem::path path;
    app::Sandbox sandbox;
    std::vector<std::filesystem::path> protected_paths;
    std::optional<std::filesystem::path> dynamic_protected_path;
    std::uint64_t revision{};
    std::vector<WorkspaceDefinition> definitions;
    std::optional<std::string> configuration_issue;

    explicit State(std::filesystem::path value, app::Sandbox sandbox_value,
                   std::vector<std::filesystem::path> protected_values)
        : path(std::move(value)), sandbox(std::move(sandbox_value)), protected_paths(std::move(protected_values)) {}

    [[nodiscard]] std::vector<std::filesystem::path> all_protected_paths_locked() const {
        auto combined = protected_paths;
        if (dynamic_protected_path && !dynamic_protected_path->empty())
            combined.push_back(*dynamic_protected_path);
        return combined;
    }
};

std::string_view axk::server::workspace_status_name(WorkspaceStatus status) noexcept {
    switch (status) {
    case WorkspaceStatus::available:
        return "AVAILABLE";
    case WorkspaceStatus::read_only:
        return "READ_ONLY";
    case WorkspaceStatus::missing:
        return "MISSING";
    case WorkspaceStatus::not_directory:
        return "NOT_DIRECTORY";
    case WorkspaceStatus::permission_denied:
        return "PERMISSION_DENIED";
    }
    return "PERMISSION_DENIED";
}

std::string_view axk::server::workspace_configuration_state_name(WorkspaceConfigurationState state) noexcept {
    switch (state) {
    case WorkspaceConfigurationState::ready:
        return "READY";
    case WorkspaceConfigurationState::no_available_workspace:
        return "NO_AVAILABLE_WORKSPACE";
    case WorkspaceConfigurationState::configuration_error:
        return "CONFIGURATION_ERROR";
    }
    return "CONFIGURATION_ERROR";
}

axk::app::Result<std::filesystem::path> axk::server::WorkspaceStore::default_path() {
#if defined(_WIN32)
    const auto base = detail::environment_variable("APPDATA");
    if (!base || base->empty())
        return std::unexpected(workspace_error("workspace_store_unavailable", "APPDATA is not available"));
    return std::filesystem::path{*base} / "tphzz" / "axklib-server" / "workspaces.json";
#elif defined(__APPLE__)
    const auto home = detail::environment_variable("HOME");
    if (!home || home->empty())
        return std::unexpected(workspace_error("workspace_store_unavailable", "HOME is not available"));
    return std::filesystem::path{*home} / "Library" / "Application Support" / "tphzz" / "axklib-server" /
           "workspaces.json";
#else
    if (const auto base = detail::environment_variable("XDG_CONFIG_HOME"); base && !base->empty()) {
        const auto config = std::filesystem::path{*base};
        if (config.is_absolute())
            return config / "tphzz" / "axklib-server" / "workspaces.json";
    }
    const auto home = detail::environment_variable("HOME");
    if (!home || home->empty())
        return std::unexpected(workspace_error("workspace_store_unavailable", "HOME is not available"));
    return std::filesystem::path{*home} / ".config" / "tphzz" / "axklib-server" / "workspaces.json";
#endif
}

axk::app::Result<axk::server::WorkspaceStore>
axk::server::WorkspaceStore::open(std::filesystem::path path, std::vector<std::filesystem::path> protected_paths) {
    if (path.empty()) {
        auto resolved = default_path();
        if (!resolved)
            return std::unexpected(resolved.error());
        path = std::move(*resolved);
    }
    if (!path.is_absolute())
        return std::unexpected(workspace_error("workspace_store_invalid", "workspace store path must be absolute"));
    for (auto &protected_path : protected_paths) {
        std::error_code error;
        protected_path = std::filesystem::weakly_canonical(protected_path, error);
        if (error) {
            return std::unexpected(
                workspace_error("workspace_store_invalid", "protected server path cannot be canonicalized"));
        }
    }
    auto sandbox = app::Sandbox::create({}, protected_paths);
    if (!sandbox)
        return std::unexpected(sandbox.error());
    auto state = std::make_shared<State>(std::move(path), std::move(*sandbox), std::move(protected_paths));
    std::error_code error;
    if (!std::filesystem::exists(state->path, error))
        return WorkspaceStore{std::move(state)};
    std::ifstream input{state->path, std::ios::binary};
    Json document;
    try {
        document = Json::parse(input);
        if (!document.is_object() || document.size() != 3U || document.at("schemaVersion") != 1U ||
            !document.at("revision").is_number_unsigned() || !document.at("workspaces").is_array()) {
            throw Json::type_error::create(302, "invalid workspace store", &document);
        }
        state->revision = document.at("revision").get<std::uint64_t>();
        std::set<std::string> identifiers;
        for (const auto &value : document.at("workspaces")) {
            if (!value.is_object() || value.size() != 4U)
                throw Json::type_error::create(302, "invalid workspace", &value);
            auto workspace_path = text::path_from_utf8(value.at("path").get<std::string>());
            if (!workspace_path)
                throw Json::type_error::create(302, "invalid workspace path", &value);
            WorkspaceDefinition definition{.id = value.at("id").get<std::string>(),
                                           .display_name = value.at("displayName").get<std::string>(),
                                           .path = std::move(*workspace_path),
                                           .writable = value.at("writable").get<bool>()};
            if (definition.id.empty() || definition.display_name.empty() || !definition.path.is_absolute() ||
                !identifiers.insert(definition.id).second) {
                throw Json::type_error::create(302, "invalid workspace fields", &value);
            }
            state->definitions.push_back(std::move(definition));
        }
        if (auto validated = validate_non_overlapping_workspaces(state->definitions, state->protected_paths);
            !validated)
            state->configuration_issue = validated.error().message;
    } catch (const std::exception &) {
        state->configuration_issue = "workspace store is unreadable or has an unsupported schema";
    }
    WorkspaceStore result{std::move(state)};
    static_cast<void>(result.snapshot());
    return result;
}

const std::filesystem::path &axk::server::WorkspaceStore::path() const noexcept { return state_->path; }

axk::app::Sandbox axk::server::WorkspaceStore::sandbox() const { return state_->sandbox; }

axk::server::WorkspaceSnapshot axk::server::WorkspaceStore::snapshot() {
    const std::lock_guard lock{state_->mutex};
    WorkspaceSnapshot result{.revision = state_->revision,
                             .state = WorkspaceConfigurationState::no_available_workspace,
                             .workspaces = {},
                             .configuration_issue = state_->configuration_issue};
    if (state_->configuration_issue) {
        result.state = WorkspaceConfigurationState::configuration_error;
        static_cast<void>(state_->sandbox.replace_roots({}));
        return result;
    }
    std::vector<app::RootDefinition> active;
    for (const auto &definition : state_->definitions) {
        auto info = inspect(definition);
        if (info.status == WorkspaceStatus::available || info.status == WorkspaceStatus::read_only) {
            active.push_back({.id = info.definition.id,
                              .display_name = info.definition.display_name,
                              .path = info.definition.path,
                              .writable = info.effective_writable});
        }
        result.workspaces.push_back(std::move(info));
    }
    if (auto replaced = state_->sandbox.replace_roots(std::move(active)); !replaced) {
        result.state = WorkspaceConfigurationState::configuration_error;
        result.configuration_issue = replaced.error().message;
        return result;
    }
    result.state =
        result.workspaces.empty() || std::ranges::none_of(result.workspaces,
                                                          [](const WorkspaceInfo &info) {
                                                              return info.status == WorkspaceStatus::available ||
                                                                     info.status == WorkspaceStatus::read_only;
                                                          })
            ? WorkspaceConfigurationState::no_available_workspace
            : WorkspaceConfigurationState::ready;
    return result;
}

axk::app::Result<axk::server::WorkspaceInfo> axk::server::WorkspaceStore::add(std::string display_name,
                                                                              std::filesystem::path path, bool writable,
                                                                              std::uint64_t expected_revision) {
    const std::lock_guard lock{state_->mutex};
    if (state_->configuration_issue)
        return std::unexpected(
            workspace_error("workspace_store_recovery_required", "workspace store must be reset explicitly"));
    if (expected_revision != state_->revision)
        return std::unexpected(workspace_error("workspace_revision_conflict", "workspace configuration changed"));
    if (display_name.empty() || !path.is_absolute())
        return std::unexpected(workspace_error("invalid_workspace", "workspace name and absolute path are required"));
    auto id = app::secure_random_hex(8U);
    if (!id)
        return std::unexpected(id.error());
    WorkspaceDefinition definition{.id = "workspace-" + *id,
                                   .display_name = std::move(display_name),
                                   .path = std::move(path),
                                   .writable = writable};
    const auto all_protected = state_->all_protected_paths_locked();
    if (auto protected_path = validate_non_overlapping_workspaces({definition}, all_protected); !protected_path) {
        return std::unexpected(protected_path.error());
    }
    const auto info = inspect(definition);
    if (info.status != WorkspaceStatus::available && info.status != WorkspaceStatus::read_only)
        return std::unexpected(workspace_error("invalid_workspace", info.issue.value_or("workspace is unavailable")));
    auto updated = state_->definitions;
    updated.push_back(info.definition);
    if (auto validated = validate_non_overlapping_workspaces(updated, all_protected); !validated)
        return std::unexpected(validated.error());
    if (auto written = publish(state_->path, state_->revision + 1U, updated); !written)
        return std::unexpected(written.error());
    state_->definitions = std::move(updated);
    ++state_->revision;
    return info;
}

axk::app::Result<axk::server::WorkspaceInfo>
axk::server::WorkspaceStore::update(std::string_view id, std::optional<std::string> display_name,
                                    std::optional<std::filesystem::path> path, std::optional<bool> writable,
                                    std::uint64_t expected_revision) {
    const std::lock_guard lock{state_->mutex};
    if (state_->configuration_issue)
        return std::unexpected(
            workspace_error("workspace_store_recovery_required", "workspace store must be reset explicitly"));
    if (expected_revision != state_->revision)
        return std::unexpected(workspace_error("workspace_revision_conflict", "workspace configuration changed"));
    auto updated = state_->definitions;
    const auto found = std::ranges::find(updated, id, &WorkspaceDefinition::id);
    if (found == updated.end())
        return std::unexpected(workspace_error("workspace_not_found", "workspace does not exist"));
    if (display_name)
        found->display_name = std::move(*display_name);
    if (path)
        found->path = std::move(*path);
    if (writable)
        found->writable = *writable;
    if (found->display_name.empty() || !found->path.is_absolute())
        return std::unexpected(workspace_error("invalid_workspace", "workspace name and absolute path are required"));
    const auto all_protected = state_->all_protected_paths_locked();
    if (auto protected_path = validate_non_overlapping_workspaces({*found}, all_protected); !protected_path) {
        return std::unexpected(protected_path.error());
    }
    const auto info = inspect(*found);
    *found = info.definition;
    if (auto validated = validate_non_overlapping_workspaces(updated, all_protected); !validated)
        return std::unexpected(validated.error());
    if (auto written = publish(state_->path, state_->revision + 1U, updated); !written)
        return std::unexpected(written.error());
    state_->definitions = std::move(updated);
    ++state_->revision;
    return info;
}

axk::app::Result<void> axk::server::WorkspaceStore::remove(std::string_view id, std::uint64_t expected_revision) {
    const std::lock_guard lock{state_->mutex};
    if (state_->configuration_issue)
        return std::unexpected(
            workspace_error("workspace_store_recovery_required", "workspace store must be reset explicitly"));
    if (expected_revision != state_->revision)
        return std::unexpected(workspace_error("workspace_revision_conflict", "workspace configuration changed"));
    auto updated = state_->definitions;
    const auto found = std::ranges::find(updated, id, &WorkspaceDefinition::id);
    if (found == updated.end())
        return std::unexpected(workspace_error("workspace_not_found", "workspace does not exist"));
    updated.erase(found);
    if (auto written = publish(state_->path, state_->revision + 1U, updated); !written)
        return std::unexpected(written.error());
    state_->definitions = std::move(updated);
    ++state_->revision;
    return {};
}

axk::app::Result<std::optional<std::filesystem::path>> axk::server::WorkspaceStore::archive_and_reset() {
    const std::lock_guard lock{state_->mutex};
    if (!state_->configuration_issue) {
        return std::unexpected(workspace_error("workspace_store_not_corrupt",
                                               "workspace store recovery is available only for an unreadable store"));
    }
    std::optional<std::filesystem::path> archived;
    std::error_code error;
    if (std::filesystem::exists(state_->path, error)) {
        const auto stamp =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        archived =
            state_->path.parent_path() / (state_->path.filename().string() + ".corrupt-" + std::to_string(stamp));
        std::filesystem::rename(state_->path, *archived, error);
        if (error)
            return std::unexpected(
                workspace_error("workspace_store_recovery_failed", "workspace store cannot be archived"));
    }
    if (auto written = publish(state_->path, 0U, {}); !written)
        return std::unexpected(written.error());
    state_->revision = 0U;
    state_->definitions.clear();
    state_->configuration_issue.reset();
    static_cast<void>(state_->sandbox.replace_roots({}));
    return archived;
}

void axk::server::WorkspaceStore::set_dynamic_protected_path(std::optional<std::filesystem::path> path) {
    const std::lock_guard lock{state_->mutex};
    if (!path || path->empty()) {
        state_->dynamic_protected_path.reset();
        return;
    }
    std::error_code ec;
    const auto normalized = std::filesystem::weakly_canonical(*path, ec);
    state_->dynamic_protected_path = ec ? path->lexically_normal() : normalized;
}
