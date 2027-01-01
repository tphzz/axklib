#include "device_sessions_internal.hpp"
#include "read_diagnostics.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <string_view>

#include "axklib/application/secure_random.hpp"
#include "private_storage.hpp"

namespace axk::app {
namespace {

DeviceSessionSummary summary(const device_detail::Connection &connection) {
    auto targets = connection.device.targets;
    for (auto &target : targets) {
        if (const auto blocked = connection.write_block_reasons.find(target.id);
            blocked != connection.write_block_reasons.end() && !blocked->second.empty()) {
            target.read_only = true;
            if (std::ranges::find(target.notices, blocked->second) == target.notices.end())
                target.notices.push_back(blocked->second);
        }
    }
    return {connection.id, connection.device.candidate, std::move(targets), !connection.authorized_target.empty(),
            connection.invalidated};
}

Result<void> require_target_geometry(const device_detail::Connection &connection,
                                     const DeviceTargetDescription *target) {
    if (connection.invalidated)
        return std::unexpected(Error{"device_disconnected", "device session is invalidated; select it again"});
    if (!target)
        return std::unexpected(Error{"device_target_missing", "device target is unavailable"});
    if (target->size_bytes == 0U || target->offset > connection.device.transport->size() ||
        target->size_bytes > connection.device.transport->size() - target->offset ||
        target->offset % connection.device.transport->sector_size() != 0U ||
        target->size_bytes % connection.device.transport->sector_size() != 0U)
        return std::unexpected(Error{"device_layout_invalid", "device target geometry is invalid"});
    return {};
}

Result<void> require_target(const device_detail::Connection &connection, const DeviceTargetDescription *target) {
    if (auto geometry = require_target_geometry(connection, target); !geometry)
        return geometry;
    return device_detail::verify_bound(connection);
}

} // namespace

DeviceSessionManager::DeviceSessionManager(std::filesystem::path directory, bool enabled, bool allow_writes,
                                           std::shared_ptr<DeviceProvider> provider)
    : implementation_(std::make_unique<Implementation>()) {
    implementation_->directory = std::move(directory);
    implementation_->provider = provider ? std::move(provider) : native_device_provider();
    implementation_->enabled = enabled && implementation_->provider->available();
    implementation_->allow_writes = allow_writes;
    if (implementation_->enabled) {
        implementation_->ready = detail::prepare_private_directory(implementation_->directory).has_value();
        if (implementation_->ready)
            implementation_->ready =
                detail::prepare_private_directory(implementation_->directory / "operations").has_value();
    }
}
DeviceSessionManager::~DeviceSessionManager() = default;
bool DeviceSessionManager::enabled() const noexcept { return implementation_->enabled && implementation_->ready; }
bool DeviceSessionManager::writes_supported() const noexcept { return enabled() && implementation_->allow_writes; }
bool DeviceSessionManager::formatting_supported() const noexcept {
    return writes_supported() && implementation_->provider && implementation_->provider->formatting_supported();
}
std::optional<std::string> DeviceSessionManager::formatting_unavailable_reason() const {
    if (!enabled())
        return "Device access is disabled for this server.";
    if (!implementation_->allow_writes)
        return "Device writing is not qualified on this host platform.";
    if (!implementation_->provider || !implementation_->provider->formatting_supported()) {
        if (implementation_->provider) {
            if (auto reason = implementation_->provider->formatting_unavailable_reason())
                return reason;
        }
        return "Device formatting is unavailable on this host platform.";
    }
    return std::nullopt;
}
void DeviceSessionManager::set_idle_image_reaper(std::function<void()> reaper) {
    const std::scoped_lock lock{implementation_->mutex};
    implementation_->idle_image_reaper = std::move(reaper);
}

Result<std::shared_ptr<device_detail::Connection>>
DeviceSessionManager::Implementation::owned(std::string_view id, std::string_view owner) const {
    const std::scoped_lock lock{mutex};
    const auto found = sessions.find(id);
    if (!enabled || !ready || owner.empty() || found == sessions.end() || found->second->owner != owner)
        return std::unexpected(Error{"device_session_missing", "owned device session is unavailable"});
    return found->second;
}

Result<std::vector<DeviceCandidate>> DeviceSessionManager::list(std::string_view owner) {
    if (!enabled() || owner.empty())
        return std::unexpected(Error{"devices_unavailable", "device access is disabled for this server"});
    // Keep implementation_->mutex as a leaf lock: never hold it across OS/USB enumeration.
    auto candidates = implementation_->provider->list();
    if (!candidates)
        return candidates;
    const std::scoped_lock lock{implementation_->mutex};
    auto &owned = implementation_->candidates[std::string{owner}];
    owned.clear();
    for (const auto &candidate : *candidates)
        owned.emplace(candidate.id);
    return candidates;
}

Result<DeviceSessionSummary> DeviceSessionManager::connect(std::string_view candidate_id, std::string_view owner,
                                                           std::string_view layout, std::string_view xml) {
    if (!enabled() || owner.empty())
        return std::unexpected(Error{"devices_unavailable", "device access is disabled for this server"});
    std::function<void()> reaper;
    {
        const std::scoped_lock lock{implementation_->mutex};
        reaper = implementation_->idle_image_reaper;
    }
    if (reaper)
        reaper();
    const auto expected_carrier = implementation_->provider->carrier_identity_for_candidate(candidate_id);
    std::shared_ptr<device_detail::Connection> reclaimed;
    struct PendingConnectGuard {
        Implementation *impl{};
        bool active{};
        ~PendingConnectGuard() {
            if (!active || !impl)
                return;
            const std::scoped_lock lock{impl->mutex};
            if (impl->pending_connects > 0U)
                --impl->pending_connects;
        }
    } pending_guard{implementation_.get(), false};
    {
        const std::scoped_lock lock{implementation_->mutex};
        const auto candidates = implementation_->candidates.find(owner);
        if (candidates == implementation_->candidates.end() || !candidates->second.contains(std::string{candidate_id}))
            return std::unexpected(Error{"device_selection_stale", "refresh the device list and select again"});
        // Reclaim an orphaned same-owner session for this candidate/carrier when nothing references it
        // (use_count() == 1 proves no ImageSession, active Mutation, format Lease, or concurrent owned() exists).
        for (auto it = implementation_->sessions.begin(); it != implementation_->sessions.end(); ++it) {
            auto &existing = it->second;
            if (existing->owner != owner || existing.use_count() != 1)
                continue;
            const bool same_candidate = existing->device.candidate.id == candidate_id;
            const bool same_carrier = expected_carrier && existing->device.transport &&
                                      existing->device.transport->carrier_identity() == *expected_carrier;
            if (!same_candidate && !same_carrier)
                continue;
            const std::unique_lock io_lock{existing->io, std::try_to_lock};
            if (!io_lock || existing->mutation_active || existing->backup_active ||
                !existing->initialization_operation.empty())
                continue;
            reclaimed = std::move(existing);
            implementation_->sessions.erase(it);
            break;
        }
        if (implementation_->sessions.size() + implementation_->pending_connects >= 8U)
            return std::unexpected(Error{"device_capacity_exhausted", "close an owned device before opening another"});
        ++implementation_->pending_connects;
        pending_guard.active = true;
    }
    // Destroy any reclaimed orphaned connection outside mutex so its carrier lease & OS handles close first.
    reclaimed.reset();

    auto connected = implementation_->provider->connect(candidate_id, layout, xml);
    if (!connected)
        return std::unexpected(connected.error());
    if (!connected->transport || connected->transport->carrier_identity().empty() ||
        connected->transport->sector_size() == 0U)
        return std::unexpected(Error{"device_identity_unavailable", "device carrier identity is unavailable"});
    auto id = secure_random_hex(16U);
    if (!id)
        return std::unexpected(id.error());
    auto connection = std::make_shared<device_detail::Connection>();
    connection->id = *id;
    connection->owner = owner;
    connection->device = std::move(*connected);
    for (const auto &target : connection->device.targets) {
        if (auto checked = require_target_geometry(*connection, &target); !checked)
            return std::unexpected(checked.error());
    }
    if (auto bound = device_detail::verify_bound(*connection); !bound)
        return std::unexpected(bound.error());
    {
        const std::scoped_lock lock{implementation_->mutex};
        for (const auto &[existing_id, existing] : implementation_->sessions) {
            static_cast<void>(existing_id);
            if (existing->device.transport->carrier_identity() == connection->device.transport->carrier_identity())
                return std::unexpected(Error{"device_busy", "another session already owns this USB carrier"});
        }
        implementation_->sessions.emplace(connection->id, connection);
        if (implementation_->pending_connects > 0U)
            --implementation_->pending_connects;
        pending_guard.active = false;
    }
    return summary(*connection);
}

Result<DeviceSessionSummary> DeviceSessionManager::status(std::string_view id, std::string_view owner) const {
    auto connection = implementation_->owned(id, owner);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock lock{(*connection)->io};
    if (!device_detail::verify_read_bound(**connection)) {
        (*connection)->invalidated = true;
        (*connection)->authorized_target.clear();
    }
    return summary(**connection);
}

Result<DeviceSessionSummary> DeviceSessionManager::status_snapshot(std::string_view id, std::string_view owner) const {
    auto connection = implementation_->owned(id, owner);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock lock{(*connection)->io};
    return summary(**connection);
}

Result<void> DeviceSessionManager::close(std::string_view id, std::string_view owner) {
    std::function<void()> reaper;
    {
        const std::scoped_lock lock{implementation_->mutex};
        reaper = implementation_->idle_image_reaper;
    }
    if (reaper)
        reaper();
    std::shared_ptr<device_detail::Connection> released;
    {
        const std::scoped_lock lock{implementation_->mutex};
        const auto found = implementation_->sessions.find(id);
        if (found == implementation_->sessions.end() || found->second->owner != owner)
            return std::unexpected(Error{"device_session_missing", "owned device session is unavailable"});
        if (found->second.use_count() > 1)
            return std::unexpected(Error{"device_busy", "close device image sessions before releasing the device"});
        released = std::move(found->second);
        implementation_->sessions.erase(found);
    }
    released.reset();
    return {};
}

Result<void> DeviceSessionManager::authorize_writes(std::string_view id, std::string_view target_id,
                                                    std::string_view owner, bool acknowledged,
                                                    const CancellationToken &cancellation, ProgressSink *progress) {
    if (!writes_supported() || !acknowledged)
        return std::unexpected(Error{"device_write_authorization_required",
                                     "write support and exclusive sampler/host use acknowledgement are required"});
    auto connection = implementation_->owned(id, owner);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock lock{(*connection)->io};
    const auto *target = device_detail::find_target(**connection, target_id);
    if (auto checked = require_target(**connection, target); !checked)
        return checked;
    if (!(*connection)->initialization_operation.empty() || (*connection)->backup_active)
        return std::unexpected(Error{"device_busy", "Another device operation owns this carrier"});
    if (const auto blocked = (*connection)->write_block_reasons.find(target->id);
        blocked != (*connection)->write_block_reasons.end() && !blocked->second.empty()) {
        std::string_view detail = blocked->second;
        constexpr std::string_view ro_prefix{"Read-only: "};
        if (detail.starts_with(ro_prefix))
            detail.remove_prefix(ro_prefix.size());
        return std::unexpected(
            Error{"device_read_only",
                  std::format("Write access is unavailable for this target: {} Select Read only to inspect or export "
                              "surviving partitions.",
                              detail)});
    }
    if (target->read_only || target->sector_size != 512U || !(*connection)->metadata_guards.contains(target->id) ||
        !(*connection)->logical_sizes.contains(target->id))
        return std::unexpected(Error{"device_read_only", "open a supported SFS target before authorizing writes"});
    if (auto checked = device_detail::verify_guards(
            **connection, *target, (*connection)->metadata_guards.at(target->id), {}, cancellation, progress);
        !checked)
        return checked;
    if (progress)
        progress->report({ProgressPhase::opening, 0U, std::nullopt, "Requesting write permission", {}});
    if (const auto active = cancellation.check(); !active)
        return std::unexpected(Error{"operation_cancelled", active.error().message});
    if (auto authorized = (*connection)->device.transport->authorize_writes(); !authorized) {
        if ((*connection)->device.transport->invalidated())
            (*connection)->invalidated = true;
        return authorized;
    }
    if (auto checked =
            device_detail::verify_guards(**connection, *target, (*connection)->metadata_guards.at(target->id), {},
                                         cancellation, progress, "Verifying write access");
        !checked) {
        (*connection)->invalidated = true;
        return checked;
    }
    (*connection)->authorized_target = target->id;
    return {};
}

Result<OpenedDeviceSource> DeviceSessionManager::open_source(std::string_view id, std::string_view target_id,
                                                             std::string_view owner,
                                                             const CancellationToken &cancellation) {
    auto connection = implementation_->owned(id, owner);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock lock{(*connection)->io};
    const auto *target = device_detail::find_target(**connection, target_id);
    if (auto checked = require_target(**connection, target); !checked)
        return std::unexpected(checked.error());
    if (!(*connection)->initialization_operation.empty() || (*connection)->backup_active)
        return std::unexpected(Error{"device_busy", "Another device operation owns this carrier"});
    auto prepared = device_detail::prepare_source(*connection, *target, cancellation);
    if (!prepared)
        return std::unexpected(prepared.error());
    if (prepared->write_block_reason && !prepared->write_block_reason->empty()) {
        (*connection)->write_block_reasons[target->id] = *prepared->write_block_reason;
        if ((*connection)->authorized_target == target->id)
            (*connection)->authorized_target.clear();
    }
    auto source = std::move(prepared->source);
    return OpenedDeviceSource{
        source,
        [value = *connection, revision = (*connection)->revision]() -> Result<void> {
            std::unique_lock access{value->io, std::defer_lock};
            {
                const ReadDiagnosticTimer wait{ReadMetric::connection_wait};
                access.lock();
            }
            if (value->invalidated || value->revision != revision)
                return std::unexpected(
                    Error{"device_disconnected", "device session is invalidated or its revision changed"});
            auto checked = device_detail::verify_read_bound(*value);
            if (!checked) {
                value->invalidated = true;
                value->authorized_target.clear();
            }
            return checked;
        },
        [source](const CancellationToken &seal_cancellation, ProgressSink *progress) {
            return source->seal(seal_cancellation, progress);
        },
        std::format("{}:{}", id, (*connection)->revision),
        [value = *connection, target_id_copy = target->id](std::string reason) {
            const std::scoped_lock guard_lock{value->io};
            if (!reason.empty())
                value->write_block_reasons[target_id_copy] = std::move(reason);
            if (value->authorized_target == target_id_copy)
                value->authorized_target.clear();
        }};
}

Result<std::shared_ptr<MutationTarget>> DeviceSessionManager::begin_mutation(std::string_view id,
                                                                             std::string_view target_id,
                                                                             std::string_view owner,
                                                                             std::string_view operation_id) {
    auto connection = implementation_->owned(id, owner);
    if (!connection)
        return std::unexpected(connection.error());
    std::unique_lock lock{(*connection)->io};
    const auto *target = device_detail::find_target(**connection, target_id);
    if (auto checked = require_target(**connection, target); !checked)
        return std::unexpected(checked.error());
    if (!writes_supported() || (*connection)->authorized_target != target_id || target->read_only ||
        (*connection)->write_block_reasons.contains(target->id))
        return std::unexpected(
            Error{"device_write_authorization_required", "authorize writes for this owned target first"});
    if ((*connection)->mutation_active || (*connection)->backup_active ||
        !(*connection)->initialization_operation.empty())
        return std::unexpected(Error{"device_busy", "a device operation is already active"});
    if (operation_id.empty() || operation_id.size() > 128U)
        return std::unexpected(
            Error{"device_operation_identity_required", "a known operation identity is required before writing"});
    const auto key = std::format("{}:{}", owner, operation_id);
    const auto directory = implementation_->directory / "operations" /
                           *device_detail::digest(std::as_bytes(std::span{key.data(), key.size()}));
    std::unique_lock admission{implementation_->operation_admission};
    device_detail::prune_terminal_operations(implementation_->directory / "operations");
    if (auto clear = device_detail::require_clear_carrier(implementation_->directory / "operations",
                                                          device_detail::carrier_fence(**connection));
        !clear)
        return std::unexpected(clear.error());
    std::error_code error;
    if (std::filesystem::exists(directory, error) || error)
        return std::unexpected(
            Error{"device_operation_exists", "operation identity already exists; check status, do not resubmit"});
    auto operations = this->operations(owner);
    if (!operations)
        return std::unexpected(operations.error());
    if (operations->size() >= 4096U)
        return std::unexpected(Error{"device_operation_capacity", "device operation status retention is full"});
    for (const auto &operation : *operations) {
        if (operation.target_identity == device_detail::target_identity(**connection, *target) &&
            (operation.state == "recovery_required" || operation.state == "prepared"))
            return std::unexpected(
                Error{"device_recovery_required", "resolve the pending device operation before writing"});
    }
    if (auto prepared = detail::prepare_private_directory(directory); !prepared)
        return std::unexpected(prepared.error());
    const device_detail::Json record{{"operationId", operation_id},
                                     {"kind", "edit"},
                                     {"claimPolicy", "ordinary"},
                                     {"carrierFence", device_detail::carrier_fence(**connection)},
                                     {"owner", owner},
                                     {"state", "no_write"},
                                     {"updatedAt", device_detail::operation_timestamp_ms()},
                                     {"model", (*connection)->device.candidate.model},
                                     {"serial", (*connection)->device.candidate.serial},
                                     {"targetLabel", target->label},
                                     {"targetSize", target->size_bytes},
                                     {"operationSize", (*connection)->logical_sizes.at(target->id)},
                                     {"targetOffset", target->offset},
                                     {"targetSectorSize", target->sector_size},
                                     {"identity", device_detail::target_identity(**connection, *target)}};
    if (auto saved = device_detail::save_json(directory / "operation.json", record, true); !saved)
        return std::unexpected(saved.error());
    auto active_ops = implementation_->active_operations;
    auto active_guard = std::make_shared<device_detail::ActiveOperationGuard>();
    {
        const std::scoped_lock active_lock{active_ops->mutex};
        if (active_ops->keys.contains(key))
            return std::unexpected(Error{"device_busy", "a device operation with this id is already running"});
        active_ops->keys.insert(key);
        *active_guard = device_detail::ActiveOperationGuard{active_ops, key};
    }
    admission.unlock();
    auto mutation = std::make_shared<device_detail::Mutation>(
        *connection, *target, std::string{operation_id}, directory, false, (*connection)->logical_sizes.at(target->id),
        [active_guard]() noexcept { active_guard->release(); });
    if (auto verified = mutation->verify_unchanged(); !verified)
        return std::unexpected(verified.error());
    return mutation;
}
} // namespace axk::app
