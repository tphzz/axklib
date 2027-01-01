#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "device_content_inspection.hpp"
#include "device_sessions_internal.hpp"

namespace axk::app::device_detail {

struct WriteSafetyEvaluation {
    std::vector<std::string> blocked_reasons;
    std::vector<std::string> warnings;
};

[[nodiscard]] Result<void> require_device_write_safe(const DeviceWriteSafety &safety, std::string_view error_code,
                                                     std::string_view action_label);

[[nodiscard]] WriteSafetyEvaluation
evaluate_device_write_safety(const DeviceSessionManager &devices, const Connection &connection,
                             const DeviceTargetDescription &target, const DeviceWriteSafety &inspected,
                             const ContentInspection &contents, std::string_view action_gerund,
                             std::string_view action_description);

} // namespace axk::app::device_detail
