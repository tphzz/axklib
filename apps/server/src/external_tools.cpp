#include "axklib/server/external_tools.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "axklib/application/secure_random.hpp"
#include "axklib/utf8.hpp"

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

namespace axk::server {
namespace {

using Json = nlohmann::json;

app::Error store_error(std::string code, std::string message) { return {std::move(code), std::move(message)}; }

std::string component_key(const std::filesystem::path &component) {
    auto value = axk::text::path_to_utf8(component);
#if defined(_WIN32) || defined(__APPLE__)
    std::ranges::transform(value, value.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
#endif
    return value;
}

std::vector<std::string> path_components(const std::filesystem::path &path) {
    std::error_code ec;
    auto normalized = std::filesystem::weakly_canonical(path, ec);
    if (ec)
        normalized = path.lexically_normal();
    std::vector<std::string> parts;
    for (const auto &part : normalized)
        parts.push_back(component_key(part));
    return parts;
}

bool paths_overlap(const std::filesystem::path &left, const std::filesystem::path &right) {
    if (left.empty() || right.empty())
        return false;
    const auto a = path_components(left);
    const auto b = path_components(right);
    const auto is_prefix = [](const auto &prefix, const auto &full) {
        return prefix.size() <= full.size() && std::equal(prefix.begin(), prefix.end(), full.begin());
    };
    return is_prefix(a, b) || is_prefix(b, a);
}

bool can_write_directory(const std::filesystem::path &dir) {
    auto token = app::secure_random_hex(12U);
    if (!token)
        return false;
    const auto check_file = dir / (".axklib-staging-check-" + *token);
    {
        std::ofstream output{check_file, std::ios::binary | std::ios::trunc};
        if (!output)
            return false;
        output.put('\0');
        output.flush();
        output.close();
        if (!output) {
            std::error_code ignored;
            std::filesystem::remove(check_file, ignored);
            return false;
        }
    }
    std::error_code ec;
    return std::filesystem::remove(check_file, ec) && !ec;
}

app::Result<std::filesystem::path> validate_staging_directory(const std::filesystem::path &candidate,
                                                              std::span<const std::filesystem::path> protected_paths,
                                                              std::span<const std::filesystem::path> workspace_paths) {
    if (!candidate.is_absolute())
        return std::unexpected(store_error("invalid_external_tool_config", "Staging directory path must be absolute."));

    std::error_code ec;
    const auto sym = std::filesystem::symlink_status(candidate, ec);
    if (!ec && std::filesystem::exists(sym)) {
        if (std::filesystem::is_symlink(sym) || !std::filesystem::is_directory(sym)) {
            return std::unexpected(
                store_error("invalid_external_tool_config", "Staging path must be a regular directory."));
        }
        const auto canonical = std::filesystem::canonical(candidate, ec);
        if (ec) {
            return std::unexpected(
                store_error("invalid_external_tool_config", "Staging directory cannot be accessed."));
        }
        for (const auto &other : protected_paths) {
            if (paths_overlap(canonical, other)) {
                return std::unexpected(store_error("invalid_external_tool_config",
                                                   "Staging directory must not overlap protected server state."));
            }
        }
        for (const auto &ws : workspace_paths) {
            if (paths_overlap(canonical, ws)) {
                return std::unexpected(store_error("invalid_external_tool_config",
                                                   "Staging directory must not overlap a configured workspace."));
            }
        }
        if (!can_write_directory(canonical)) {
            return std::unexpected(store_error("invalid_external_tool_config", "Staging directory is not writable."));
        }
        return canonical;
    }

    // Walk up to the nearest existing ancestor to verify we can create the directory safely.
    // On platforms like macOS where /tmp or /var are system symlinks to /private/..., follow
    // an existing ancestor symlink to its canonical directory target before checking writability
    // and overlaps.
    std::filesystem::path ancestor = candidate.parent_path();
    while (!ancestor.empty() && ancestor != ancestor.root_path()) {
        std::error_code anc_ec;
        const auto anc_st = std::filesystem::status(ancestor, anc_ec);
        if (!anc_ec && std::filesystem::exists(anc_st)) {
            if (!std::filesystem::is_directory(anc_st)) {
                return std::unexpected(
                    store_error("invalid_external_tool_config", "Staging directory parent is not a directory."));
            }
            const auto canon_ancestor = std::filesystem::canonical(ancestor, anc_ec);
            if (anc_ec || !can_write_directory(canon_ancestor)) {
                return std::unexpected(
                    store_error("invalid_external_tool_config", "Staging directory parent is not writable."));
            }
            break;
        }
        ancestor = ancestor.parent_path();
    }
    const auto normalized = std::filesystem::weakly_canonical(candidate, ec);
    const auto resolved = ec ? candidate.lexically_normal() : normalized;
    for (const auto &other : protected_paths) {
        if (paths_overlap(resolved, other)) {
            return std::unexpected(store_error("invalid_external_tool_config",
                                               "Staging directory must not overlap protected server state."));
        }
    }
    for (const auto &ws : workspace_paths) {
        if (paths_overlap(resolved, ws)) {
            return std::unexpected(store_error("invalid_external_tool_config",
                                               "Staging directory must not overlap a configured workspace."));
        }
    }
    return resolved;
}

struct InspectionCacheKey {
    app::ConvertWithMossMode mode{app::ConvertWithMossMode::auto_detect};
    std::string configured_executable;
    std::string cli_override;
    std::string candidate_path;
    std::uint64_t file_size{};
    std::int64_t mtime_ns{};

    friend bool operator==(const InspectionCacheKey &, const InspectionCacheKey &) = default;
};

bool is_candidate_file(const std::filesystem::path &path) {
    std::error_code ec;
    const auto st = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(st))
        return false;
#if defined(_WIN32)
    return true;
#else
    return ::access(axk::text::path_to_utf8(path).c_str(), X_OK) == 0;
#endif
}

InspectionCacheKey compute_inspection_cache_key(const ConvertWithMossSettings &settings,
                                                const ExternalToolsOptions &options) {
    InspectionCacheKey key;
    key.mode = settings.mode;
    key.configured_executable = settings.executable_path ? axk::text::path_to_utf8(*settings.executable_path) : "";
    key.cli_override =
        options.cli_convert_with_moss_path ? axk::text::path_to_utf8(*options.cli_convert_with_moss_path) : "";

    std::optional<std::filesystem::path> candidate;
    if (options.cli_convert_with_moss_path && !options.cli_convert_with_moss_path->empty()) {
        candidate = app::normalize_convert_with_moss_executable_path(*options.cli_convert_with_moss_path);
    } else if (settings.mode == app::ConvertWithMossMode::custom) {
        if (settings.executable_path && !settings.executable_path->empty())
            candidate = app::normalize_convert_with_moss_executable_path(*settings.executable_path);
    } else if (settings.mode == app::ConvertWithMossMode::auto_detect) {
        for (const auto &path : app::candidate_convert_with_moss_paths()) {
            if (is_candidate_file(path)) {
                candidate = path;
                break;
            }
        }
    }

    if (candidate) {
        std::error_code ec;
        const auto canonical = std::filesystem::weakly_canonical(*candidate, ec);
        const auto &resolved = ec ? *candidate : canonical;
        key.candidate_path = axk::text::path_to_utf8(resolved);
        const auto sz = std::filesystem::file_size(resolved, ec);
        if (!ec)
            key.file_size = sz;
        const auto mtime = std::filesystem::last_write_time(resolved, ec);
        if (!ec)
            key.mtime_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(mtime.time_since_epoch()).count();
    }
    return key;
}

Json serialize_store(std::uint64_t revision, const ConvertWithMossSettings &settings) {
    return {
        {"schemaVersion", 1U},
        {"revision", revision},
        {"convertWithMoss",
         {{"mode", app::convert_with_moss_mode_name(settings.mode)},
          {"executablePath",
           settings.executable_path ? Json(axk::text::path_to_utf8(*settings.executable_path)) : Json(nullptr)},
          {"stagingDirectory",
           settings.staging_directory ? Json(axk::text::path_to_utf8(*settings.staging_directory)) : Json(nullptr)}}}};
}

app::Result<void> write_exclusive_file(const std::filesystem::path &path, std::string_view contents) {
#if defined(_WIN32)
    const auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return std::unexpected(
            store_error("external_tools_write_failed", "External tools staging file cannot be created."));
    auto remaining = std::as_bytes(std::span{contents});
    bool ok = true;
    while (!remaining.empty()) {
        const auto count =
            static_cast<DWORD>(std::min<std::size_t>(remaining.size(), std::numeric_limits<DWORD>::max()));
        DWORD written{};
        if (WriteFile(handle, remaining.data(), count, &written, nullptr) == 0 || written == 0U) {
            ok = false;
            break;
        }
        remaining = remaining.subspan(static_cast<std::size_t>(written));
    }
    if (ok)
        ok = FlushFileBuffers(handle) != 0;
    const bool closed = CloseHandle(handle) != 0;
    if (!ok || !closed)
        return std::unexpected(store_error("external_tools_write_failed", "External tools write did not complete."));
#else
    const auto fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
    if (fd < 0)
        return std::unexpected(
            store_error("external_tools_write_failed", "External tools staging file cannot be created."));
    auto remaining = std::as_bytes(std::span{contents});
    bool ok = true;
    while (!remaining.empty()) {
        const auto written = ::write(fd, remaining.data(), remaining.size());
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0) {
            ok = false;
            break;
        }
        remaining = remaining.subspan(static_cast<std::size_t>(written));
    }
    if (ok)
        ok = ::fsync(fd) == 0;
    const bool closed = ::close(fd) == 0;
    if (!ok || !closed)
        return std::unexpected(store_error("external_tools_write_failed", "External tools write did not complete."));
#endif
    return {};
}

app::Result<void> publish_store(const std::filesystem::path &path, std::uint64_t revision,
                                const ConvertWithMossSettings &settings) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec)
        return std::unexpected(
            store_error("external_tools_write_failed", "External tools store directory cannot be created."));
    auto token = app::secure_random_hex(16U);
    if (!token)
        return std::unexpected(token.error());
    const auto temp_name = axk::text::path_from_utf8(axk::text::path_to_utf8(path.filename()) + "." + *token + ".tmp");
    if (!temp_name)
        return std::unexpected(store_error("external_tools_write_failed", "External tools store path is invalid."));
    const auto temporary = path.parent_path() / *temp_name;
    const auto contents = serialize_store(revision, settings).dump(2) + '\n';
    if (auto written = write_exclusive_file(temporary, contents); !written) {
        std::filesystem::remove(temporary, ec);
        return std::unexpected(written.error());
    }
