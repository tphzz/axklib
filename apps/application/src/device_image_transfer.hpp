#pragma once

#include <chrono>
#include <functional>
#include <memory>

#include <nlohmann/json.hpp>

#include "axklib/application/device_sessions.hpp"
#include "axklib/application/filesystem.hpp"
#include "axklib/application/operation_registry.hpp"

namespace axk::app {

class DeviceImageTransferService {
  public:
    using Clock = std::chrono::steady_clock;
    using Now = std::function<Clock::time_point()>;
    using Json = nlohmann::json;

    DeviceImageTransferService(
        DeviceSessionManager &devices, const Sandbox *sandbox, bool allow_local_host_paths,
        Now now = [] { return Clock::now(); });

    [[nodiscard]] Result<Json> inspect_backup(const Json &input, const OperationContext &context);
    [[nodiscard]] Result<std::shared_ptr<void>> admit_backup(const Json &input, const OperationContext &context);
    [[nodiscard]] Result<Json> execute_backup(const Json &input, const OperationContext &context);

    [[nodiscard]] Result<Json> inspect_write(const Json &input, const OperationContext &context);
    [[nodiscard]] Result<Json> plan_write(const Json &input, const OperationContext &context);
    [[nodiscard]] Result<std::shared_ptr<void>> admit_write(const Json &input, const OperationContext &context);
    [[nodiscard]] Result<Json> execute_write(const Json &input, const OperationContext &context);
    [[nodiscard]] Result<std::vector<PathAccess>> write_plan_path_accesses(const Json &input,
                                                                           const OperationContext &context) const;
    [[nodiscard]] Result<std::vector<PathAccess>> write_start_path_accesses(const Json &input,
                                                                            const OperationContext &context) const;

  private:
    struct State;
    std::shared_ptr<State> state_;
};

[[nodiscard]] Result<void> bind_device_image_transfer_operations(OperationRegistry &registry,
                                                                 DeviceSessionManager &devices, const Sandbox *sandbox,
                                                                 bool allow_local_host_paths);

} // namespace axk::app
