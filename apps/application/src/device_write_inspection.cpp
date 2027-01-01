#include "device_image_transfer_internal.hpp"
#include "device_write_safety_rules.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "axklib/application/secure_random.hpp"

namespace axk::app {
using namespace transfer_detail;
using device_detail::require_device_write_safe;
using format_detail::require_fresh;

Result<DeviceImageTransferService::Json> DeviceImageTransferService::inspect_write(const Json &input,
                                                                                   const OperationContext &context) {
    std::string session;
    std::string target_id;
    Json source_json;
    try {
        session = input.at("sessionId").get<std::string>();
        target_id = input.at("targetId").get<std::string>();
        source_json = input.at("source");
    } catch (const Json::exception &) {
        return std::unexpected(Error{"invalid_request", "Image write inspection request is malformed"});
    }
    auto connection = state_->devices.implementation_->owned(session, context.owner_id);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock io{(*connection)->io};
    if ((*connection).use_count() > 2U)
        return std::unexpected(
            Error{"device_busy", "Eject the current device workspace before preparing an image write"});
    if (auto fresh = require_fresh(**connection); !fresh)
        return std::unexpected(fresh.error());
    const auto *target = find_target(**connection, target_id);
    if (!target)
        return std::unexpected(Error{"device_target_missing", "Select a current device target"});

    auto source_loc = parse_image_location(source_json, state_->allow_local_host_paths, context.owner_id, true);
    if (!source_loc)
        return std::unexpected(source_loc.error());
    auto opened_source = open_image_source(*source_loc, state_->sandbox, context.cancellation);
    if (!opened_source)
        return std::unexpected(opened_source.error());

    {
        const std::scoped_lock store{state_->mutex};
        if (auto old = state_->write_plans.find(session); old != state_->write_plans.end())
            old->second->revoked = true;
        state_->write_inspections.erase(session);
    }

    auto inspected = (*connection)->device.transport->inspect_write_safety();
    if (!inspected)
        return std::unexpected(inspected.error());
    if (context.progress)
        context.progress->report({ProgressPhase::reading, 0U, {}, "Inspecting source image and target device", {}});

    auto source_info = classify_source_image(opened_source->reader, source_loc->display_path, target->sector_size,
                                             context.cancellation);
    if (!source_info)
        return std::unexpected(source_info.error());

    auto contents = inspect_contents(*(*connection)->device.transport, *target, context.cancellation);
    if (!contents)
        return std::unexpected(contents.error());

    auto token = secure_random_hex(16U);
    if (!token)
        return std::unexpected(token.error());

    auto evaluated = evaluate_device_write_safety(state_->devices, **connection, *target, *inspected, *contents,
                                                  "Writing images", "Raw image writing");
    auto &blocked = evaluated.blocked_reasons;
    auto &warnings = evaluated.warnings;

    const auto image_size = opened_source->fingerprint.size_bytes;
    if (image_size == 0U) {
        blocked.push_back("The selected source image file is empty.");
    } else {
        if (target->sector_size == 0U || (image_size % target->sector_size) != 0U) {
            blocked.push_back(std::format("Source image size ({} bytes) is not a multiple of the target sector size "
                                          "({} bytes).",
                                          image_size, target->sector_size));
        }
        if (image_size > target->size_bytes) {
            blocked.push_back(std::format("Source image ({} bytes) is larger than the selected target ({} bytes).",
                                          image_size, target->size_bytes));
        }
    }

    const auto write_bytes = std::min(image_size, target->size_bytes);
    const auto unused_tail = image_size <= target->size_bytes ? (target->size_bytes - image_size) : 0U;
    if (source_info->contains("warning"))
        warnings.push_back(source_info->at("warning").get<std::string>());
    if (unused_tail > 0U && image_size > 0U && image_size <= target->size_bytes) {
        warnings.push_back(std::format("Source image is smaller than the target capacity; {} trailing bytes beyond the "
                                       "image will remain untouched.",
                                       unused_tail));
    }

    Json mounts = Json::array();
    for (const auto &volume : inspected->mounted)
        mounts.push_back(host_volume_json(volume));
    Json detected = Json::array();
    for (const auto &entry : contents->contents) {
        detected.push_back({{"kind", entry.kind},
                            {"type", entry.type},
                            {"label", entry.label},
                            {"offsetBytes", entry.offset},
                            {"sizeBytes", entry.size},
                            {"validation", entry.validated ? "STRUCTURE_VALIDATED" : "SIGNATURE_ONLY"}});
    }

    auto candidate = (*connection)->device.candidate;
    candidate.identity = inspected->identity;
    Json wire{{"inspectionToken", *token},
              {"sessionId", session},
              {"candidate", candidate_json(candidate)},
              {"target", target_json(*target, candidate)},
              {"sourceImage", *source_info},
              {"contents", std::move(detected)},
              {"mountedVolumes", std::move(mounts)},
              {"warnings", std::move(warnings)},
              {"blockedReasons", std::move(blocked)},
              {"complete", inspected->complete && contents->complete},
              {"writeBytes", write_bytes},
              {"unusedTailBytes", unused_tail},
              {"confirmationText", device_confirmation(candidate, *target, "WRITE")}};

    auto record = std::make_shared<WriteInspection>(
        WriteInspection{*token, context.owner_id, session, *target, *inspected, *connection, std::move(*contents),
                        *source_loc, opened_source->fingerprint, wire, state_->now() + std::chrono::minutes{15}});
    const std::scoped_lock store{state_->mutex};
    state_->prune();
    if (state_->write_inspections.size() >= 8U && !state_->write_inspections.contains(session))
        return std::unexpected(Error{"device_plan_capacity", "Close an unused device write inspection first"});
    state_->write_inspections[session] = std::move(record);
    return wire;
}

Result<DeviceImageTransferService::Json> DeviceImageTransferService::plan_write(const Json &input,
                                                                                const OperationContext &context) {
    std::string session;
    std::string inspection_token;
    bool verify_readback = true;
    try {
        session = input.at("sessionId").get<std::string>();
        inspection_token = input.at("inspectionToken").get<std::string>();
        verify_readback = input.value("verifyReadback", true);
    } catch (const Json::exception &) {
        return std::unexpected(Error{"invalid_request", "Image write plan request is malformed"});
    }
    auto connection = state_->devices.implementation_->owned(session, context.owner_id);
    if (!connection)
        return std::unexpected(connection.error());
    const std::scoped_lock io{(*connection)->io};
    if ((*connection).use_count() > 2U)
        return std::unexpected(
            Error{"device_busy", "Eject the current device workspace before planning an image write"});
    if (auto fresh = require_fresh(**connection); !fresh)
        return std::unexpected(fresh.error());

    std::shared_ptr<WriteInspection> inspected;
    {
        const std::scoped_lock store{state_->mutex};
        state_->prune();
        const auto found = state_->write_inspections.find(session);
        if (found == state_->write_inspections.end() || found->second->owner != context.owner_id ||
            found->second->token != inspection_token)
            return std::unexpected(Error{"device_inspection_stale", "Inspect the selected device and image again"});
        inspected = found->second;
        if (!inspected->wire.at("blockedReasons").empty())
            return std::unexpected(Error{"device_write_blocked", "Resolve the device safety warnings before writing"});
    }

    auto safety = (*connection)->device.transport->inspect_write_safety();
    if (!safety)
        return std::unexpected(safety.error());
    if (auto safe = require_device_write_safe(*safety, "device_write_blocked", "image writing"); !safe)
        return std::unexpected(safe.error());
    if (safety->membership != inspected->safety.membership ||
        safety->identity.device_path != inspected->safety.identity.device_path)
        return std::unexpected(
            Error{"device_inspection_stale", "Device safety state changed; inspect the device again"});

    auto opened_source = open_image_source(inspected->source_location, state_->sandbox, context.cancellation);
    if (!opened_source)
        return std::unexpected(opened_source.error());
    if (auto same = verify_source_unchanged(*opened_source, inspected->source_fingerprint, context.cancellation); !same)
        return std::unexpected(same.error());

    const auto write_bytes = inspected->source_fingerprint.size_bytes;
    if (write_bytes == 0U || write_bytes > inspected->target.size_bytes ||
        (write_bytes % inspected->target.sector_size) != 0U)
        return std::unexpected(Error{"device_write_blocked", "Source image no longer fits the selected target"});

    if (auto checked = verify_physical_guards(**connection, inspected->contents.guards, 0U, {}, context.cancellation);
        !checked)
        return std::unexpected(checked.error());
    auto guards = read_write_boundary_guards(**connection, inspected->target, write_bytes, inspected->contents.guards,
                                             context.cancellation);
    if (!guards)
        return std::unexpected(guards.error());

    auto token = secure_random_hex(16U);
    if (!token)
        return std::unexpected(token.error());
    auto plan =
        std::make_shared<WritePlan>(WritePlan{*token, inspected, std::move(*guards), write_bytes, verify_readback,
                                              state_->now() + std::chrono::minutes{15}, false, false});
    {
        const std::scoped_lock store{state_->mutex};
        if (auto old = state_->write_plans.find(session); old != state_->write_plans.end())
            old->second->revoked = true;
        state_->write_plans[session] = plan;
    }
    return Json{{"planToken", *token},
                {"inspection", inspected->wire},
                {"verifyReadback", verify_readback},
                {"nonJournaledWarning", true},
                {"expiresInSeconds", 900U}};
}

Result<std::vector<PathAccess>>
DeviceImageTransferService::write_plan_path_accesses(const Json &input, const OperationContext &context) const {
    std::vector<PathAccess> accesses;
    std::string session;
    std::string inspection_token;
    try {
        session = input.at("sessionId").get<std::string>();
        inspection_token = input.at("inspectionToken").get<std::string>();
    } catch (const Json::exception &) {
        return accesses;
    }
    const std::scoped_lock store{state_->mutex};
    const auto found = state_->write_inspections.find(session);
    if (found != state_->write_inspections.end() && found->second->owner == context.owner_id &&
        found->second->token == inspection_token &&
        found->second->source_location.kind == ImageLocationKind::workspace_file) {
        accesses.push_back({found->second->source_location.workspace_file, PathAccessMode::shared});
    }
    return accesses;
}

Result<std::vector<PathAccess>>
DeviceImageTransferService::write_start_path_accesses(const Json &input, const OperationContext &context) const {
    std::vector<PathAccess> accesses;
    std::string session;
    std::string plan_token;
    try {
        session = input.at("sessionId").get<std::string>();
        plan_token = input.at("planToken").get<std::string>();
    } catch (const Json::exception &) {
        return accesses;
    }
    const std::scoped_lock store{state_->mutex};
    const auto found = state_->write_plans.find(session);
    if (found != state_->write_plans.end() && found->second->inspection->owner == context.owner_id &&
        found->second->token == plan_token &&
        found->second->inspection->source_location.kind == ImageLocationKind::workspace_file) {
        accesses.push_back({found->second->inspection->source_location.workspace_file, PathAccessMode::shared});
    }
    return accesses;
}

} // namespace axk::app
