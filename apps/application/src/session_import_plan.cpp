#include "session_import_plan.hpp"
#include "axklib/application/formats/a_series/session_read.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <utility>
#include <variant>

#include "axklib/application/secure_random.hpp"
#include "axklib/application/volume_capacity.hpp"
#include "axklib/capacity_admission_internal.hpp"
#include "axklib/package_import_planning.hpp"
#include "device_read_metrics.hpp"

namespace axk::app::package_operations_internal {
Result<Json> store_session_import_plan(const std::shared_ptr<SessionPackageOperationState> &state, const Json &input,
                                       const OperationContext &context,
                                       const axk::app::formats::a_series::SessionRead &session,
                                       const std::shared_ptr<const VerifiedPackageSet> &package_set,
                                       const std::optional<std::string> &replace_plan_token,
                                       Clock::time_point operation_started) {
    const auto parsed_identity = parse_session_identity(input);
    if (!parsed_identity)
        return std::unexpected(parsed_identity.error());
    const auto &identity = *parsed_identity;
    const auto capacity = capacity_policy(input);
    if (!capacity)
        return std::unexpected{capacity.error()};
    const auto diagnostic = [&](std::string_view phase, Clock::time_point started, const Json &details) {
        try {
            if (!context.diagnostic ||
                (context.diagnostic_enabled && !context.diagnostic_enabled(diagnostic_level::debug)))
                return;
            auto event = details;
            event["level"] = "debug";
            event["source"] = "filesystem";
            event["event"] = "package_import_plan_phase";
            event["requestId"] = context.request_id;
            event["phase"] = phase;
            event["durationMs"] = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
            context.diagnostic(event);
        } catch (...) {
        }
    };
    std::size_t package_object_count{};
    for (const auto &package : package_set->packages)
        package_object_count += package.nodes.size();
    auto preparation = prepare_session_import(input, package_set->packages, session.volume_scopes_by_id);
    if (!preparation)
        return std::unexpected(preparation.error());

    const auto planning_started = Clock::now();
    const auto debug_enabled =
        context.diagnostic && (!context.diagnostic_enabled || context.diagnostic_enabled(diagnostic_level::debug));
    const auto before_read_metrics =
        debug_enabled ? device_detail::device_read_metrics(session.reader.get()) : Json::object();
    const auto elapsed_ms = [](Clock::time_point started) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
    };
    const auto packages = std::span<const axk::PortablePackage>{package_set->packages};
    axk::package_import_internal::RetainedPackageImportStats planning_stats;
    const auto fingerprint_started = Clock::now();
    const auto fingerprint = session.content_fingerprint(context.cancellation);
    if (!fingerprint)
        return std::unexpected(fingerprint.error());
    const auto fingerprint_ms = elapsed_ms(fingerprint_started);
    const auto retained_plan_started = Clock::now();
    const axk::package_import_internal::RetainedPackageImportTarget target{
        session.reader,          std::filesystem::path{session.source.relative_path},
        session.media,           *fingerprint,
        session.catalog_objects, session.catalog_issues,
        &planning_stats,         true};
    auto plan = axk::package_import_internal::plan_package_import_retained(target, packages, preparation->request,
                                                                           context.cancellation);
    if (!plan)
        return std::unexpected(core_error(plan.error(), session.source.relative_path));
    const auto plan_retained_ms = elapsed_ms(retained_plan_started);
    const auto capacity_started = Clock::now();
    VolumeCapacityAdmission admission;
    admission.target = capacity->target;
    if (plan->valid()) {
        const auto &container = std::get<axk::Container>(session.media->storage());
        auto inspected = axk::detail::inspect_planned_sfs_package_capacity(
            container, packages, *plan, session.catalog_objects, *capacity, context.cancellation);
        if (!inspected)
            return std::unexpected{core_error(inspected.error(), session.source.relative_path)};
        admission = std::move(*inspected);
    } else {
        admission.allowed = false;
    }
    const auto capacity_admission_ms = elapsed_ms(capacity_started);
    const auto verify_started = Clock::now();
    if (const auto unchanged = session.verify_source_unchanged(); !unchanged)
        return std::unexpected{unchanged.error()};
    const auto verify_unchanged_ms = elapsed_ms(verify_started);
    Json planning_details{{"imageId", identity.first},
                          {"actionCount", plan->objects.size()},
                          {"conflictCount", plan->conflicts.size()},
                          {"targetPayloadBytesRead", planning_stats.target_payload_bytes_read},
                          {"targetPayloadObjectsRead", planning_stats.target_payload_objects_read},
                          {"fingerprintMs", fingerprint_ms},
                          {"planRetainedMs", plan_retained_ms},
                          {"capacityAdmissionMs", capacity_admission_ms},
                          {"verifyUnchangedMs", verify_unchanged_ms}};
    if (debug_enabled && !before_read_metrics.empty()) {
        const auto after_read_metrics = device_detail::device_read_metrics(session.reader.get());
        const auto delta = [&](const char *key) -> std::uint64_t {
            const auto after = after_read_metrics.value(key, std::uint64_t{});
            const auto before = before_read_metrics.value(key, std::uint64_t{});
            return after >= before ? after - before : 0U;
        };
        planning_details["transportReads"] = delta("physicalReads");
        planning_details["transportReadBytes"] = delta("physicalBytes");
        planning_details["transportReadTimeUs"] = delta("readTimeUs");
        planning_details["cacheHits"] = delta("cacheHits");
        planning_details["cacheMisses"] = delta("cacheMisses");
    }
    diagnostic("planning", planning_started, planning_details);

