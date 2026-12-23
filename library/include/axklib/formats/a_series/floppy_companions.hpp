#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "axklib/error.hpp"
#include "axklib/export.hpp"
#include "axklib/media.hpp"

namespace axk::formats::a_series {

enum class FloppyCompanionRequirementState : std::uint8_t {
    missing,
    ambiguous,
};

struct FloppyCompanionRequirement {
    std::uint16_t disk_index{};
    std::string name;
    FloppyCompanionRequirementState state{FloppyCompanionRequirementState::missing};
};

struct FloppyCompanionResolution {
    bool needs_companions{};
    std::vector<std::size_t> adopted_candidates;
    std::vector<FloppyCompanionRequirement> requirements;
    std::vector<std::string> ambiguous_requirements;
};

[[nodiscard]] Result<FloppyCompanionResolution> resolve_floppy_companions(std::span<const FatImage> selected,
                                                                          std::span<const FatImage> candidates,
                                                                          const CancellationToken &cancellation = {});

[[nodiscard]] Result<FloppyCompanionResolution>
resolve_floppy_directory_companions(std::span<const AxkObjectDirectory> selected,
                                    std::span<const AxkObjectDirectory> candidates,
                                    const CancellationToken &cancellation = {});

} // namespace axk::formats::a_series