#if defined(_WIN32)
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temporary, ec);
        return std::unexpected(
            store_error("external_tools_write_failed", "External tools store cannot be replaced atomically."));
    }
#else
    std::filesystem::rename(temporary, path, ec);
    if (ec) {
        std::filesystem::remove(temporary, ec);
        return std::unexpected(
            store_error("external_tools_write_failed", "External tools store cannot be replaced atomically."));
    }
    const auto parent = ::open(path.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (parent >= 0) {
        const auto synced = ::fsync(parent);
        const auto closed = ::close(parent);
        if (synced != 0 || closed != 0)
            return std::unexpected(
                store_error("external_tools_write_failed", "External tools directory synchronization failed."));
    }
#endif
    return {};
}

} // namespace

struct ExternalToolsStore::State {
    std::mutex mutex;
    ExternalToolsOptions options;
    std::uint64_t revision{};
    ConvertWithMossSettings settings;
    std::optional<std::string> configuration_issue;
    std::optional<InspectionCacheKey> cached_key;
    std::optional<app::ConvertWithMossInspectionResult> cached_inspection;

    explicit State(ExternalToolsOptions opts) : options(std::move(opts)) {}

    [[nodiscard]] std::filesystem::path effective_staging_locked() const {
        if (options.cli_convert_with_moss_staging && !options.cli_convert_with_moss_staging->empty())
            return *options.cli_convert_with_moss_staging;
        if (settings.staging_directory && !settings.staging_directory->empty())
            return *settings.staging_directory;
        return options.default_staging_directory;
    }
};

