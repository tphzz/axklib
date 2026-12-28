#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <crow.h>

#include "axklib/application/operation_registry.hpp"
#include "transport.hpp"

namespace axk::server::detail {

using RequestRoute = std::function<crow::response(const crow::request &)>;
using ItemRoute = std::function<crow::response(const crow::request &, std::string)>;
using SubItemRoute = std::function<crow::response(const crow::request &, std::string, std::string)>;
using DocumentObjectRoute = std::function<crow::response(const crow::request &, std::string, std::string, std::string)>;
using ResponseRoute = std::function<void(const crow::request &, crow::response &)>;
using ItemResponseRoute = std::function<void(const crow::request &, crow::response &, std::string)>;

struct InfrastructureRoutes {
    RequestRoute health_ready;
    RequestRoute capabilities;
    RequestRoute metrics;
    RequestRoute shutdown;
    RequestRoute diagnostic_capture;
    RequestRoute roots;
    RequestRoute workspaces;
    RequestRoute workspace_reset;
    ItemRoute workspace_item;
    RequestRoute host_directory_roots;
    RequestRoute host_directory_list;
    RequestRoute openapi;
    RequestRoute program_editor_catalog;
    RequestRoute conversion_profiles;
    ItemRoute conversion_plan;
    ItemRoute conversion_execution;
    RequestRoute convert_with_moss_settings;
    RequestRoute convert_with_moss_refresh;
    ItemRoute convert_with_moss_staged_import;
};

void register_infrastructure_routes(ServerCrowApp &app, InfrastructureRoutes routes);

struct FileRoutes {
    RequestRoute directory_list;
    RequestRoute media_source_inspect;
    RequestRoute metadata;
    RequestRoute create_directory;
    RequestRoute mutate_entry;
    ResponseRoute file_content;
    ItemResponseRoute download_archive_content;
    ItemRoute image;
    ItemRoute image_documents;
    SubItemRoute image_document;
    SubItemRoute attach_companions;
    SubItemRoute image_content;
    ItemRoute image_filesystem;
    SubItemRoute image_objects;
    DocumentObjectRoute image_object;
    SubItemRoute image_relationships;
    SubItemRoute image_system_program_contexts;
    SubItemRoute image_allocation_map;
    SubItemRoute image_validation;
    ItemRoute audition_content;
    ItemRoute delete_audition;
    RequestRoute uploads;
    ItemRoute upload;
    ItemRoute complete_upload;
    ItemRoute materialize_upload;
};

void register_file_routes(ServerCrowApp &app, FileRoutes routes);

struct EventRoutes {
    ItemRoute job;
    ItemRoute job_events;
    RequestRoute event_ticket;
    std::size_t maximum_websocket_payload_bytes{};
    std::function<void(const crow::request &, std::optional<crow::response> &, void **)> websocket_accept;
    std::function<void(crow::websocket::connection &)> websocket_open;
    std::function<void(crow::websocket::connection &, const std::string &, bool)> websocket_message;
    std::function<void(crow::websocket::connection &, const std::string &, std::uint16_t)> websocket_close;
};

void register_event_routes(ServerCrowApp &app, EventRoutes routes);

using OperationRouteHandler =
    std::function<crow::response(const crow::request &, const std::vector<std::string> &operation_ids)>;

void register_operation_routes(ServerCrowApp &app, const app::OperationRegistry &registry,
                               OperationRouteHandler handler);

} // namespace axk::server::detail