    const auto storage_started = Clock::now();
    const auto now = Clock::now();
    auto token = secure_random_hex(24U);
    if (!token)
        return std::unexpected(token.error());
    auto record = std::make_shared<SessionPackagePlanRecord>(SessionPackagePlanRecord{
        *token, context.owner_id, now + state->retention, identity.first, session.document_id, session.source_member_id,
        identity.second, package_set, std::move(*plan), false, *capacity, std::move(admission)});
    {
        std::lock_guard lock{state->mutex};
        cleanup_session_plans(*state, now);
        if (replace_plan_token) {
            const auto found = state->plans.find(*replace_plan_token);
            if (found == state->plans.end() || found->second->owner_id != context.owner_id || found->second->claimed ||
                found->second->package_set != package_set || found->second->image_id != session.image_id ||
                found->second->document_id != session.document_id ||
                found->second->source_member_id != session.source_member_id ||
                found->second->expected_revision != session.revision) {
                return std::unexpected(
                    operation_error("package_plan_stale", "replacement package import plan changed while replanning"));
            }
        } else if (state->plans.size() >= state->maximum_plans) {
            return std::unexpected(operation_error("package_plan_capacity", "too many package import plans are active",
                                                   std::nullopt, true));
        }
        if (!replace_plan_token) {
            const auto retained = retained_session_package_bytes(*state);
            if (retained > state->maximum_retained_package_bytes ||
                package_set->retained_payload_bytes > state->maximum_retained_package_bytes - retained) {
                return std::unexpected(operation_error("package_plan_capacity",
                                                       "retained package import payload budget is exhausted",
                                                       std::nullopt, true));
            }
        }
        if (state->plans.contains(*token))
            return std::unexpected(operation_error("secure_random_failed", "package plan token collision"));
        state->plans.emplace(*token, record);
        if (replace_plan_token)
            state->plans.erase(*replace_plan_token);
    }
    diagnostic("storage", storage_started,
               {{"imageId", identity.first},
                {"replacement", replace_plan_token.has_value()},
                {"retainedPackageBytes", package_set->retained_payload_bytes}});
    auto result = plan_json(record->plan, record->token, static_cast<std::uint64_t>(state->retention.count() * 60));
    result["imageId"] = record->image_id;
    result["documentId"] = record->document_id;
    result["sourceMemberId"] = record->source_member_id;
    result["revision"] = record->expected_revision;
    result["packages"] = session_package_summaries(packages, preparation->destination_volume_names);
    result["capacity"] = capacity_admission_json(record->capacity);
    diagnostic("total", operation_started,
               {{"imageId", identity.first},
                {"revision", identity.second},
                {"cacheHit", replace_plan_token.has_value()},
                {"imageBytes", session.reader->size()},
                {"packageCount", package_set->packages.size()},
                {"packageObjectCount", package_object_count},
                {"packagePayloadBytes", package_set->retained_payload_bytes},
                {"targetPayloadBytesRead", planning_stats.target_payload_bytes_read},
                {"targetPayloadObjectsRead", planning_stats.target_payload_objects_read}});
    return result;
}
} // namespace axk::app::package_operations_internal
