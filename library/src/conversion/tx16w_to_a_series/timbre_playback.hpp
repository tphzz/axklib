#pragma once

#include "axklib/formats/tx16w/codec.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <optional>

namespace axk::tx16w::a_series::detail {

struct TimbrePlayback {
    bool tracked{};
    std::optional<int> fixed_tune;
};

inline TimbrePlayback timbre_playback(const Timbre &timbre, bool extended) {
    if (!extended)
        return {true, {}};
    if (!timbre.native_playback_extension)
        return {};
    const auto &record = *timbre.native_playback_extension;
    if (!std::all_of(record.begin() + 2, record.end(), [](auto byte) { return byte == 0; }))
        return {};
    const auto word = static_cast<std::uint16_t>((record[0] << 8U) | record[1]);
    if (word == 0x7fffU)
        return {true, {}};
    const int pitch = std::bit_cast<std::int16_t>(word);
    if (pitch < -6144 || pitch > 6144 || timbre.tune < -200 || timbre.tune > 200)
        return {};
    // The fixed offset is relative to the region root, in 4096 steps per octave.
    return {false, (pitch + (pitch < 0 ? -2 : 2)) / 4};
}

} // namespace axk::tx16w::a_series::detail
