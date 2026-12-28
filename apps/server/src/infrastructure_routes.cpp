#include "route_registration.hpp"

#include <utility>

namespace axk::server::detail {

void register_infrastructure_routes(ServerCrowApp &app, InfrastructureRoutes routes) {
    app.route_dynamic("/api/v1/system/health/live")([] { return crow::response{204}; });
    app.route_dynamic("/api/v1/system/health/ready")(std::move(routes.health_ready));
    app.route_dynamic("/api/v1/system/capabilities")(std::move(routes.capabilities));
    app.route_dynamic("/api/v1/system/metrics")(std::move(routes.metrics));
    app.route_dynamic("/api/v1/system/shutdown").methods(crow::HTTPMethod::Post)(std::move(routes.shutdown));
    app.route_dynamic("/api/v1/diagnostics/capture")
        .methods(crow::HTTPMethod::Get, crow::HTTPMethod::Put)(std::move(routes.diagnostic_capture));
    app.route_dynamic("/api/v1/roots")(std::move(routes.roots));
    app.route_dynamic("/api/v1/workspaces")
        .methods(crow::HTTPMethod::Get, crow::HTTPMethod::Post)(std::move(routes.workspaces));
    app.route_dynamic("/api/v1/workspaces/recovery/reset")
        .methods(crow::HTTPMethod::Post)(std::move(routes.workspace_reset));
    app.route_dynamic("/api/v1/workspaces/<string>")
        .methods(crow::HTTPMethod::Patch, crow::HTTPMethod::Delete)(std::move(routes.workspace_item));
    app.route_dynamic("/api/v1/host-directories/roots")(std::move(routes.host_directory_roots));
    app.route_dynamic("/api/v1/host-directories/list")
        .methods(crow::HTTPMethod::Post)(std::move(routes.host_directory_list));
    app.route_dynamic("/api/v1/openapi.json")(std::move(routes.openapi));
    app.route_dynamic("/api/v1/program-editor-catalog")(std::move(routes.program_editor_catalog));
    app.route_dynamic("/api/v1/conversion-profiles")(std::move(routes.conversion_profiles));
    app.route_dynamic("/api/v1/conversion-plans/<string>")
        .methods(crow::HTTPMethod::Get, crow::HTTPMethod::Delete)(std::move(routes.conversion_plan));
    app.route_dynamic("/api/v1/conversion-plans/<string>/executions")
        .methods(crow::HTTPMethod::Post)(std::move(routes.conversion_execution));
    app.route_dynamic("/api/v1/external-tools/convert-with-moss")
        .methods(crow::HTTPMethod::Get, crow::HTTPMethod::Put)(std::move(routes.convert_with_moss_settings));
    app.route_dynamic("/api/v1/external-tools/convert-with-moss/refresh")
        .methods(crow::HTTPMethod::Post)(std::move(routes.convert_with_moss_refresh));
    app.route_dynamic("/api/v1/convert-with-moss/staged-imports/<string>")
        .methods(crow::HTTPMethod::Delete)(std::move(routes.convert_with_moss_staged_import));
}

} // namespace axk::server::detail
