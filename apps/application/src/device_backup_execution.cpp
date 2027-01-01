#include "device_image_transfer_internal.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <format>
#include <unordered_map>
#include <vector>

#include "axklib/bytes.hpp"
#include "axklib/file_publication.hpp"
#include "axklib/sfs.hpp"
#include "axklib/writer.hpp"
#include "device_sfs_validation.hpp"

namespace axk::app {
using namespace transfer_detail;
namespace {

struct SfsExtentProbe {
    bool available{};
    bool validated{};
    std::uint64_t size_bytes{};
    std::uint32_t partition_count{};
    std::uint32_t volume_count{};
    std::string summary;
    std::optional<std::string> warning;
    std::optional<std::string> reason;
};

Result<SfsExtentProbe> probe_sfs_extent(const std::shared_ptr<Connection> &connection,
                                        const DeviceTargetDescription &target, const CancellationToken &cancellation) {
    SfsExtentProbe probe;
    if (target.sector_size != 512U || target.size_bytes < minimum_hds_size) {
        probe.reason = "Target sector size or capacity does not match a Yamaha SFS container.";
        return probe;
    }
    std::array<std::byte, 1024U> headers{};
    if (auto read = connection->device.transport->read_exact_at(target.offset, headers); !read)
        return std::unexpected(Error{"device_read_failed", read.error().message});
    const auto primary = std::span{headers}.first(512U);
    const auto backup = std::span{headers}.last(512U);
    constexpr std::string_view magic{"YAMAHA_dev3"};
    const bool has_primary_magic = std::memcmp(primary.data(), magic.data(), magic.size()) == 0;
    const bool has_backup_magic = std::memcmp(backup.data(), magic.data(), magic.size()) == 0;
    if (!has_primary_magic && !has_backup_magic) {
        probe.reason = "No Yamaha SFS container was detected on this target.";
        return probe;
    }
    const auto declared_from = [](std::span<const std::byte> sector) -> std::uint64_t {
        if (std::memcmp(sector.data(), "YAMAHA_dev3", 11U) != 0)
            return 0U;
        const ByteReader reader{sector};
        return static_cast<std::uint64_t>(*reader.be32(0xa0U)) * 512U;
    };
    const auto primary_bytes = declared_from(primary);
    const auto backup_bytes = declared_from(backup);
    const auto declared_bytes = primary_bytes != 0U ? primary_bytes : backup_bytes;
    const auto max_valid = std::min(maximum_hds_size, target.size_bytes);
    if (declared_bytes < minimum_hds_size || declared_bytes > max_valid || (declared_bytes % 512U) != 0U) {
        probe.reason = "Yamaha SFS header was found, but its declared extent is out of range for this target.";
        return probe;
    }
    probe.available = true;
    probe.size_bytes = declared_bytes;

    auto bounded = std::make_shared<Source>(connection, target, declared_bytes);
    OpenOptions options{};
    options.cancellation = cancellation;
    auto opened = open_image(bounded, std::filesystem::path{}, options);
    if (!opened && opened.error().code == ErrorCode::operation_cancelled)
        return std::unexpected(Error{"operation_cancelled", opened.error().message});
    if (connection->invalidated)
        return std::unexpected(Error{"device_read_failed", "Device disconnected while inspecting Yamaha SFS extent"});
    if (!opened && opened.error().category == ErrorCategory::io)
        return std::unexpected(Error{"device_read_failed", opened.error().message});

    if (opened && primary_bytes == backup_bytes && std::equal(primary.begin(), primary.end(), backup.begin()) &&
        valid_sfs_envelope(*opened, declared_bytes)) {
        probe.validated = true;
        probe.partition_count = static_cast<std::uint32_t>(opened->partitions().size());
        std::uint32_t total_volumes = 0U;
        for (const auto &partition : opened->partitions()) {
            std::unordered_map<std::uint32_t, const IndexRecord *> dirs;
            for (const auto &rec : partition.records)
                if (rec.directory_id)
                    dirs.emplace(rec.directory_id->value, &rec);
            if (const auto root = locate_partition_root_record(partition)) {
                const auto found = std::ranges::find(partition.records, *root, &IndexRecord::sfs_id);
                if (found != partition.records.end() && found->directory_id) {
                    for (const auto &entry : found->directory_entries) {
                        if (entry.state != DirectoryEntryState::live || !entry.target_link_id || entry.name == "." ||
                            entry.name == ".." || is_partition_support_root_entry(entry.name))
                            continue;
                        const auto d = dirs.find(entry.target_link_id->value);
                        if (d != dirs.end() && d->second->parent_directory_id &&
                            d->second->parent_directory_id->value == found->directory_id->value)
                            ++total_volumes;
                    }
                }
            }
        }
        probe.volume_count = total_volumes;
        probe.summary = std::format("Yamaha SFS — {} {} · {} {} · Structure validated", probe.partition_count,
                                    probe.partition_count == 1U ? "partition" : "partitions", probe.volume_count,
                                    probe.volume_count == 1U ? "volume" : "volumes");
    } else {
        probe.validated = false;
        probe.summary = "Yamaha SFS header found (consistency issues detected)";
        probe.warning = "Yamaha SFS header was detected, but strict envelope validation reported issues. Full raw "
                        "target copy is recommended to preserve all sectors.";
    }
    return probe;
}

class DeviceBackupReader final : public RandomAccessReader {
  public:
    DeviceBackupReader(const Connection &connection, const DeviceTargetDescription &target, std::uint64_t copy_bytes,
                       StreamingSha256 *hasher, TransferProgressThrottle &progress)
        : connection_(connection), target_(target), size_(copy_bytes), hasher_(hasher), progress_(progress) {}

