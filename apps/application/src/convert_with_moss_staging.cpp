#include "axklib/application/convert_with_moss_service.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "axklib/application/external_process.hpp"
#include "axklib/application/secure_random.hpp"
#include "axklib/media.hpp"
#include "axklib/package.hpp"
#include "axklib/utf8.hpp"
#include "convert_with_moss_operations_internal.hpp"
#include "jobs_support.hpp"
#include "operation_registry_convert_with_moss.hpp"
#include "private_storage.hpp"

namespace axk::app {

const std::array<OperationDescriptor, 2U> &convert_with_moss_descriptors() {
    static const std::array<OperationDescriptor, 2U> descriptors{{
        OperationDescriptor{"convert_with_moss.import",
                            {},
                            HttpMethod::post,
                            "/api/v1/convert-with-moss/imports",
                            ExecutionMode::job,
                            {},
                            "ConvertWithMossImportRequest",
                            "ConvertWithMossImportResult",
                            OperationClass::read,
                            false,
                            false},
        OperationDescriptor{"images.convert_with_moss_export",
                            {},
                            HttpMethod::post,
                            "/api/v1/image-session-convert-with-moss-exports",
                            ExecutionMode::job,
                            {},
                            "ConvertWithMossExportRequest",
                            "ConvertWithMossExportResult",
                            OperationClass::write,
                            true,
                            false},
    }};
    return descriptors;
}

struct ConvertWithMossStagingStore::State {
    struct OwnedStagingDirectory {
        std::filesystem::path path;
        explicit OwnedStagingDirectory(std::filesystem::path dir) : path(std::move(dir)) {}
        ~OwnedStagingDirectory() {
            if (path.empty())
                return;
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
        OwnedStagingDirectory(const OwnedStagingDirectory &) = delete;
        OwnedStagingDirectory &operator=(const OwnedStagingDirectory &) = delete;
    };

    struct Entry {
        std::string owner_id;
        Clock::time_point expires_at;
        std::shared_ptr<OwnedStagingDirectory> directory;
        std::vector<std::filesystem::path> hds_files;
        std::unordered_map<std::string, StagedConvertWithMossItem> items_by_id;
        std::uint64_t total_disk_bytes{};
    };

    std::mutex mutex;
    std::condition_variable collector_wake;
    bool collector_stopped{};
    std::chrono::seconds retention;
    std::size_t maximum_imports_per_owner;
    std::size_t maximum_total_imports;
    std::uint64_t maximum_retained_bytes;
    std::unordered_map<std::string, Entry> entries;
    std::thread collector;

    State(std::chrono::seconds retention_in, std::size_t max_per_owner, std::size_t max_total, std::uint64_t max_bytes)
        : retention(retention_in), maximum_imports_per_owner(max_per_owner), maximum_total_imports(max_total),
          maximum_retained_bytes(max_bytes), collector([this] {
              std::unique_lock lock{mutex};
              while (!collector_wake.wait_for(lock, std::chrono::seconds{1}, [this] { return collector_stopped; })) {
                  auto pruned = prune_locked(Clock::now());
                  lock.unlock();
                  pruned.clear();
                  lock.lock();
              }
          }) {}

    ~State() {
        {
            const std::scoped_lock lock{mutex};
            collector_stopped = true;
        }
        collector_wake.notify_one();
        if (collector.joinable())
            collector.join();
        // Release all staging directories on shutdown outside the mutex.
        std::vector<std::shared_ptr<OwnedStagingDirectory>> dirs;
        {
            const std::scoped_lock lock{mutex};
            dirs.reserve(entries.size());
            for (auto &[id, entry] : entries) {
                static_cast<void>(id);
                dirs.push_back(std::move(entry.directory));
            }
            entries.clear();
        }
        dirs.clear();
    }

    std::vector<std::shared_ptr<OwnedStagingDirectory>> prune_locked(Clock::time_point now) {
        std::vector<std::shared_ptr<OwnedStagingDirectory>> removed;
        for (auto it = entries.begin(); it != entries.end();) {
            if (it->second.expires_at <= now) {
                removed.push_back(std::move(it->second.directory));
                it = entries.erase(it);
            } else {
                ++it;
            }
        }
        return removed;
    }
};

struct ConvertWithMossStagingStore::SelectionSession::Cache {
    struct CachedMedia {
        // Declare directory lease BEFORE media so MediaContainer closes file handles
        // before OwnedStagingDirectory could ever remove the staging directory.
        std::shared_ptr<ConvertWithMossStagingStore::State::OwnedStagingDirectory> directory_lease;
        axk::MediaContainer media;
    };

