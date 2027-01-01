#include "server_application.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "axklib/application/convert_with_moss.hpp"
#include "axklib/utf8.hpp"
#include "http_headers.hpp"
#include "server_support.hpp"

namespace axk::server::detail {
namespace {

bool is_loopback_address(std::string_view address) noexcept {
    return address == "127.0.0.1" || address == "::1" || address == "localhost";
}

Json format_list_json(const std::vector<app::ConvertWithMossFormatDescriptor> &formats) {
    Json list = Json::array();
    for (const auto &fmt : formats) {
        list.push_back({{"id", fmt.id}, {"label", fmt.label}, {"group", fmt.group}});
    }
    return list;
}

} // namespace

bool ServerApplication::external_tools_configuration_editable() const noexcept {
    return is_loopback_address(config_.bind_address) && config_.token_hashes.empty();
}

Json ServerApplication::convert_with_moss_snapshot_json(const ConvertWithMossSnapshot &snapshot) const {
    const bool editable = external_tools_configuration_editable();
    return {{"revision", snapshot.revision},
            {"configurationEditable", editable},
            {"cliOverrideActive", snapshot.cli_override_active},
            {"stagingOverriddenByCli", snapshot.staging_overridden_by_cli},
            {"mode", app::convert_with_moss_mode_name(snapshot.mode)},
            {"configuredExecutablePath", editable && snapshot.configured_executable_path
                                             ? Json(axk::text::path_to_utf8(*snapshot.configured_executable_path))
                                             : Json(nullptr)},
            {"resolvedExecutablePath", editable && snapshot.inspection.resolved_executable
                                           ? Json(axk::text::path_to_utf8(*snapshot.inspection.resolved_executable))
                                           : Json(nullptr)},
            {"detectionSource", app::convert_with_moss_detection_source_name(snapshot.inspection.detection_source)},
            {"version", snapshot.inspection.version ? Json(*snapshot.inspection.version) : Json(nullptr)},
            {"status", app::convert_with_moss_status_name(snapshot.inspection.status)},
            {"statusMessage", snapshot.inspection.status_message},
            {"supportsImport", snapshot.inspection.supports_a_series_import},
            {"supportsExport", snapshot.inspection.supports_a_series_export},
            {"configuredStagingDirectory", editable && snapshot.configured_staging_directory
                                               ? Json(axk::text::path_to_utf8(*snapshot.configured_staging_directory))
                                               : Json(nullptr)},
            {"effectiveStagingDirectory",
             editable ? Json(axk::text::path_to_utf8(snapshot.effective_staging_directory)) : Json(nullptr)},
            {"configurationIssue", snapshot.configuration_issue ? Json(*snapshot.configuration_issue) : Json(nullptr)},
            {"importSourceFormats", format_list_json(snapshot.inspection.import_source_formats)},
            {"exportDestinationFormats", format_list_json(snapshot.inspection.export_destination_formats)}};
}

crow::response ServerApplication::convert_with_moss_settings_response(const crow::request &request) {
    const auto id = request_id(request);
    if (auto denied = guard(request, id))
        return std::move(*denied);

    if (request.method == crow::HTTPMethod::Get) {
        const auto snapshot = external_tools_.snapshot(false);
        return json_response(200, {{"data", convert_with_moss_snapshot_json(snapshot)}, {"meta", {{"requestId", id}}}},
                             id);
    }

    if (!external_tools_configuration_editable() || request_owner(request) != "loopback") {
        audit(id, "external_tools_update", "denied", request_owner(request), "external_tool", "convert_with_moss",
              "warning");
        return error_response(403,
                              {"external_tool_configuration_restricted",
                               "External tool paths can only be configured locally on the server host."},
                              id);
    }

    const auto parsed = parse_validated_json_body(request, "ConvertWithMossSettingsUpdateRequest");
    if (!parsed)
        return error_response(status_for_error(parsed.error(), 400), parsed.error(), id);

    try {
        const auto revision = parsed->at("revision").get<std::uint64_t>();
        const auto mode = app::parse_convert_with_moss_mode(parsed->at("mode").get<std::string>());
        if (!mode)
            return error_response(400, {"invalid_request", "mode must be AUTO, CUSTOM, or DISABLED"}, id);

        ConvertWithMossSettings settings;
        settings.mode = *mode;
        if (parsed->contains("executablePath") && !parsed->at("executablePath").is_null()) {
            const auto raw = parsed->at("executablePath").get<std::string>();
            if (!raw.empty()) {
                auto parsed_path = axk::text::path_from_utf8(raw);
                if (!parsed_path)
                    return error_response(400, {"invalid_request", "executablePath is not valid UTF-8"}, id);
                settings.executable_path = std::move(*parsed_path);
            }
        }
        if (parsed->contains("stagingDirectory") && !parsed->at("stagingDirectory").is_null()) {
            const auto raw = parsed->at("stagingDirectory").get<std::string>();
            if (!raw.empty()) {
                auto parsed_path = axk::text::path_from_utf8(raw);
                if (!parsed_path)
                    return error_response(400, {"invalid_request", "stagingDirectory is not valid UTF-8"}, id);
                settings.staging_directory = std::move(*parsed_path);
            }
        }

        const auto ws_snapshot = workspaces_.snapshot();
        std::vector<std::filesystem::path> ws_paths;
        ws_paths.reserve(ws_snapshot.workspaces.size());
        for (const auto &ws : ws_snapshot.workspaces)
            ws_paths.push_back(ws.definition.path);

        auto updated = external_tools_.update(std::move(settings), revision, ws_paths);
        if (!updated) {
            return error_response(status_for_error(updated.error(), 422), updated.error(), id);
        }
        workspaces_.set_dynamic_protected_path(updated->effective_staging_directory);
        return json_response(200, {{"data", convert_with_moss_snapshot_json(*updated)}, {"meta", {{"requestId", id}}}},
                             id);
    } catch (const std::exception &) {
        return error_response(400, {"invalid_request", "External tools update fields do not match the schema"}, id);
    }
}

crow::response ServerApplication::convert_with_moss_refresh_response(const crow::request &request) {
    const auto id = request_id(request);
    if (auto denied = guard(request, id))
        return std::move(*denied);
    const auto snapshot = external_tools_.snapshot(true);
    return json_response(200, {{"data", convert_with_moss_snapshot_json(snapshot)}, {"meta", {{"requestId", id}}}}, id);
}

crow::response ServerApplication::convert_with_moss_release_staged_response(const crow::request &request,
                                                                            const std::string &staged_import_id) {
    const auto id = request_id(request);
    if (auto denied = guard(request, id))
        return std::move(*denied);
    auto released = convert_with_moss_staging_.release(staged_import_id, request_owner(request));
    if (!released)
        return error_response(status_for_error(released.error(), 404), released.error(), id);
    return crow::response{204};
}

} // namespace axk::server::detail
