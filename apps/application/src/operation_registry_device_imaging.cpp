#include "operation_registry_device_imaging.hpp"

#include <memory>
#include <string>
#include <vector>

#include "device_image_transfer.hpp"

namespace axk::app {
namespace {

using Json = nlohmann::json;

Result<std::vector<PathAccess>> workspace_path_access(const Json &input, std::string_view field_name,
                                                      PathAccessMode mode) {
    std::vector<PathAccess> accesses;
    if (!input.contains(field_name) || !input.at(field_name).is_object())
        return accesses;
    const auto &location = input.at(field_name);
    if (location.value("kind", "") != "WORKSPACE_FILE")
        return accesses;
    if (!location.contains("file") || !location.at("file").is_object())
        return accesses;
    const auto &file = location.at("file");
    FileRef ref{file.value("rootId", std::string{}), file.value("relativePath", std::string{})};
    if (!ref.root_id.empty() && !ref.relative_path.empty())
        accesses.push_back({std::move(ref), mode});
    return accesses;
}

} // namespace

const std::array<OperationDescriptor, 5U> &device_imaging_descriptors() {
    static const std::array descriptors{
        OperationDescriptor{"devices.backup.inspect",
                            {},
                            HttpMethod::post,
                            "/api/v1/device-backup-inspections",
                            ExecutionMode::job,
                            {},
                            "DeviceBackupInspectRequest",
                            "DeviceBackupInspection",
                            OperationClass::read,
                            false,
                            false},
        OperationDescriptor{"devices.backup.start",
                            {},
                            HttpMethod::post,
                            "/api/v1/device-backups",
                            ExecutionMode::job,
                            {},
                            "DeviceBackupStartRequest",
                            "DeviceBackupResult",
                            OperationClass::write,
                            true,
                            false},
        OperationDescriptor{"devices.write_image.inspect",
                            {},
                            HttpMethod::post,
                            "/api/v1/device-image-write-inspections",
                            ExecutionMode::job,
                            {},
                            "DeviceWriteImageInspectRequest",
                            "DeviceWriteImageInspection",
                            OperationClass::read,
                            false,
                            false},
        OperationDescriptor{"devices.write_image.plan",
                            {},
                            HttpMethod::post,
                            "/api/v1/device-image-write-plans",
                            ExecutionMode::job,
                            {},
                            "DeviceWriteImagePlanRequest",
                            "DeviceWriteImagePlan",
                            OperationClass::read,
                            false,
                            false},
        OperationDescriptor{"devices.write_image.start",
                            {},
                            HttpMethod::post,
                            "/api/v1/device-image-writes",
                            ExecutionMode::job,
                            {},
                            "DeviceWriteImageStartRequest",
                            "DeviceWriteImageResult",
                            OperationClass::write,
                            true,
                            false},
    };
    return descriptors;
}

Result<void> bind_device_image_transfer_operations(OperationRegistry &registry, DeviceSessionManager &devices,
                                                   const Sandbox *sandbox, bool allow_local_host_paths) {
    if (!devices.enabled())
        return {};
    auto service = std::make_shared<DeviceImageTransferService>(devices, sandbox, allow_local_host_paths);

    if (auto bound = registry.bind("devices.backup.inspect",
                                   [service](const Json &input, const OperationContext &context) {
                                       return service->inspect_backup(input, context);
                                   });
        !bound)
        return bound;
    if (auto bound = registry.bind("devices.backup.start",
                                   [service](const Json &input, const OperationContext &context) {
                                       return service->execute_backup(input, context);
                                   });
        !bound)
        return bound;
    if (auto bound = registry.bind_job_admission("devices.backup.start",
                                                 [service](const Json &input, const OperationContext &context) {
                                                     return service->admit_backup(input, context);
                                                 });
        !bound)
        return bound;
    if (auto bound = registry.bind_path_accesses("devices.backup.start",
                                                 [](const Json &input, const OperationContext &) {
                                                     return workspace_path_access(input, "destination",
                                                                                  PathAccessMode::exclusive);
                                                 });
        !bound)
        return bound;

    if (auto bound = registry.bind("devices.write_image.inspect",
                                   [service](const Json &input, const OperationContext &context) {
                                       return service->inspect_write(input, context);
                                   });
        !bound)
        return bound;
    if (auto bound = registry.bind_path_accesses("devices.write_image.inspect",
                                                 [](const Json &input, const OperationContext &) {
                                                     return workspace_path_access(input, "source",
                                                                                  PathAccessMode::shared);
                                                 });
        !bound)
        return bound;
    if (auto bound = registry.bind("devices.write_image.plan",
                                   [service](const Json &input, const OperationContext &context) {
                                       return service->plan_write(input, context);
                                   });
        !bound)
        return bound;
    if (auto bound = registry.bind_path_accesses("devices.write_image.plan",
                                                 [service](const Json &input, const OperationContext &context) {
                                                     return service->write_plan_path_accesses(input, context);
                                                 });
        !bound)
        return bound;
    if (auto bound = registry.bind("devices.write_image.start",
                                   [service](const Json &input, const OperationContext &context) {
                                       return service->execute_write(input, context);
                                   });
        !bound)
        return bound;
    if (auto bound = registry.bind_path_accesses("devices.write_image.start",
                                                 [service](const Json &input, const OperationContext &context) {
                                                     return service->write_start_path_accesses(input, context);
                                                 });
        !bound)
        return bound;
    return registry.bind_job_admission(
        "devices.write_image.start",
        [service](const Json &input, const OperationContext &context) { return service->admit_write(input, context); });
}

} // namespace axk::app