app::Result<ExternalToolsStore> ExternalToolsStore::open(ExternalToolsOptions options) {
    if (options.store_path.empty() || !options.store_path.is_absolute()) {
        return std::unexpected(
            store_error("external_tools_store_invalid", "External tools store path must be absolute."));
    }
    if (options.default_staging_directory.empty() || !options.default_staging_directory.is_absolute()) {
        return std::unexpected(
            store_error("external_tools_store_invalid", "Default staging directory path must be absolute."));
    }
    for (auto &p : options.protected_paths) {
        std::error_code ec;
        const auto canon = std::filesystem::weakly_canonical(p, ec);
        if (!ec)
            p = canon;
    }

    if (options.cli_convert_with_moss_staging && !options.cli_convert_with_moss_staging->empty()) {
        std::vector<std::filesystem::path> non_self_protected;
        std::error_code cli_ec;
        const auto canon_cli = std::filesystem::weakly_canonical(*options.cli_convert_with_moss_staging, cli_ec);
        const auto resolved_cli = cli_ec ? options.cli_convert_with_moss_staging->lexically_normal() : canon_cli;
        for (const auto &p : options.protected_paths) {
            if (p != resolved_cli)
                non_self_protected.push_back(p);
        }
        auto validated_cli = validate_staging_directory(*options.cli_convert_with_moss_staging, non_self_protected, {});
        if (!validated_cli)
            return std::unexpected(validated_cli.error());
        options.cli_convert_with_moss_staging = std::move(*validated_cli);
    }

    auto state = std::make_shared<State>(std::move(options));
    std::error_code exists_ec;
    if (!std::filesystem::exists(state->options.store_path, exists_ec))
        return ExternalToolsStore{std::move(state)};

    std::ifstream input{state->options.store_path, std::ios::binary};
    try {
        const Json doc = Json::parse(input);
        if (!doc.is_object() || doc.at("schemaVersion") != 1U || !doc.at("revision").is_number_unsigned() ||
            !doc.at("convertWithMoss").is_object()) {
            throw Json::type_error::create(302, "invalid external tools schema", &doc);
        }
        state->revision = doc.at("revision").get<std::uint64_t>();
        const auto &cwm = doc.at("convertWithMoss");
        const auto mode = app::parse_convert_with_moss_mode(cwm.at("mode").get<std::string>());
        if (!mode)
            throw Json::type_error::create(302, "invalid mode", &cwm);
        ConvertWithMossSettings parsed;
        parsed.mode = *mode;
        if (cwm.contains("executablePath") && !cwm.at("executablePath").is_null()) {
            auto path = axk::text::path_from_utf8(cwm.at("executablePath").get<std::string>());
            if (!path || !path->is_absolute())
                throw Json::type_error::create(302, "invalid executablePath", &cwm);
            parsed.executable_path = std::move(*path);
        }
        if (cwm.contains("stagingDirectory") && !cwm.at("stagingDirectory").is_null()) {
            auto path = axk::text::path_from_utf8(cwm.at("stagingDirectory").get<std::string>());
            if (!path || !path->is_absolute())
                throw Json::type_error::create(302, "invalid stagingDirectory", &cwm);
            auto validated = validate_staging_directory(*path, state->options.protected_paths, {});
            if (!validated) {
                state->configuration_issue =
                    "Configured ConvertWithMoss staging directory is unsafe or unavailable; default staging is active.";
            } else {
                parsed.staging_directory = std::move(*validated);
            }
        }
        state->settings = std::move(parsed);
    } catch (const std::exception &) {
        state->configuration_issue =
            "External tools configuration file is unreadable or malformed; defaults are active until updated.";
    }
    return ExternalToolsStore{std::move(state)};
}

