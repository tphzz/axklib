#include "device_image_transfer_internal.hpp"
#include "device_write_safety_rules.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "private_storage.hpp"

namespace axk::app {
using namespace transfer_detail;
using device_detail::require_device_write_safe;
using format_detail::require_fresh;

Result<std::shared_ptr<void>> DeviceImageTransferService::admit_write(const Json &input,
                                                                      const OperationContext &context) {
    std::string session;
    std::string plan_token;
    std::string confirmation_text;
    bool exclusive_ack{};
    bool data_loss_ack{};
    bool non_journaled_ack{};
    try {
        session = input.at("sessionId").get<std::string>();
        plan_token = input.at("planToken").get<std::string>();
        confirmation_text = input.at("confirmationText").get<std::string>();
        exclusive_ack = input.at("exclusiveUseAcknowledged").get<bool>();
        data_loss_ack = input.at("dataLossAcknowledged").get<bool>();
        non_journaled_ack = input.at("nonJournaledAcknowledged").get<bool>();
    } catch (const Json::exception &) {
        return std::unexpected(Error{"invalid_request", "Image write confirmation request is malformed"});
    }
    if (!state_->devices.writes_supported() || context.mutation_id.empty() || context.mutation_id.size() > 128U ||
        !exclusive_ack || !data_loss_ack || !non_journaled_ack) {
        return std::unexpected(Error{
            "device_write_confirmation",
            "Explicit exclusive-use, data-loss, non-journaled overwrite consent, and an operation id are required"});
    }
    auto connection = state_->devices.implementation_->owned(session, context.owner_id);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock io{(*connection)->io};
    if ((*connection).use_count() > 2U)
        return std::unexpected(Error{"device_busy", "Eject device image sessions before writing"});
    if (auto fresh = require_fresh(**connection); !fresh)
        return std::unexpected(fresh.error());

    const std::scoped_lock store{state_->mutex};
    const auto found = state_->write_plans.find(session);
    if (found == state_->write_plans.end() || found->second->token != plan_token)
        return std::unexpected(Error{"device_plan_stale", "Review the selected image and device again"});
    const auto plan = found->second;
    if (plan->inspection->owner != context.owner_id || plan->expires <= state_->now() || plan->consumed ||
        plan->revoked || plan->inspection->connection.lock() != *connection ||
        confirmation_text != plan->inspection->wire.at("confirmationText").get<std::string>()) {
        return std::unexpected(
            Error{"device_write_confirmation", "The reviewed device or typed confirmation is stale or incorrect"});
    }
    const auto *target = find_target(**connection, plan->inspection->target.id);
    if (!target || target->read_only || target->sector_size != 512U ||
        target->offset != plan->inspection->target.offset || target->size_bytes != plan->inspection->target.size_bytes)
        return std::unexpected(Error{"device_changed", "The reviewed target geometry changed"});
    if (auto safe = require_device_write_safe(plan->inspection->safety, "device_write_blocked", "image writing"); !safe)
        return std::unexpected(safe.error());

    auto &implementation = *state_->devices.implementation_;
    const std::scoped_lock admission{implementation.operation_admission};
    prune_terminal_operations(implementation.directory / "operations");
    const auto fence = carrier_fence(**connection);
    if (auto clear = require_clear_carrier(implementation.directory / "operations", fence); !clear)
        return std::unexpected(clear.error());

    const auto key = context.owner_id + ':' + context.mutation_id;
    auto op_hash = digest(std::as_bytes(std::span{key.data(), key.size()}));
    if (!op_hash)
        return std::unexpected(op_hash.error());
    const auto directory = implementation.directory / "operations" / *op_hash;
    std::error_code error;
    if (std::filesystem::exists(directory, error) || error)
        return std::unexpected(
            Error{"device_operation_exists", "Check the existing operation status; do not resubmit"});
    if (auto created = detail::prepare_private_directory(directory); !created)
        return std::unexpected(created.error());

    // Lightweight durable carrier fence — intentionally NO .axkjournal rollback journal.
    Json record{{"owner", context.owner_id},
                {"operationId", context.mutation_id},
                {"kind", "write_image"},
                {"journaled", false},
                {"claimPolicy", "require_unmounted"},
                {"state", "no_write"},
                {"fenced", false},
                {"bytesWritten", std::uint64_t{0U}},
                {"updatedAt", operation_timestamp_ms()},
                {"carrierFence", fence},
                {"recoveryMembership", plan->inspection->safety.recovery_membership},
                {"model", (*connection)->device.candidate.model},
                {"serial", (*connection)->device.candidate.serial},
                {"targetLabel", target->label},
                {"targetSize", target->size_bytes},
                {"targetOffset", target->offset},
                {"targetSectorSize", target->sector_size},
                {"operationSize", plan->write_bytes},
                {"identity", target_identity(**connection, *target)}};
    if (auto saved = save_json(directory / "operation.json", record, true); !saved)
        return std::unexpected(saved.error());

    auto active_ops = implementation.active_operations;
    auto active_guard = std::make_shared<ActiveOperationGuard>();
    {
        const std::scoped_lock active_lock{active_ops->mutex};
        if (active_ops->keys.contains(key))
            return std::unexpected(Error{"device_busy", "A device operation with this id is already running"});
        active_ops->keys.insert(key);
        *active_guard = ActiveOperationGuard{active_ops, key};
    }

    auto lease = std::make_shared<WriteLease>();
    lease->connection = *connection;
    lease->plan = plan;
    lease->operation = context.mutation_id;
    lease->directory = directory;
    const auto retained = *connection;
    const auto operation = context.mutation_id;
    const std::weak_ptr<State> weak_state = state_;
    lease->release = [retained, operation, directory, active_guard, weak_state]() noexcept {
        {
            const std::scoped_lock lock{retained->io};
            try {
                if (auto alive = weak_state.lock()) {
                    const std::scoped_lock admission_lock{alive->devices.implementation_->operation_admission};
                    auto retained_record = load_json(directory / "operation.json");
                    if (retained_record && retained_record->value("state", "") == "no_write") {
                        (*retained_record)["fenced"] = true;
                        (*retained_record)["updatedAt"] = operation_timestamp_ms();
                        static_cast<void>(save_json(directory / "operation.json", *retained_record, false));
                    }
                }
            } catch (...) {
            }
            retained->invalidated = true;
            retained->authorized_target.clear();
            retained->metadata_guards.clear();
            retained->logical_sizes.clear();
            if (retained->initialization_operation == operation)
                retained->initialization_operation.clear();
        }
        active_guard->release();
    };

    state_->pending_writes[key] = lease;
    plan->consumed = true;
    (*connection)->initialization_operation = context.mutation_id;
    return std::static_pointer_cast<void>(lease);
}

Result<DeviceImageTransferService::Json> DeviceImageTransferService::execute_write(const Json &,
                                                                                   const OperationContext &context) {
    const auto started = Clock::now();
    std::shared_ptr<WriteLease> lease;
    {
        const std::scoped_lock store{state_->mutex};
        const auto found = state_->pending_writes.find(context.owner_id + ':' + context.mutation_id);
        if (found != state_->pending_writes.end())
            lease = found->second.lock();
    }
    if (!lease)
        return std::unexpected(Error{"device_write_admission", "No admitted image write operation owns this request"});

    auto connection = lease->connection;
    const std::scoped_lock io{connection->io};
    const auto plan = lease->plan;
    const auto *target = find_target(*connection, plan->inspection->target.id);
    if (!target || connection->initialization_operation != context.mutation_id)
        return std::unexpected(Error{"device_changed", "The write target is no longer owned"});

    const auto update_record = [&](std::string_view state, bool fenced, std::uint64_t bytes_written,
                                   const std::optional<std::string> &sha256 = std::nullopt,
                                   std::optional<bool> verified = std::nullopt) -> Result<void> {
        const std::scoped_lock admission{state_->devices.implementation_->operation_admission};
        auto record = load_json(lease->directory / "operation.json");
        if (!record)
            return std::unexpected(record.error());
        (*record)["state"] = state;
        (*record)["fenced"] = fenced;
        (*record)["bytesWritten"] = bytes_written;
        (*record)["updatedAt"] = operation_timestamp_ms();
        if (sha256)
            (*record)["sha256"] = *sha256;
        if (verified)
            (*record)["verified"] = *verified;
        return save_json(lease->directory / "operation.json", *record, false);
    };

    const auto consent_unlocked = [&]() -> Result<void> {
        if (auto bound = verify_bound(*connection); !bound)
            return bound;
        auto record = load_json(lease->directory / "operation.json");
        if (!record || record->value("fenced", false) || record->value("state", "") != "no_write")
            return std::unexpected(Error{"device_operation_resolved", "This operation was fenced by status review"});
        if (plan->expires <= state_->now() || plan->revoked)
            return std::unexpected(Error{"device_plan_stale", "Write review expired before writing"});
        if (context.cancellation.is_cancelled())
            return std::unexpected(Error{"operation_cancelled", "Image write cancelled before modifying the device"});
        return {};
    };
    const auto consent = [&]() -> Result<void> {
        const std::scoped_lock admission{state_->devices.implementation_->operation_admission};
        return consent_unlocked();
    };

    if (auto checked = consent(); !checked)
        return std::unexpected(checked.error());
    auto opened_source = open_image_source(plan->inspection->source_location, state_->sandbox, context.cancellation);
    if (!opened_source)
        return std::unexpected(opened_source.error());
    if (auto same = verify_source_unchanged(*opened_source, plan->inspection->source_fingerprint, context.cancellation);
        !same)
        return std::unexpected(same.error());
    if (auto checked = verify_physical_guards(*connection, plan->guards, 0U, {}, context.cancellation); !checked)
        return std::unexpected(checked.error());

    if (context.progress) {
        context.progress->report(
            {ProgressPhase::opening, 0U, plan->write_bytes, "Requesting non-dismounting write access", {}});
    }
    if (auto claim = connection->device.transport->authorize_initialization(plan->inspection->safety); !claim)
        return std::unexpected(claim.error());
    if (auto checked = connection->device.transport->verify_initialization_claim(); !checked)
        return std::unexpected(checked.error());
    if (auto checked = verify_physical_guards(*connection, plan->guards, 0U, {}, context.cancellation); !checked)
        return std::unexpected(checked.error());

    // Atomically verify fence, consent, and fresh source fingerprint while transitioning no_write -> writing
    // under operation_admission so concurrent devices.resolve cannot race with the first sector write.
    {
        const std::scoped_lock admission{state_->devices.implementation_->operation_admission};
        if (auto checked = consent_unlocked(); !checked)
            return std::unexpected(checked.error());
        if (auto same =
                verify_source_unchanged(*opened_source, plan->inspection->source_fingerprint, context.cancellation);
            !same)
            return std::unexpected(same.error());
        auto record = load_json(lease->directory / "operation.json");
        if (!record)
            return std::unexpected(record.error());
        (*record)["state"] = "writing";
        (*record)["fenced"] = false;
        (*record)["bytesWritten"] = std::uint64_t{0U};
        (*record)["updatedAt"] = operation_timestamp_ms();
        if (auto marked = save_json(lease->directory / "operation.json", *record, false); !marked)
            return std::unexpected(marked.error());
    }

    StreamingSha256 write_hasher;
    if (auto init = write_hasher.init(); !init) {
        static_cast<void>(update_record("no_write", true, 0U));
        return std::unexpected(init.error());
    }

    TransferProgressThrottle progress{context.progress};
    const std::uint64_t total_bytes = plan->write_bytes;
    const std::size_t chunk_cap =
        std::max<std::size_t>(target->sector_size, (transfer_chunk_bytes / target->sector_size) * target->sector_size);
    std::vector<std::byte> buffer(static_cast<std::size_t>(std::min<std::uint64_t>(chunk_cap, total_bytes)));
    progress.report(ProgressPhase::writing, 0U, total_bytes, "Writing raw image", true);

    std::uint64_t bytes_written = 0U;
    while (bytes_written < total_bytes) {
        if (context.cancellation.is_cancelled()) {
            if (bytes_written == 0U) {
                static_cast<void>(update_record("no_write", true, 0U));
                return std::unexpected(
                    Error{"operation_cancelled", "Image write cancelled before modifying the device"});
            }
            static_cast<void>(connection->device.transport->flush());
            static_cast<void>(update_record("cancelled_partial", true, bytes_written));
            return std::unexpected(
                Error{"device_write_cancelled_partial",
                      std::format("Write cancelled after writing {} of {} bytes. Target is partially overwritten and "
                                  "previous contents cannot be restored automatically.",
                                  bytes_written, total_bytes)});
        }
        const auto count =
            static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), total_bytes - bytes_written));
        const auto slice = std::span{buffer}.first(count);
        if (auto read = opened_source->reader->read_exact_at(bytes_written, slice); !read) {
            if (bytes_written > 0U) {
                static_cast<void>(connection->device.transport->flush());
                static_cast<void>(update_record("failed_partial", true, bytes_written));
                return std::unexpected(
                    Error{"device_write_failed_partial",
                          std::format(
                              "Source read failed after writing {} of {} bytes ({}). Target is partially overwritten.",
                              bytes_written, total_bytes, read.error().message)});
            }
            static_cast<void>(update_record("no_write", true, 0U));
            return std::unexpected(Error{"io_failed", read.error().message});
        }
        if (auto up = write_hasher.update(slice); !up) {
            static_cast<void>(connection->device.transport->flush());
            static_cast<void>(update_record(bytes_written > 0U ? "failed_partial" : "no_write", true, bytes_written));
            return std::unexpected(up.error());
        }
        if (auto written = connection->device.transport->write_exact_at(target->offset + bytes_written, slice);
            !written) {
            static_cast<void>(connection->device.transport->flush());
            static_cast<void>(update_record("failed_partial", true, bytes_written));
            return std::unexpected(
                Error{"device_write_failed_partial",
                      std::format("Device write failed after {} of {} bytes ({}). Target may be partially overwritten.",
                                  bytes_written, total_bytes, written.error().message)});
        }
        bytes_written += count;
        progress.report(ProgressPhase::writing, bytes_written, total_bytes, "Writing raw image",
                        bytes_written == total_bytes);
    }

    if (auto flushed = connection->device.transport->flush(); !flushed) {
        static_cast<void>(update_record("failed_partial", true, bytes_written));
        return std::unexpected(
            Error{"device_write_failed_partial", std::format("Device cache flush failed after writing {} bytes ({}).",
                                                             bytes_written, flushed.error().message)});
    }
    if (auto checked = connection->device.transport->verify_initialization_claim(); !checked) {
        static_cast<void>(update_record("failed_partial", true, bytes_written));
        return std::unexpected(checked.error());
    }
    auto write_digest = write_hasher.finish();
    if (!write_digest) {
        static_cast<void>(update_record("failed_partial", true, bytes_written));
        return std::unexpected(write_digest.error());
    }

    bool verified = false;
    bool verification_cancelled = false;
    if (plan->verify_readback) {
        StreamingSha256 verify_hasher;
        if (auto init = verify_hasher.init(); !init) {
            static_cast<void>(update_record("failed_partial", true, bytes_written));
            return std::unexpected(init.error());
        }
        progress.report(ProgressPhase::validating, 0U, total_bytes, "Verifying written bytes (SHA-256)", true);
        std::uint64_t read_pos = 0U;
        while (read_pos < total_bytes) {
            if (context.cancellation.is_cancelled()) {
                verification_cancelled = true;
                break;
            }
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), total_bytes - read_pos));
            const auto slice = std::span{buffer}.first(count);
            if (auto read = connection->device.transport->read_exact_at(target->offset + read_pos, slice); !read) {
                static_cast<void>(update_record("failed_partial", true, bytes_written));
                return std::unexpected(Error{
                    "device_write_verification_failed",
                    std::format("Readback verification failed at byte {} ({}).", read_pos, read.error().message)});
            }
            if (auto up = verify_hasher.update(slice); !up) {
                static_cast<void>(update_record("failed_partial", true, bytes_written));
                return std::unexpected(up.error());
            }
            read_pos += count;
            progress.report(ProgressPhase::validating, read_pos, total_bytes, "Verifying written bytes (SHA-256)",
                            read_pos == total_bytes);
        }
        if (!verification_cancelled) {
            auto verify_digest = verify_hasher.finish();
            if (!verify_digest) {
                static_cast<void>(update_record("failed_partial", true, bytes_written));
                return std::unexpected(verify_digest.error());
            }
            if (*verify_digest != *write_digest) {
                static_cast<void>(update_record("failed_partial", true, bytes_written));
                return std::unexpected(
                    Error{"device_write_verification_failed",
                          "Written bytes read back from the device did not match the source image SHA-256 checksum."});
            }
            verified = true;
        }
    }

    if (auto done = update_record("committed", true, bytes_written, *write_digest, verified); !done)
        return std::unexpected(done.error());

    connection->write_block_reasons.erase(target->id);
    connection->metadata_guards.erase(target->id);
    connection->logical_sizes.erase(target->id);
    if (connection->authorized_target == target->id)
        connection->authorized_target.clear();

    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
    return Json{{"operationId", lease->operation},
                {"sessionId", connection->id},
                {"targetId", target->id},
                {"bytesWritten", bytes_written},
                {"sectorCount", bytes_written / target->sector_size},
                {"sectorSize", target->sector_size},
                {"unusedTailBytes", target->size_bytes - bytes_written},
                {"sha256", *write_digest},
                {"verified", verified},
                {"verificationCancelled", verification_cancelled},
                {"durationMs", std::max<std::int64_t>(0, elapsed_ms)}};
}

} // namespace axk::app
