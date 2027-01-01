#pragma once

#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "axklib/catalog.hpp"
#include "axklib/package.hpp"
#include "axklib/volume_capacity.hpp"

namespace axk::detail {
struct CapacityDestination {
    PartitionIndex partition;
    std::string name;
    std::optional<SfsId> directory{};
};

[[nodiscard]] Result<VolumeCapacityAdmission>
inspect_capacity_destinations(const Container &overlay, std::span<const CapacityDestination> destinations,
                              const VolumeCapacityPolicy &policy, const CancellationToken &cancellation = {});

[[nodiscard]] Result<VolumeCapacityAdmission>
inspect_planned_sfs_package_capacity(const Container &container, std::span<const PortablePackage> packages,
                                     const PackageImportPlan &plan,
                                     std::span<const ObjectSnapshot *const> catalog_objects,
                                     const VolumeCapacityPolicy &policy, const CancellationToken &cancellation = {});

} // namespace axk::detail