    [[nodiscard]] std::uint64_t size() const noexcept override { return size_; }

    [[nodiscard]] axk::Result<void> read_exact_at(std::uint64_t offset,
                                                  std::span<std::byte> destination) const override {
        if (offset > size_ || destination.size() > size_ - offset) {
            return std::unexpected(
                axk::Error{axk::ErrorCode::io_read_failed, axk::ErrorCategory::io, "Backup read out of range", {}});
        }
        if (destination.empty())
            return {};
        if (auto read = connection_.device.transport->read_exact_at(target_.offset + offset, destination); !read) {
            return std::unexpected(
                axk::Error{axk::ErrorCode::io_read_failed, axk::ErrorCategory::io, read.error().message, {}});
        }
        if (hasher_) {
            if (offset != hashed_until_) {
                return std::unexpected(axk::Error{
                    axk::ErrorCode::io_read_failed, axk::ErrorCategory::io, "Non-sequential backup read", {}});
            }
            if (auto up = hasher_->update(destination); !up) {
                return std::unexpected(
                    axk::Error{axk::ErrorCode::io_read_failed, axk::ErrorCategory::io, up.error().message, {}});
            }
            hashed_until_ += destination.size();
        }
        const auto completed = offset + destination.size();
        progress_.report(ProgressPhase::reading, completed, size_, "Reading physical media", completed == size_);
        return {};
    }

