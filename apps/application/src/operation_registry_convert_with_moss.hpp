#pragma once

#include <array>

#include "axklib/application/operation_registry.hpp"

namespace axk::app {

[[nodiscard]] const std::array<OperationDescriptor, 2U> &convert_with_moss_descriptors();

} // namespace axk::app
