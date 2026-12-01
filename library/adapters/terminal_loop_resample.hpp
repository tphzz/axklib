#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "axklib/pcm_import.hpp"

namespace axk::audio_import_detail {

struct TerminalLoopRepairResult {
    // Populated only when geometry.outcome == TerminalLoopRepairOutcome::repaired.
    std::vector<std::int16_t> pcm;
    TerminalLoopGeometry geometry;
};

// Evaluates a resampled terminal forward loop and, when its short source period
// (2..512 frames) would incur >= 5 cents of integer-length pitch error, synthesizes
// a bounded 1..8 copy periodic loop within 1 cent preceded by an entry-preserving
// bridge. Never clamps: if reconstruction exceeds PCM16 headroom, returns
// skipped_clipping with an empty pcm buffer so callers keep baseline PCM.
[[nodiscard]] TerminalLoopRepairResult repair_terminal_loop(std::span<const std::int16_t> source,
                                                            std::span<const std::int16_t> baseline,
                                                            std::size_t loop_start, std::uint32_t source_rate,
                                                            std::uint32_t target_rate);

} // namespace axk::audio_import_detail
