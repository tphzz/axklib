#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "axklib/writer.hpp"

namespace axk {

enum class TerminalLoopRepairOutcome {
    not_applicable,
    repaired,
    skipped_clipping,
};

struct TerminalLoopGeometry {
    std::uint64_t loop_start_frame{};
    std::uint64_t loop_length_frames{};
    std::uint32_t source_period_frames{};
    std::uint32_t copies{};
    std::uint64_t bridge_frames{};
    TerminalLoopRepairOutcome outcome{TerminalLoopRepairOutcome::not_applicable};
};

struct MonoPcmImportResult {
    ImportedAudio audio;
    std::optional<TerminalLoopGeometry> terminal_loop;
};

// Samples are expanded to signed PCM16, one value per frame. Optionally provide
// the start of a forward loop that ends at the last PCM frame for SRC context.
[[nodiscard]] Result<ImportedAudio> import_mono_pcm16(std::span<const std::int16_t> frames, std::uint32_t source_rate,
                                                      std::uint32_t target_rate,
                                                      std::optional<std::size_t> terminal_loop_start = std::nullopt);

// Like import_mono_pcm16, and when a resampled terminal forward loop has a short
// source period (2..512 frames) whose integer length would shift pitch by at least
// 5 cents, preserves loop pitch within 1 cent using a bounded multi-period
// periodic loop with an entry-preserving crossfade bridge.
[[nodiscard]] Result<MonoPcmImportResult>
import_mono_pcm16_with_loop(std::span<const std::int16_t> frames, std::uint32_t source_rate, std::uint32_t target_rate,
                            std::optional<std::size_t> terminal_loop_start = std::nullopt);

} // namespace axk