  private:
    const Connection &connection_;
    const DeviceTargetDescription &target_;
    std::uint64_t size_{};
    StreamingSha256 *hasher_{};
    TransferProgressThrottle &progress_;
    mutable std::uint64_t hashed_until_{};
};

Result<void> require_backup_target(const Connection &connection, const DeviceTargetDescription *target) {
    if (connection.invalidated)
        return std::unexpected(Error{"device_disconnected", "Device session is invalidated; select it again"});
    if (!target)
        return std::unexpected(Error{"device_target_missing", "Selected device target is unavailable"});
    const auto ss = connection.device.transport->sector_size();
    if (ss == 0U || target->size_bytes == 0U || target->offset > connection.device.transport->size() ||
        target->size_bytes > connection.device.transport->size() - target->offset || (target->offset % ss) != 0U ||
        (target->size_bytes % ss) != 0U)
        return std::unexpected(Error{"device_layout_invalid", "Device target geometry is invalid"});
    return verify_read_bound(connection);
}

} // namespace

DeviceImageTransferService::DeviceImageTransferService(DeviceSessionManager &devices, const Sandbox *sandbox,
                                                       bool allow_local_host_paths, Now now)
    : state_(std::make_shared<State>(devices, sandbox, allow_local_host_paths, std::move(now))) {}

Result<DeviceImageTransferService::Json> DeviceImageTransferService::inspect_backup(const Json &input,
                                                                                    const OperationContext &context) {
    std::string session;
    std::string target_id;
    try {
        session = input.at("sessionId").get<std::string>();
        target_id = input.at("targetId").get<std::string>();
    } catch (const Json::exception &) {
        return std::unexpected(Error{"invalid_request", "Backup inspection request is malformed"});
    }
    auto connection = state_->devices.implementation_->owned(session, context.owner_id);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock io{(*connection)->io};
    if ((*connection)->mutation_active || (*connection)->backup_active ||
        !(*connection)->initialization_operation.empty())
        return std::unexpected(Error{"device_busy", "Another device operation owns this carrier"});
    const auto *target = find_target(**connection, target_id);
    if (auto ok = require_backup_target(**connection, target); !ok)
        return std::unexpected(ok.error());
    if (context.progress)
        context.progress->report({ProgressPhase::reading, 0U, {}, "Inspecting media layout for backup", {}});

    auto sfs = probe_sfs_extent(*connection, *target, context.cancellation);
    if (!sfs)
        return std::unexpected(sfs.error());

    std::vector<std::string> warnings;
    Json mounted = Json::array();
    for (const auto &vol : (*connection)->device.candidate.host_volumes) {
        if (vol.mounted)
            mounted.push_back(host_volume_json(vol));
    }
    if (!mounted.empty()) {
        warnings.push_back("One or more operating-system volumes on this carrier are mounted. Unmount them first if "
                           "you need a quiet point-in-time raw copy.");
    }
    if (sfs->warning)
        warnings.push_back(*sfs->warning);

    Json sfs_json{{"available", sfs->available}, {"validated", sfs->validated}};
    if (sfs->available) {
        sfs_json["sizeBytes"] = sfs->size_bytes;
        sfs_json["sectorCount"] = sfs->size_bytes / 512U;
        sfs_json["summary"] = sfs->summary;
        if (sfs->validated) {
            sfs_json["partitionCount"] = sfs->partition_count;
            sfs_json["volumeCount"] = sfs->volume_count;
        }
    }
    if (sfs->warning)
        sfs_json["warning"] = *sfs->warning;
    if (sfs->reason)
        sfs_json["reason"] = *sfs->reason;

    const auto &candidate = (*connection)->device.candidate;
    const std::string recommended = (sfs->available && sfs->validated) ? "LOGICAL_SFS" : "FULL_RAW";
    return Json{{"sessionId", session},
                {"targetId", target->id},
                {"candidate", candidate_json(candidate)},
                {"target", target_json(*target, candidate)},
                {"sfsExtent", std::move(sfs_json)},
                {"rawExtent",
                 {{"sizeBytes", target->size_bytes},
                  {"sectorCount", target->size_bytes / target->sector_size},
                  {"sectorSize", target->sector_size}}},
                {"recommendedScope", recommended},
                {"mountedVolumes", std::move(mounted)},
                {"warnings", std::move(warnings)}};
}

Result<std::shared_ptr<void>> DeviceImageTransferService::admit_backup(const Json &input,
                                                                       const OperationContext &context) {
    std::string session;
    std::string target_id;
    std::string scope;
    Json destination_json;
    try {
        session = input.at("sessionId").get<std::string>();
        target_id = input.at("targetId").get<std::string>();
        scope = input.at("scope").get<std::string>();
        destination_json = input.at("destination");
    } catch (const Json::exception &) {
        return std::unexpected(Error{"invalid_request", "Backup request is malformed"});
    }
    auto connection = state_->devices.implementation_->owned(session, context.owner_id);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock io{(*connection)->io};
    if ((*connection)->mutation_active || (*connection)->backup_active ||
        !(*connection)->initialization_operation.empty())
        return std::unexpected(Error{"device_busy", "Another device operation owns this carrier"});
    const auto *target = find_target(**connection, target_id);
    if (auto ok = require_backup_target(**connection, target); !ok)
        return std::unexpected(ok.error());
    auto loc = parse_image_location(destination_json, state_->allow_local_host_paths, context.owner_id, false);
    if (!loc)
        return std::unexpected(loc.error());
    if (scope != "LOGICAL_SFS" && scope != "FULL_RAW")
        return std::unexpected(Error{"invalid_request", "Backup scope must be LOGICAL_SFS or FULL_RAW"});

    auto lease = std::make_shared<BackupLease>();
    lease->connection = *connection;
    const auto retained = *connection;
    lease->release = [retained]() noexcept {
        const std::scoped_lock lock{retained->io};
        retained->backup_active = false;
    };
    (*connection)->backup_active = true;
    const auto lease_key =
        context.owner_id + ':' + (!context.mutation_id.empty() ? context.mutation_id : context.request_id);
    {
        const std::scoped_lock store{state_->mutex};
        state_->prune();
        state_->active_backups[lease_key] = lease;
    }
    return std::static_pointer_cast<void>(lease);
}

Result<DeviceImageTransferService::Json> DeviceImageTransferService::execute_backup(const Json &input,
                                                                                    const OperationContext &context) {
    const auto started = Clock::now();
    std::string session;
    std::string target_id;
    std::string scope;
    Json destination_json;
    bool overwrite = false;
    bool compute_sha256 = true;
    try {
        session = input.at("sessionId").get<std::string>();
        target_id = input.at("targetId").get<std::string>();
        scope = input.at("scope").get<std::string>();
        destination_json = input.at("destination");
        overwrite = input.value("overwrite", false);
        compute_sha256 = input.value("computeSha256", true);
    } catch (const Json::exception &) {
        return std::unexpected(Error{"invalid_request", "Backup request is malformed"});
    }

    std::shared_ptr<BackupLease> lease;
    {
        const auto lease_key =
            context.owner_id + ':' + (!context.mutation_id.empty() ? context.mutation_id : context.request_id);
        const std::scoped_lock store{state_->mutex};
        if (const auto found = state_->active_backups.find(lease_key); found != state_->active_backups.end())
            lease = found->second.lock();
    }
    auto connection = state_->devices.implementation_->owned(session, context.owner_id);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock io{(*connection)->io};
    if (!lease || lease->connection != *connection || !(*connection)->backup_active)
        return std::unexpected(Error{"device_backup_admission", "No admitted backup lease owns this request"});
    const auto *target = find_target(**connection, target_id);
    if (auto ok = require_backup_target(**connection, target); !ok)
        return std::unexpected(ok.error());
    auto loc = parse_image_location(destination_json, state_->allow_local_host_paths, context.owner_id, false);
    if (!loc)
        return std::unexpected(loc.error());

    std::uint64_t copy_bytes = target->size_bytes;
    if (scope == "LOGICAL_SFS") {
        if (target->sector_size != 512U || target->size_bytes < minimum_hds_size)
            return std::unexpected(Error{"device_sfs_unavailable", "Target cannot contain a Yamaha SFS extent"});
        std::array<std::byte, 1024U> headers{};
        if (auto read = (*connection)->device.transport->read_exact_at(target->offset, headers); !read)
            return std::unexpected(Error{"device_read_failed", read.error().message});
        const auto primary = std::span{headers}.first(512U);
        const auto backup = std::span{headers}.last(512U);
        const auto declared_from = [](std::span<const std::byte> sector) -> std::uint64_t {
            if (std::memcmp(sector.data(), "YAMAHA_dev3", 11U) != 0)
                return 0U;
            const ByteReader reader{sector};
            return static_cast<std::uint64_t>(*reader.be32(0xa0U)) * 512U;
        };
        const auto primary_bytes = declared_from(primary);
        const auto declared = primary_bytes != 0U ? primary_bytes : declared_from(backup);
        const auto max_valid = std::min(maximum_hds_size, target->size_bytes);
        if (declared < minimum_hds_size || declared > max_valid || (declared % 512U) != 0U)
            return std::unexpected(Error{"device_sfs_unavailable", "No valid Yamaha SFS extent found on this target"});
        copy_bytes = declared;
    }

    StreamingSha256 hasher;
    if (compute_sha256) {
        if (auto init = hasher.init(); !init)
            return std::unexpected(init.error());
    }
    TransferProgressThrottle progress{context.progress};
    progress.report(ProgressPhase::reading, 0U, copy_bytes, "Reading physical media", true);

    std::optional<std::string> digest_hex;
    if (loc->kind == ImageLocationKind::workspace_file) {
        if (!state_->sandbox)
            return std::unexpected(Error{"sandbox_unavailable", "Workspace storage is unavailable"});
        auto bound = state_->sandbox->bind_output_file(loc->workspace_file, overwrite);
        if (!bound)
            return std::unexpected(bound.error());
        DeviceBackupReader reader{**connection, *target, copy_bytes, compute_sha256 ? &hasher : nullptr, progress};
        const auto before_commit = [&]() -> Result<void> {
            progress.report(ProgressPhase::publishing, copy_bytes, copy_bytes, "Verifying carrier and publishing image",
                            true);
            if (auto bound_ok = verify_read_bound(**connection); !bound_ok)
                return bound_ok;
            if (compute_sha256) {
                auto done = hasher.finish();
                if (!done)
                    return std::unexpected(done.error());
                digest_hex = std::move(*done);
            }
            return {};
        };
        auto published = state_->sandbox->publish_file(*bound, reader, context.cancellation, before_commit);
        if (!published)
            return std::unexpected(published.error());
    } else {
        std::error_code ec;
        const auto existing_st = std::filesystem::symlink_status(loc->local_path, ec);
        if (!overwrite && !ec && (std::filesystem::exists(existing_st) || std::filesystem::is_symlink(existing_st)))
            return std::unexpected(Error{"output_exists", "Destination file already exists"});
        auto pub = axk::detail::TemporaryPublication::create(loc->local_path);
        if (!pub)
            return std::unexpected(Error{"publication_failed", pub.error().message});
        const std::size_t chunk_cap = std::max<std::size_t>(
            target->sector_size, (transfer_chunk_bytes / target->sector_size) * target->sector_size);
        std::vector<std::byte> buffer(static_cast<std::size_t>(std::min<std::uint64_t>(chunk_cap, copy_bytes)));
        std::uint64_t offset = 0U;
        while (offset < copy_bytes) {
            if (context.cancellation.is_cancelled()) {
                static_cast<void>(pub->discard());
                return std::unexpected(Error{"operation_cancelled", "Backup cancelled; partial output removed"});
            }
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), copy_bytes - offset));
            const auto slice = std::span{buffer}.first(count);
            if (auto read = (*connection)->device.transport->read_exact_at(target->offset + offset, slice); !read) {
                static_cast<void>(pub->discard());
                return std::unexpected(Error{"device_read_failed", read.error().message});
            }
            if (compute_sha256) {
                if (auto up = hasher.update(slice); !up) {
                    static_cast<void>(pub->discard());
                    return std::unexpected(up.error());
                }
            }
            if (auto app = pub->append(slice); !app) {
                static_cast<void>(pub->discard());
                return std::unexpected(Error{"publication_failed", app.error().message});
            }
            offset += count;
            progress.report(ProgressPhase::reading, offset, copy_bytes, "Reading physical media", offset == copy_bytes);
        }
        progress.report(ProgressPhase::publishing, copy_bytes, copy_bytes, "Flushing and publishing image", true);
        if (auto fl = pub->flush(); !fl) {
            static_cast<void>(pub->discard());
            return std::unexpected(Error{"publication_failed", fl.error().message});
        }
        if (auto bound = verify_read_bound(**connection); !bound) {
            static_cast<void>(pub->discard());
            return std::unexpected(bound.error());
        }
        if (context.cancellation.is_cancelled()) {
            static_cast<void>(pub->discard());
            return std::unexpected(Error{"operation_cancelled", "Backup cancelled; partial output removed"});
        }
        if (compute_sha256) {
            auto done = hasher.finish();
            if (!done) {
                static_cast<void>(pub->discard());
                return std::unexpected(done.error());
            }
            digest_hex = std::move(*done);
        }
        const auto mode =
            overwrite ? axk::detail::PublicationMode::replace_existing : axk::detail::PublicationMode::create_only;
        if (auto published = pub->publish(mode); !published) {
            static_cast<void>(pub->discard());
            return std::unexpected(Error{"publication_failed", published.error().message});
        }
    }
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
    Json output_destination =
        loc->kind == ImageLocationKind::workspace_file
            ? Json{{"kind", "WORKSPACE_FILE"},
                   {"file",
                    {{"rootId", loc->workspace_file.root_id}, {"relativePath", loc->workspace_file.relative_path}}}}
            : Json{{"kind", "LOCAL_HOST_PATH"}, {"path", loc->display_path}};
    Json result{{"sessionId", session},
                {"targetId", target->id},
                {"scope", scope},
                {"bytesRead", copy_bytes},
                {"sectorCount", copy_bytes / target->sector_size},
                {"sectorSize", target->sector_size},
                {"durationMs", std::max<std::int64_t>(0, elapsed_ms)},
                {"destination", std::move(output_destination)}};
    if (digest_hex)
        result["sha256"] = *digest_hex;
    return result;
}

} // namespace axk::app