const std::filesystem::path &ExternalToolsStore::path() const noexcept { return state_->options.store_path; }

std::filesystem::path ExternalToolsStore::effective_staging_directory() const {
    const std::lock_guard lock{state_->mutex};
    return state_->effective_staging_locked();
}

ConvertWithMossSnapshot ExternalToolsStore::snapshot(bool force_refresh, const axk::CancellationToken &cancellation) {
    ConvertWithMossSettings settings;
    ExternalToolsOptions options;
    std::uint64_t revision{};
    std::optional<std::string> issue;
    std::filesystem::path effective_staging;
    InspectionCacheKey cache_key;

    {
        const std::lock_guard lock{state_->mutex};
        settings = state_->settings;
        options = state_->options;
        revision = state_->revision;
        issue = state_->configuration_issue;
        effective_staging = state_->effective_staging_locked();
        cache_key = compute_inspection_cache_key(settings, options);
        if (!force_refresh && state_->cached_key && state_->cached_inspection && *state_->cached_key == cache_key) {
            return ConvertWithMossSnapshot{
                .revision = revision,
                .mode = settings.mode,
                .configured_executable_path = settings.executable_path,
                .configured_staging_directory = settings.staging_directory,
                .effective_staging_directory = std::move(effective_staging),
                .cli_override_active =
                    options.cli_convert_with_moss_path.has_value() && !options.cli_convert_with_moss_path->empty(),
                .staging_overridden_by_cli = options.cli_convert_with_moss_staging.has_value() &&
                                             !options.cli_convert_with_moss_staging->empty(),
                .configuration_issue = std::move(issue),
                .inspection = *state_->cached_inspection,
            };
        }
    }

    app::ConvertWithMossResolutionInput res_input;
    res_input.mode = settings.mode;
    res_input.configured_executable = settings.executable_path;
    res_input.cli_override_executable = options.cli_convert_with_moss_path;
    res_input.inspection_scratch_root = effective_staging;
    auto inspection = app::inspect_convert_with_moss(res_input, cancellation);

    if (!cancellation.is_cancelled() && inspection.status != app::ConvertWithMossStatus::error) {
        const std::lock_guard lock{state_->mutex};
        if (state_->revision == revision) {
            state_->cached_key = std::move(cache_key);
            state_->cached_inspection = inspection;
        }
    }

    return ConvertWithMossSnapshot{
        .revision = revision,
        .mode = settings.mode,
        .configured_executable_path = settings.executable_path,
        .configured_staging_directory = settings.staging_directory,
        .effective_staging_directory = std::move(effective_staging),
        .cli_override_active =
            options.cli_convert_with_moss_path.has_value() && !options.cli_convert_with_moss_path->empty(),
        .staging_overridden_by_cli =
            options.cli_convert_with_moss_staging.has_value() && !options.cli_convert_with_moss_staging->empty(),
        .configuration_issue = std::move(issue),
        .inspection = std::move(inspection),
    };
}