    std::unordered_map<std::string, CachedMedia> media_by_key;
};

ConvertWithMossStagingStore::SelectionSession::SelectionSession() = default;
ConvertWithMossStagingStore::SelectionSession::~SelectionSession() = default;
ConvertWithMossStagingStore::SelectionSession::SelectionSession(SelectionSession &&) noexcept = default;
ConvertWithMossStagingStore::SelectionSession &
ConvertWithMossStagingStore::SelectionSession::operator=(SelectionSession &&) noexcept = default;

ConvertWithMossStagingStore::ConvertWithMossStagingStore(std::chrono::seconds retention,
                                                         std::size_t maximum_imports_per_owner,
                                                         std::size_t maximum_total_imports,
                                                         std::uint64_t maximum_retained_bytes)
    : state_(std::make_shared<State>(retention, maximum_imports_per_owner, maximum_total_imports,
                                     maximum_retained_bytes)) {}

ConvertWithMossStagingStore::~ConvertWithMossStagingStore() = default;
ConvertWithMossStagingStore::ConvertWithMossStagingStore(ConvertWithMossStagingStore &&) noexcept = default;
ConvertWithMossStagingStore &ConvertWithMossStagingStore::operator=(ConvertWithMossStagingStore &&) noexcept = default;

Result<StoredConvertWithMossImport> ConvertWithMossStagingStore::store(std::string owner_id,
                                                                       StagedConvertWithMossImportData data) {
    if (data.items.empty() || data.hds_files.empty() || data.run_directory.empty()) {
        return std::unexpected(Error{"external_tool_execution_failed",
                                     "ConvertWithMoss did not produce any importable A-Series volumes."});
    }

    auto token = secure_random_hex(16U);
    if (!token)
        return std::unexpected(token.error());
    const std::string staged_id = "cwm-import-" + *token;

    std::unordered_map<std::string, StagedConvertWithMossItem> items_by_id;
    items_by_id.reserve(data.items.size());
    for (auto &item : data.items) {
        if (item.source_image_index >= data.hds_files.size()) {
            return std::unexpected(
                Error{"external_tool_execution_failed", "Staged ConvertWithMoss item references an invalid image."});
        }
        const auto id = item.staged_item_id;
        items_by_id.emplace(id, std::move(item));
    }

    std::vector<std::shared_ptr<State::OwnedStagingDirectory>> pruned;
    {
        std::lock_guard lock{state_->mutex};
        const auto now = Clock::now();
        pruned = state_->prune_locked(now);

        if (data.total_disk_bytes > state_->maximum_retained_bytes) {
            return std::unexpected(
                Error{"staged_import_capacity_exhausted", "Converted volumes exceed the server staging budget."});
        }
        std::size_t owner_count = 0U;
        std::uint64_t active_bytes = 0U;
        for (const auto &[id, entry] : state_->entries) {
            static_cast<void>(id);
            if (entry.owner_id == owner_id)
                ++owner_count;
            active_bytes += entry.total_disk_bytes;
        }
        if (owner_count >= state_->maximum_imports_per_owner ||
            state_->entries.size() >= state_->maximum_total_imports ||
            data.total_disk_bytes > state_->maximum_retained_bytes - active_bytes) {
            return std::unexpected(Error{"staged_import_capacity_exhausted",
                                         "Too many staged ConvertWithMoss imports are active; finish or close an "
                                         "existing import first.",
                                         {},
                                         true});
        }

        State::Entry entry;
        entry.owner_id = std::move(owner_id);
        entry.expires_at = now + state_->retention;
        entry.directory = std::make_shared<State::OwnedStagingDirectory>(std::move(data.run_directory));
        entry.hds_files = std::move(data.hds_files);
        entry.items_by_id = std::move(items_by_id);
        entry.total_disk_bytes = data.total_disk_bytes;
        state_->entries.emplace(staged_id, std::move(entry));
    }
    pruned.clear();

    return StoredConvertWithMossImport{staged_id, static_cast<std::uint64_t>(state_->retention.count())};
}

Result<axk::PortablePackage> ConvertWithMossStagingStore::build_selection_package(
    std::string_view staged_import_id, std::span<const std::string> staged_item_ids, std::string_view owner_id,
    const CancellationToken &cancellation, SelectionSession *session) {
    if (staged_item_ids.empty() || staged_item_ids.size() > 1024U) {
        return std::unexpected(
            Error{"invalid_request", "stagedItemIds must contain 1 to 1024 staged ConvertWithMoss items."});
    }

    // Declare directory lease BEFORE media so MediaContainer closes file handles
    // before OwnedStagingDirectory could ever remove the staging directory.
    std::shared_ptr<State::OwnedStagingDirectory> directory_lease;
    std::filesystem::path hds_path;
    std::size_t resolved_image_index{};
    std::vector<axk::PackageRootSelector> selectors;
    selectors.reserve(staged_item_ids.size());

    std::vector<std::shared_ptr<State::OwnedStagingDirectory>> pruned;
    {
        std::lock_guard lock{state_->mutex};
        pruned = state_->prune_locked(Clock::now());
        const auto found = state_->entries.find(std::string{staged_import_id});
        if (found == state_->entries.end() || found->second.owner_id != owner_id) {
            return std::unexpected(
                Error{"staged_import_not_found", "Staged ConvertWithMoss import is absent or has expired."});
        }
        const auto &entry = found->second;
        std::optional<std::size_t> image_index;
        std::set<std::string_view> seen;
        for (const auto &item_id : staged_item_ids) {
            if (!seen.insert(item_id).second)
                continue;
            const auto item_it = entry.items_by_id.find(item_id);
            if (item_it == entry.items_by_id.end()) {
                return std::unexpected(Error{"staged_import_not_found", "Staged ConvertWithMoss item does not exist."});
            }
            if (!image_index) {
                image_index = item_it->second.source_image_index;
            } else if (*image_index != item_it->second.source_image_index) {
                return std::unexpected(Error{"invalid_request",
                                             "All stagedItemIds in one package input must belong to the same converted "
                                             "A-Series disk image."});
            }
            selectors.push_back(item_it->second.selector);
        }
        if (!image_index || *image_index >= entry.hds_files.size() || selectors.empty()) {
            return std::unexpected(Error{"staged_import_not_found", "Staged ConvertWithMoss image is unavailable."});
        }
        directory_lease = entry.directory;
        resolved_image_index = *image_index;
        hds_path = entry.hds_files[resolved_image_index];
    }
    pruned.clear();

    const axk::MediaContainer *media_ptr = nullptr;
    std::optional<axk::MediaContainer> owned_media;
    if (session != nullptr) {
        if (!session->cache_)
            session->cache_ = std::make_unique<SelectionSession::Cache>();
        const std::string cache_key = std::string{staged_import_id} + ':' + std::to_string(resolved_image_index);
        auto cached = session->cache_->media_by_key.find(cache_key);
        if (cached == session->cache_->media_by_key.end()) {
            auto opened = axk::open_media(hds_path, cancellation);
            if (!opened) {
                const auto code = opened.error().code == axk::ErrorCode::operation_cancelled
                                      ? "operation_cancelled"
                                      : "external_tool_execution_failed";
                return std::unexpected(Error{code, opened.error().message});
            }
            cached = session->cache_->media_by_key
                         .emplace(cache_key,
                                  SelectionSession::Cache::CachedMedia{std::move(directory_lease), std::move(*opened)})
                         .first;
        }
        media_ptr = &cached->second.media;
    } else {
        auto opened = axk::open_media(hds_path, cancellation);
        if (!opened) {
            const auto code = opened.error().code == axk::ErrorCode::operation_cancelled
                                  ? "operation_cancelled"
                                  : "external_tool_execution_failed";
            return std::unexpected(Error{code, opened.error().message});
        }
        owned_media.emplace(std::move(*opened));
        media_ptr = &*owned_media;
    }

    auto built = axk::build_portable_graph(*media_ptr, selectors, cancellation);
    if (!built) {
        const auto code = built.error().code == axk::ErrorCode::operation_cancelled ? "operation_cancelled"
                                                                                    : "external_tool_execution_failed";
        return std::unexpected(Error{code, built.error().message});
    }
    if (const auto verified = axk::verify_portable_package(*built); !verified) {
        return std::unexpected(Error{"external_tool_execution_failed", verified.error().message});
    }
    return std::move(*built);
}

Result<void> ConvertWithMossStagingStore::release(std::string_view staged_import_id, std::string_view owner_id) {
    std::vector<std::shared_ptr<State::OwnedStagingDirectory>> pruned;
    std::shared_ptr<State::OwnedStagingDirectory> released_dir;
    {
        std::lock_guard lock{state_->mutex};
        pruned = state_->prune_locked(Clock::now());
        const auto found = state_->entries.find(std::string{staged_import_id});
        if (found == state_->entries.end() || found->second.owner_id != owner_id) {
            return std::unexpected(
                Error{"staged_import_not_found", "Staged ConvertWithMoss import is absent or has expired."});
        }
        released_dir = std::move(found->second.directory);
        state_->entries.erase(found);
    }
    pruned.clear();
    released_dir.reset();
    return {};
}

void ConvertWithMossStagingStore::cleanup_expired() {
    std::vector<std::shared_ptr<State::OwnedStagingDirectory>> pruned;
    {
        std::lock_guard lock{state_->mutex};
        pruned = state_->prune_locked(Clock::now());
    }
    pruned.clear();
}

Result<std::size_t> cleanup_abandoned_convert_with_moss_staging(const std::filesystem::path &staging_directory) {
    if (staging_directory.empty())
        return 0U;
    std::error_code ec;
    const auto root_st = std::filesystem::symlink_status(staging_directory, ec);
    if (ec || !std::filesystem::exists(root_st) || std::filesystem::is_symlink(root_st) ||
        !std::filesystem::is_directory(root_st)) {
        return 0U;
    }

    std::size_t removed = 0U;
    for (std::filesystem::directory_iterator it{staging_directory, ec}, end; !ec && it != end; it.increment(ec)) {
        const auto name = axk::text::path_to_utf8(it->path().filename());
        if (!name.starts_with("cwm-import-") && !name.starts_with("cwm-export-") && !name.starts_with("cwm-inspect-"))
            continue;
        std::error_code entry_ec;
        const auto entry_st = std::filesystem::symlink_status(it->path(), entry_ec);
        if (entry_ec || std::filesystem::is_symlink(entry_st))
            continue;
        std::error_code remove_ec;
        std::filesystem::remove_all(it->path(), remove_ec);
        if (!remove_ec)
            ++removed;
    }
    return removed;
}

Result<void> bind_convert_with_moss_operations(OperationRegistry &registry, const Sandbox &sandbox,
                                               UploadStore &uploads, ImageSessionManager &images,
                                               DownloadArchiveStore &downloads,
                                               ConvertWithMossStagingStore &staging_store,
                                               ConvertWithMossRuntimeProvider runtime_provider) {
    if (auto bound = convert_with_moss_internal::bind_import_operation(registry, sandbox, uploads, staging_store,
                                                                       runtime_provider);
        !bound) {
        return bound;
    }
    return convert_with_moss_internal::bind_export_operation(registry, sandbox, images, downloads,
                                                             std::move(runtime_provider));
}

namespace convert_with_moss_internal {
namespace {

std::string trim_text(std::string_view value) {
    std::string sanitized = job_runtime_detail::sanitize_utf8_line(value);
    std::string_view view{sanitized};
    while (!view.empty() && std::isspace(static_cast<unsigned char>(view.front())) != 0)
        view.remove_prefix(1U);
    while (!view.empty() && std::isspace(static_cast<unsigned char>(view.back())) != 0)
        view.remove_suffix(1U);
    return std::string{view};
}

bool looks_like_cli_usage_error(std::string_view line) {
    return line.find("Invalid value for option") != std::string_view::npos ||
           line.find("Missing required") != std::string_view::npos ||
           line.find("Unknown option") != std::string_view::npos ||
           line.find("Unmatched argument") != std::string_view::npos;
}

bool looks_like_runtime_error(std::string_view line) {
    return line.find("Exception") != std::string_view::npos || line.find("Error:") != std::string_view::npos ||
           line.find("does not exist") != std::string_view::npos;
}

} // namespace

bool is_windows_reserved_basename(std::string_view name) noexcept {
    const auto dot = name.find('.');
    const std::string_view stem = dot == std::string_view::npos ? name : name.substr(0U, dot);
    std::string upper;
    upper.reserve(stem.size());
    for (const char ch : stem)
        upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL")
        return true;
    if (upper.size() == 4U && (upper.starts_with("COM") || upper.starts_with("LPT")) && upper[3] >= '1' &&
        upper[3] <= '9') {
        return true;
    }
    return false;
}

Result<std::filesystem::path> create_run_directory(const std::filesystem::path &staging_root, std::string_view prefix) {
    if (staging_root.empty())
        return std::unexpected(Error{"external_tool_unavailable", "ConvertWithMoss staging directory is unavailable."});
    std::error_code ec;
    const auto root_status = std::filesystem::symlink_status(staging_root, ec);
    if (ec || !std::filesystem::exists(root_status)) {
        if (auto prepared = detail::prepare_private_directory(staging_root); !prepared)
            return std::unexpected(prepared.error());
    } else if (!std::filesystem::is_directory(root_status) || std::filesystem::is_symlink(root_status)) {
        return std::unexpected(
            Error{"private_storage_unavailable", "ConvertWithMoss staging path is not a local directory."});
    }
    auto token = secure_random_hex(12U);
    if (!token)
        return std::unexpected(token.error());
    auto run_dir = staging_root / (std::string{prefix} + *token);
    if (auto prepared = detail::prepare_private_directory(run_dir); !prepared)
        return std::unexpected(prepared.error());
    return run_dir;
}

std::string safe_filename_component(std::string_view value, std::string_view fallback) {
    const std::string utf8_value = job_runtime_detail::sanitize_utf8_line(value);
    std::string out;
    out.reserve(utf8_value.size());
    bool last_space = false;
    for (const char ch : utf8_value) {
        const auto byte = static_cast<unsigned char>(ch);
        if (std::isspace(byte) != 0) {
            if (!out.empty() && !last_space)
                out.push_back(' ');
            last_space = true;
            continue;
        }
        last_space = false;
        if (byte < 0x20U || ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '/' || ch == '\\' || ch == '|' ||
            ch == '?' || ch == '*') {
            out.push_back('_');
        } else {
            out.push_back(ch);
        }
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.'))
        out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    if (out.size() > 80U) {
        std::size_t end = 80U;
        while (end > 0U && (static_cast<unsigned char>(out[end]) & 0xC0U) == 0x80U)
            --end;
        out.resize(end);
        while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
            out.pop_back();
    }
    if (out.empty())
        return std::string{fallback};
    if (is_windows_reserved_basename(out))
        out.insert(out.begin(), '_');
    return out;
}

void report_percent(const OperationContext &context, axk::ProgressPhase phase, std::size_t completed,
                    std::string label) {
    if (context.progress)
        context.progress->report({phase, std::min<std::size_t>(completed, 100U), 100U, std::move(label), std::nullopt});
}

void emit_job_output(const OperationContext &context, JobOutputStream stream, std::string_view line) {
    if (!context.output || line.empty())
        return;
    try {
        context.output(stream, line);
    } catch (...) {
    }
}

namespace {

bool looks_like_stdout_status(std::string_view line) {
    return line.starts_with("Analyzing:") || line.starts_with("Collecting:") || line.starts_with("Writing ") ||
           line.starts_with("Storing:") || line.starts_with("Converting ") || line.starts_with("Reading ");
}

} // namespace

Result<RunConversionOutcome> run_convert_with_moss_cli(const RunConversionRequest &request,
                                                       const OperationContext &context) {
    bool saw_done_phase = false;
    std::size_t highest_reported = request.progress_start;
    std::vector<std::string> stderr_messages;
    std::vector<std::string> stdout_tail;
    std::vector<std::string> cli_error_messages;
    std::vector<std::string> runtime_error_messages;
    std::optional<std::chrono::steady_clock::time_point> last_stdout_progress_at;
    std::optional<std::chrono::steady_clock::time_point> last_cwm_progress_at;

    if (!request.command_summary.empty())
        emit_job_output(context, JobOutputStream::stdout_stream, request.command_summary);
    report_percent(context, request.progress_phase, request.progress_start, request.default_label);

    ExternalProcessRequest process_request;
    process_request.executable = request.executable;
    process_request.arguments = request.arguments;
    process_request.timeout = kConversionTimeout;
    process_request.environment_overrides.push_back({"CWM_MACHINE_PROGRESS", std::string{"1"}});
#if !defined(_WIN32)
    process_request.environment_overrides.push_back({"DISPLAY", std::nullopt});
#endif
    process_request.on_stdout_line = [&](std::string_view line) {
        const std::string trimmed = trim_text(line);
        if (trimmed.empty())
            return;
        emit_job_output(context, JobOutputStream::stdout_stream, trimmed);
        if (stdout_tail.size() >= 16U)
            stdout_tail.erase(stdout_tail.begin());
        stdout_tail.push_back(trimmed);

        if (highest_reported == request.progress_start || looks_like_stdout_status(trimmed)) {
            const auto now = std::chrono::steady_clock::now();
            if (!last_stdout_progress_at || now - *last_stdout_progress_at >= std::chrono::milliseconds{250}) {
                last_stdout_progress_at = now;
                report_percent(context, request.progress_phase, highest_reported, trimmed);
            }
        }
    };
    process_request.on_stderr_line = [&](std::string_view line) {
        if (const auto parsed = parse_convert_with_moss_progress_line(line)) {
            if (parsed->phase == "done" && parsed->percent >= 100U)
                saw_done_phase = true;
            const std::size_t span =
                request.progress_end > request.progress_start ? request.progress_end - request.progress_start : 0U;
            const std::size_t scaled =
                request.progress_start + (static_cast<std::size_t>(parsed->percent) * span) / 100U;
            const std::size_t monotonic = std::max(highest_reported, std::min(scaled, request.progress_end));
            const bool percent_advanced = monotonic > highest_reported;
            highest_reported = monotonic;
            const auto now = std::chrono::steady_clock::now();
            if (percent_advanced || saw_done_phase || !last_cwm_progress_at ||
                now - *last_cwm_progress_at >= std::chrono::milliseconds{150}) {
                last_cwm_progress_at = now;
                std::string label = parsed->detail.empty() ? request.default_label : trim_text(parsed->detail);
                if (label.empty())
                    label = request.default_label;
                report_percent(context, request.progress_phase, monotonic, std::move(label));
            }
            return;
        }
        const std::string trimmed = trim_text(line);
        if (trimmed.empty())
            return;
        emit_job_output(context, JobOutputStream::stderr_stream, trimmed);
        if (stderr_messages.size() < 32U)
            stderr_messages.push_back(trimmed);
        if (looks_like_cli_usage_error(trimmed) && cli_error_messages.size() < 8U)
            cli_error_messages.push_back(trimmed);
        else if (looks_like_runtime_error(trimmed) && runtime_error_messages.size() < 8U)
            runtime_error_messages.push_back(trimmed);
    };

    auto executed = run_external_process(process_request, context.cancellation);
    if (!executed) {
        emit_job_output(context, JobOutputStream::stderr_stream,
                        "[axklib] Failed to launch ConvertWithMoss: " + executed.error().message);
        return std::unexpected(Error{"external_tool_execution_failed", executed.error().message});
    }
    if (executed->cancelled) {
        emit_job_output(context, JobOutputStream::stderr_stream, "[axklib] ConvertWithMoss conversion cancelled.");
        return std::unexpected(Error{"operation_cancelled", "ConvertWithMoss conversion was cancelled."});
    }
    if (executed->timed_out) {
        emit_job_output(context, JobOutputStream::stderr_stream, "[axklib] ConvertWithMoss conversion timed out.");
        return std::unexpected(Error{"external_tool_timeout", "ConvertWithMoss conversion timed out."});
    }

    const auto summary_detail = [&]() -> std::string {
        if (!cli_error_messages.empty())
            return cli_error_messages.front();
        if (!runtime_error_messages.empty())
            return runtime_error_messages.front();
        if (!stderr_messages.empty())
            return stderr_messages.front();
        if (!stdout_tail.empty())
            return stdout_tail.back();
        return "ConvertWithMoss exited without completing conversion.";
    };

    if (executed->exit_code != 0) {
        emit_job_output(context, JobOutputStream::stderr_stream,
                        "[axklib] ConvertWithMoss exited with code " + std::to_string(executed->exit_code));
        return std::unexpected(Error{"external_tool_execution_failed", "ConvertWithMoss failed (exit code " +
                                                                           std::to_string(executed->exit_code) +
                                                                           "): " + summary_detail()});
    }
    if (!cli_error_messages.empty()) {
        emit_job_output(context, JobOutputStream::stderr_stream,
                        "[axklib] ConvertWithMoss error: " + cli_error_messages.front());
        return std::unexpected(
            Error{"external_tool_execution_failed", "ConvertWithMoss error: " + cli_error_messages.front()});
    }
    if (!saw_done_phase) {
        emit_job_output(context, JobOutputStream::stderr_stream,
                        "[axklib] ConvertWithMoss did not reach completion: " + summary_detail());
        return std::unexpected(
            Error{"external_tool_execution_failed", "ConvertWithMoss did not reach completion: " + summary_detail()});
    }

    RunConversionOutcome outcome;
    for (const auto &msg : stderr_messages) {
        if (outcome.warnings.size() < 16U)
            outcome.warnings.push_back(msg);
    }
    return outcome;
}

} // namespace convert_with_moss_internal
} // namespace axk::app
