#pragma once

#include <nlohmann/json.hpp>

#include "axklib/application/filesystem.hpp"
#include "axklib/application/operation_registry.hpp"
#include "axklib/application/uploads.hpp"

namespace axk::app::conversion_internal {

Result<nlohmann::json> resolve_a_series_companion_sources(const nlohmann::json &input, const Sandbox &sandbox,
                                                          UploadStore &uploads, const OperationContext &context);

} // namespace axk::app::conversion_internal
