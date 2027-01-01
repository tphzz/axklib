#pragma once

#include <array>

#include "axklib/application/operation_registry.hpp"

namespace axk::app {

[[nodiscard]] const std::array<OperationDescriptor, 5U> &device_imaging_descriptors();

} // namespace axk::app
