#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "axklib/formats/tx16w/codec.hpp"
#include "axklib/sample_parameters.hpp"

namespace axk::tx16w::a_series::detail {

struct TimbreTouch {
    std::int8_t sensitivity;
    std::uint8_t low_limit;
    std::int8_t offset;
    std::string_view message;
};

struct TimbreGain {
    std::uint8_t level;
    std::optional<TimbreTouch> touch;
};

inline void set_timbre_gain(SampleParameters &parameters, const TimbreGain &gain) {
    parameters.level = gain.level;
    if (const auto &touch = gain.touch) {
        parameters.velocity_sensitivity = touch->sensitivity;
        parameters.velocity_low_limit = touch->low_limit;
        parameters.velocity_offset = touch->offset;
    } else
        parameters.velocity_sensitivity = std::int8_t{0};
}

inline constexpr std::array<std::uint8_t, 6> string_curve{0, 50, 50, 87, 99, 0};
inline constexpr std::array<std::uint8_t, 6> common_curve{0, 50, 0, 75, 99, 0};
inline constexpr std::array<std::uint8_t, 6> piano_curve{25, 65, 4, 90, 99, 0};
inline constexpr std::array<std::uint8_t, 6> brass_curve{0, 70, 50, 87, 99, 0};
inline constexpr std::array<std::uint8_t, 6> guitar_shot_curve{0, 75, 50, 70, 99, 50};
inline constexpr std::string_view segmented_touch_message =
    "The two-segment Timbre velocity curve is approximated; soft and middle strikes can differ by several dB";

inline std::optional<TimbreGain> timbre_gain(const Timbre &t, bool legacy, bool neutral_region, int low, int root,
                                             int high) {
    // Closest dry Sample Level for each measured Yamaha Timbre Volume, with its velocity curve off.
    static constexpr auto levels = std::to_array<std::uint8_t>(
        {8,  9,  9,  9,  9,  10, 10, 10, 11, 11, 11, 11, 11, 12, 12, 13,  13,  13,  14,  15,  15,  15,  15,  16,  16,
         16, 17, 18, 18, 19, 20, 20, 20, 20, 21, 22, 22, 23, 24, 24, 25,  26,  26,  28,  28,  29,  30,  30,  32,  33,
         33, 34, 36, 36, 37, 37, 39, 41, 41, 43, 45, 45, 46, 48, 48, 50,  50,  52,  56,  56,  58,  61,  61,  64,  65,
         65, 68, 68, 71, 74, 74, 79, 83, 83, 86, 90, 90, 92, 92, 96, 100, 100, 105, 112, 112, 117, 122, 122, 127, 127});
    static_assert(levels.size() == 100);
    if (t.volume >= levels.size())
        return std::nullopt;
    if (t.velocity_curve_switch == 0)
        return TimbreGain{levels[t.volume], std::nullopt};
    if (!legacy || t.velocity_curve_switch != 1 || t.native_velocity_bias_mode != 0)
        return std::nullopt;
    if (t.volume >= 75 && t.velocity_curve == std::array<std::uint8_t, 6>{0, 25, 50, 87, 99, 0})
        return TimbreGain{levels[t.volume], TimbreTouch{127, 18, -1, segmented_touch_message}};
    if (neutral_region && t.volume == 99 && t.filter_slot == 0 && t.tune >= -31 && t.tune <= 9 && low <= root &&
        root <= high) {
        if (t.native_lfo == std::array<std::uint8_t, 3>{}) {
            if (t.velocity_curve == common_curve)
                return TimbreGain{levels[t.volume], TimbreTouch{125, 12, 20, segmented_touch_message}};
            if (t.velocity_curve == guitar_shot_curve)
                return TimbreGain{levels[t.volume], TimbreTouch{76, 7, 32, segmented_touch_message}};
        }
        // This curve applies when local pitch modulation may be active without LFO amplitude modulation.
        if (t.velocity_curve == brass_curve && t.native_lfo[2] == 0)
            return TimbreGain{levels[t.volume], TimbreTouch{62, 18, 7, segmented_touch_message}};
    }
    if (neutral_region && (t.volume == 95 || t.volume == 99) && t.velocity_curve == piano_curve && t.filter_slot == 0 &&
        t.native_lfo == std::array<std::uint8_t, 3>{} && t.tune >= -10 && t.tune <= 0 && t.aeg.attack_rate == 99 &&
        low <= root && root <= high)
        return TimbreGain{levels[t.volume], TimbreTouch{109, 5, 4, segmented_touch_message}};
    const auto &e = t.aeg;
    if (neutral_region && t.velocity_curve == string_curve && (t.volume == 95 || t.volume == 99) &&
        t.filter_slot == 0 && t.tune == 0 && t.native_lfo == std::array<std::uint8_t, 3>{} && e.level1 == 99 &&
        e.level2 == 99 && e.decay1_rate == 99 && e.decay2_rate == 99 &&
        ((e.attack_rate == 99 && e.release_rate == 99) || (e.attack_rate == 30 && e.release_rate == 37)) &&
        root >= 40 && root <= 60 && low <= root && root <= high && low >= root - 4 && high <= root + 4)
        return TimbreGain{
            levels[t.volume],
            TimbreTouch{102, 19, 4, "The string touch curve is approximated; soft strikes differ from the source"}};
    return std::nullopt;
}

} // namespace axk::tx16w::a_series::detail
