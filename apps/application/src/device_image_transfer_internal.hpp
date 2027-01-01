#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "axklib/io.hpp"
#include "device_content_inspection.hpp"
#include "device_format_internal.hpp"
#include "device_image_transfer.hpp"
#include "device_sessions_internal.hpp"
#include "device_wire.hpp"

namespace axk::app::transfer_detail {

using Clock = std::chrono::steady_clock;
using namespace device_detail;

inline constexpr std::size_t transfer_chunk_bytes = 1024U * 1024U;

enum class ImageLocationKind : std::uint8_t { workspace_file, local_host_path };

struct ImageLocationSpec {
    ImageLocationKind kind{ImageLocationKind::workspace_file};
    FileRef workspace_file;
    std::filesystem::path local_path;
    std::string display_path;
};

struct SourceFingerprint {
    std::uint64_t size_bytes{};
    std::string workspace_revision;
    std::int64_t local_mtime_ns{};
    std::string edge_sha256;
};

struct OpenedImageSource {
    ImageLocationSpec location;
    std::shared_ptr<const RandomAccessReader> reader;
    std::function<Result<void>()> verify_unchanged;
    SourceFingerprint fingerprint;
};

struct BackupLease {
    std::shared_ptr<Connection> connection;
    std::function<void()> release;
    ~BackupLease() {
        if (release)
            release();
    }
};

struct WriteInspection {
    std::string token;
    std::string owner;
    std::string session;
    DeviceTargetDescription target;
    DeviceWriteSafety safety;
    std::weak_ptr<Connection> connection;
    ContentInspection contents;
    ImageLocationSpec source_location;
    SourceFingerprint source_fingerprint;
    Json wire;
    Clock::time_point expires;
};

struct WritePlan {
    std::string token;
    std::shared_ptr<WriteInspection> inspection;
    Guards guards;
    std::uint64_t write_bytes{};
    bool verify_readback{true};
    Clock::time_point expires;
    bool consumed{};
    bool revoked{};
};

struct WriteLease {
    std::shared_ptr<Connection> connection;
    std::shared_ptr<WritePlan> plan;
    std::string operation;
    std::filesystem::path directory;
    std::function<void()> release;
    ~WriteLease() {
        if (release)
            release();
    }
};

class StreamingSha256 final {
  public:
    StreamingSha256();
    ~StreamingSha256();
    StreamingSha256(const StreamingSha256 &) = delete;
    StreamingSha256 &operator=(const StreamingSha256 &) = delete;

    [[nodiscard]] Result<void> init();
    [[nodiscard]] Result<void> update(std::span<const std::byte> bytes);
    [[nodiscard]] Result<std::string> finish();

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class TransferProgressThrottle final {
  public:
    explicit TransferProgressThrottle(ProgressSink *sink,
                                      std::chrono::milliseconds interval = std::chrono::milliseconds{500});
    void report(ProgressPhase phase, std::uint64_t completed, std::uint64_t total, std::string_view label,
                bool force = false);

  private:
    ProgressSink *sink_{};
    std::chrono::milliseconds interval_{500};
    Clock::time_point last_emit_{};
    std::uint64_t last_percent_{999U};
    ProgressPhase last_phase_{ProgressPhase::opening};
    bool has_emitted_{};
};

[[nodiscard]] Result<ImageLocationSpec> parse_image_location(const Json &object, bool allow_local_host_paths,
                                                             std::string_view owner_id, bool must_exist_file);
[[nodiscard]] Result<OpenedImageSource> open_image_source(const ImageLocationSpec &location, const Sandbox *sandbox,
                                                          const CancellationToken &cancellation);
[[nodiscard]] Result<void> verify_source_unchanged(const OpenedImageSource &opened, const SourceFingerprint &expected,
                                                   const CancellationToken &cancellation);
[[nodiscard]] Result<Json> classify_source_image(const std::shared_ptr<const RandomAccessReader> &reader,
                                                 std::string_view display_name, std::uint32_t target_sector_size,
                                                 const CancellationToken &cancellation);
[[nodiscard]] Result<Guards> read_write_boundary_guards(const Connection &connection,
                                                        const DeviceTargetDescription &target,
                                                        std::uint64_t write_bytes, Guards initial,
                                                        const CancellationToken &cancellation);

} // namespace axk::app::transfer_detail

struct axk::app::DeviceImageTransferService::State {
    State(DeviceSessionManager &device_manager, const Sandbox *sandbox_ref, bool local_paths,
          DeviceImageTransferService::Now clock)
        : devices(device_manager), sandbox(sandbox_ref), allow_local_host_paths(local_paths), now(std::move(clock)) {}

    DeviceSessionManager &devices;
    const Sandbox *sandbox{};
    bool allow_local_host_paths{};
    DeviceImageTransferService::Now now;
    std::mutex mutex;
    std::map<std::string, std::weak_ptr<transfer_detail::BackupLease>, std::less<>> active_backups;
    std::map<std::string, std::shared_ptr<transfer_detail::WriteInspection>, std::less<>> write_inspections;
    std::map<std::string, std::shared_ptr<transfer_detail::WritePlan>, std::less<>> write_plans;
    std::map<std::string, std::weak_ptr<transfer_detail::WriteLease>, std::less<>> pending_writes;

    void prune() {
        std::erase_if(active_backups, [](const auto &entry) { return entry.second.expired(); });
        std::erase_if(write_inspections, [&](const auto &entry) {
            return entry.second->connection.expired() || entry.second->expires <= now();
        });
        std::erase_if(write_plans, [&](const auto &entry) {
            return entry.second->inspection->connection.expired() || entry.second->expires <= now();
        });
        std::erase_if(pending_writes, [](const auto &entry) { return entry.second.expired(); });
    }
};