app::Result<ConvertWithMossSnapshot> ExternalToolsStore::update(ConvertWithMossSettings settings,
                                                                std::uint64_t expected_revision,
                                                                std::span<const std::filesystem::path> workspace_paths,
                                                                const axk::CancellationToken &cancellation) {
    if (settings.executable_path && settings.executable_path->empty())
        settings.executable_path.reset();
    if (settings.staging_directory && settings.staging_directory->empty())
        settings.staging_directory.reset();

    if (settings.mode == app::ConvertWithMossMode::custom && !settings.executable_path) {
        return std::unexpected(
            store_error("invalid_external_tool_config", "Custom mode requires an absolute executable path."));
    }
    if (settings.executable_path && !settings.executable_path->is_absolute()) {
        return std::unexpected(
            store_error("invalid_external_tool_config", "ConvertWithMoss executable path must be absolute."));
    }

    {
        const std::lock_guard lock{state_->mutex};
        if (expected_revision != state_->revision) {
            return std::unexpected(
                store_error("external_tools_revision_conflict", "External tools configuration changed."));
        }
        if (settings.staging_directory) {
            auto validated = validate_staging_directory(*settings.staging_directory, state_->options.protected_paths,
                                                        workspace_paths);
            if (!validated)
                return std::unexpected(validated.error());
            settings.staging_directory = std::move(*validated);
        }

        if (state_->configuration_issue) {
            std::error_code ec;
            if (std::filesystem::exists(state_->options.store_path, ec)) {
                const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count();
                const auto archived_name =
                    axk::text::path_from_utf8(axk::text::path_to_utf8(state_->options.store_path.filename()) +
                                              ".corrupt-" + std::to_string(stamp));
                if (archived_name) {
                    const auto archived = state_->options.store_path.parent_path() / *archived_name;
                    std::filesystem::rename(state_->options.store_path, archived, ec);
                }
            }
        }

        const std::uint64_t next_revision = state_->revision + 1U;
        if (auto written = publish_store(state_->options.store_path, next_revision, settings); !written)
            return std::unexpected(written.error());

        state_->settings = std::move(settings);
        state_->revision = next_revision;
        state_->configuration_issue.reset();
        state_->cached_key.reset();
        state_->cached_inspection.reset();
    }

    return snapshot(true, cancellation);
}

app::Result<app::ConvertWithMossRuntimeConfig>
ExternalToolsStore::runtime_config(bool allow_local_host_paths, const axk::CancellationToken &cancellation) {
    auto snap = snapshot(false, cancellation);
    return app::ConvertWithMossRuntimeConfig{
        .inspection = std::move(snap.inspection),
        .staging_directory = std::move(snap.effective_staging_directory),
        .allow_local_host_paths = allow_local_host_paths,
    };
}

} // namespace axk::server
