#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "axklib/conversion/plan.hpp"
#include "axklib/formats/tx16w/wave_writer.hpp"

namespace axk::conversion::tx16w_wave_disk {
struct MappedWave {
    tx16w::WaveEncoding encoding;
    std::uint32_t source_frames{};
    std::uint32_t trimmed_tail_frames{};
    std::uint32_t attack_loop_cycles{};
    std::uint32_t repeat_loop_cycles{1U};
    bool rate_fallback_to_33k{};

    [[nodiscard]] std::uint64_t unrolled_source_frames(const WaveTransfer &wave) const noexcept {
        if (!encoding.looped)
            return source_frames;
        const auto attack_src = static_cast<std::uint64_t>(wave.loop_start - wave.first_frame);
        const auto cycles = static_cast<std::uint64_t>(attack_loop_cycles) + repeat_loop_cycles;
        return attack_src + cycles * wave.loop_length;
    }
};
[[nodiscard]] Result<MappedWave> map_playback(const WaveTransfer &wave);
[[nodiscard]] std::int16_t quantize_pcm12(double value);
struct RenderedWave {
    std::vector<std::byte> bytes;
    bool rounded{};
};
[[nodiscard]] Result<RenderedWave> render_wave(const WaveTransfer &wave, const MappedWave &mapped,
                                               const CancellationToken &cancel);
[[nodiscard]] std::string wave_filename(std::string_view source_name, std::size_t slot);
} // namespace axk::conversion::tx16w_wave_disk
