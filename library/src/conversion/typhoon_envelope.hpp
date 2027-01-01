#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "axklib/sample_parameters.hpp"
#include "typhoon_instruments.hpp"
#include "typhoon_touch.hpp"

namespace axk::conversion::typhoon_to_a_series {

inline bool measured_falling_envelope(const typhoon::Region &region, bool looped) {
    const auto &aeg = region.aeg;
    return looped && region.trigger == typhoon::TriggerMode::normal && aeg.level1_attenuation == 0 &&
           aeg.level2_attenuation == 63 && aeg.attack_rate == 127 && aeg.decay1_rate == 127 && aeg.decay2_rate == 37 &&
           aeg.release_rate == 41 && unmodulated_amplitude(region);
}

inline std::optional<std::uint8_t> rising_attack(const typhoon::Region &region, bool looped) {
    const auto &aeg = region.aeg;
    if (!looped || region.trigger != typhoon::TriggerMode::normal || aeg.level1_attenuation != 0 ||
        aeg.level2_attenuation != 0 || aeg.decay1_rate != 127 || aeg.decay2_rate != 127 || aeg.release_rate != 51 ||
        !unmodulated_amplitude(region))
        return std::nullopt;
    if (aeg.attack_rate == 32)
        return std::uint8_t{32};
    if (aeg.attack_rate == 58)
        return std::uint8_t{56};
    return std::nullopt;
}

inline std::optional<std::uint8_t> release_rate(const typhoon::Region &region, bool looped) {
    if (measured_falling_envelope(region, looped))
        return std::uint8_t{42};
    if (region.trigger != typhoon::TriggerMode::normal)
        return std::nullopt;
    const auto &aeg = region.aeg;
    // Bounded monotone lookup for Typhoon release 32..80 onto A-series AEG Release.
    static constexpr std::array<std::uint8_t, 49> lut{
        33, 34, 35, 37, 38, 39, 40, 41, 42, 42, 43, 45, 46, 46, 48, 49, 49, 50, 52, 52, 54, 55, 56, 56, 56,
        58, 59, 60, 61, 63, 64, 64, 64, 66, 67, 68, 69, 70, 71, 72, 72, 73, 74, 74, 75, 76, 76, 77, 77,
    };
    if (aeg.release_rate < 32U || aeg.release_rate > 80U)
        return std::nullopt;
    if (!unmodulated_amplitude(region))
        return std::nullopt;
    if (!looped) {
        // Unlooped release matches the looped contour before PCM exhaustion on a steady full envelope.
        if (aeg.attack_rate == 127 && aeg.decay1_rate == 127 && aeg.decay2_rate == 127 && aeg.level1_attenuation == 0 &&
            aeg.level2_attenuation == 0)
            return lut[static_cast<std::size_t>(aeg.release_rate - 32U)];
        return std::nullopt;
    }
    return lut[static_cast<std::size_t>(aeg.release_rate - 32U)];
}

inline std::optional<std::uint8_t> held_decay(const typhoon::Region &region, bool looped) {
    if (measured_falling_envelope(region, looped))
        return std::uint8_t{39};
    const auto &aeg = region.aeg;
    if (!looped || region.trigger != typhoon::TriggerMode::normal || aeg.level1_attenuation != 0 ||
        aeg.level2_attenuation != 63 || aeg.attack_rate != 127 || aeg.decay1_rate != 13 || aeg.release_rate != 45)
        return std::nullopt;
    // This shape falls directly from full level to silence. Other D2 rates are not interpolated.
    static constexpr std::pair<std::uint8_t, std::uint8_t> rates[]{{19, 21}, {26, 27}, {37, 39}, {38, 40}, {39, 41},
                                                                   {40, 41}, {53, 55}, {54, 56}, {56, 57}};
    for (const auto &[source, target] : rates)
        if (source == aeg.decay2_rate)
            return target;
    return std::nullopt;
}

inline std::optional<std::uint8_t> partial_held_decay(const typhoon::Region &region, bool looped) {
    const auto &aeg = region.aeg;
    if (!looped || region.trigger != typhoon::TriggerMode::normal || aeg.level1_attenuation != 25 ||
        aeg.level2_attenuation != 63 || aeg.attack_rate != 127 || aeg.release_rate != 64 ||
        !unmodulated_amplitude(region))
        return std::nullopt;
    // A single decay to silence approximates these two-stage shapes. Do not extend by either rate alone.
    struct Row {
        std::uint8_t d1, d2, target;
    };
    static constexpr Row rows[]{{22, 36, 24}, {22, 38, 24}, {23, 45, 24},  {23, 51, 24},  {24, 38, 26},
                                {26, 38, 28}, {27, 38, 28}, {28, 127, 28}, {31, 127, 36}, {33, 127, 36}};
    for (const auto &row : rows)
        if (aeg.decay1_rate == row.d1 && aeg.decay2_rate == row.d2)
            return row.target;
    return std::nullopt;
}

inline std::optional<std::uint8_t> normal_bend_range(const typhoon::Region &r) {
    if (!r.modulation_understood || r.trigger != typhoon::TriggerMode::normal)
        return std::nullopt;
    std::optional<std::uint8_t> semitones;
    for (const auto &row : r.modulation) {
        if (row.source != 5 && row.source != 6)
            continue;
        if (!row.active())
            continue;
        const auto amount = row.amount_high;
        if (row.source != 5 || row.target != 0 || row.frozen() || row.amount_low != 0 || semitones ||
            (amount != 1 && amount != 2 && amount != 4 && amount != 12))
            return std::nullopt;
        semitones = amount;
    }
    return semitones;
}

inline bool measured_wheel_routing(const typhoon::Region &r) {
    // The held-wheel mapping covers this complete routing, not arbitrary LFO-to-pitch amounts.
    constexpr std::array<std::uint8_t, 6> lfo{0, 0, 255, 0, 3, 255};
    if (r.modulation.size() != 8)
        return false;
    const auto bend = r.modulation.front().amount_high;
    if (bend != 1 && bend != 2 && bend != 12)
        return false;
    const std::array<typhoon::GroupModulationRow, 8> routes{{
        {5, 0, 0, 15, bend, 0},
        {4, 7, 0, 15, 0, 100},
        {13, 7, 0, 15, 0, 0},
        {11, 0, 0, 15, 2, 0},
        {11, 1, 0, 15, 0, 0},
        {2, 5, 1, 15, 0, 0},
        {0, 4, 1, 15, 0, 0},
        {12, 3, 0, 15, 0, 0},
    }};
    return r.modulation_understood && r.trigger == typhoon::TriggerMode::normal && r.lfo1 == lfo &&
           std::ranges::equal(r.modulation, routes);
}

inline bool apply_wheel_vibrato(const typhoon::Region &r, SampleParameters &p) {
    auto &slot = p.controls[4]; // Free in a newly authored Sample; leave the four standard assignments intact.
    if (!measured_wheel_routing(r) || slot.device || slot.function || slot.type || slot.range)
        return false;
    p.lfo.wave = std::uint8_t{1};
    p.lfo.speed = std::uint8_t{74};
    p.lfo.delay_time = std::uint8_t{0};
    p.lfo.key_on_sync = true;
    p.lfo.pitch_mod_depth = std::uint8_t{0};
    slot = {std::uint8_t{1}, std::uint8_t{1}, std::uint8_t{0}, std::int8_t{11}};
    return true;
}

} // namespace axk::conversion::typhoon_to_a_series
