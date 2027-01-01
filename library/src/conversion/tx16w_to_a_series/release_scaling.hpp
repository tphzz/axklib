#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <tuple>
#include <utility>

#include "axklib/formats/tx16w/codec.hpp"

namespace axk::tx16w::a_series::detail {

inline bool neutral_release_owners(const NativeSetup &setup, const Voice &voice) {
    if (setup.layout != NativeSetupLayout::legacy)
        return false;
    bool routed = false;
    for (const auto &performance : setup.performances) {
        for (const auto &a : performance.assignment_candidates(setup.layout)) {
            if (a.voice_slot != voice.slot || a.receive_channel > 16U)
                continue;
            routed = true;
            if (a.transpose != 0 || a.detune != 0 || performance.native_header != std::array<std::uint8_t, 2>{} ||
                performance.native_controls[4] != 0 || performance.native_controls[5] != 0)
                return false;
        }
    }
    return routed;
}

inline std::optional<std::pair<int, int>> scaled_release(const Timbre &t, int root, int low, int high) {
    const auto &eg = t.aeg;
    const bool rr35 = eg.release_rate == 35;
    if ((!rr35 && eg.release_rate != 40) || eg.level1 != 99 || eg.level2 != 99 || eg.attack_rate != 99 ||
        eg.decay1_rate != 99 || eg.decay2_rate != 99 || t.volume != 99 || t.filter_slot != 0 || t.tune < -31 ||
        t.tune > 0 || t.native_lfo != std::array<std::uint8_t, 3>{} ||
        (t.velocity_curve_switch != 0 &&
         (t.velocity_curve_switch != 1 || t.velocity_curve != std::array<std::uint8_t, 6>{0, 50, 0, 75, 99, 0})) ||
        low < root - 12 || high > root + 12 || low > high)
        return std::nullopt;
    if (rr35 && (t.tune != 0 || low > root || high < root || low < root - 4 || high > root + 4))
        return std::nullopt;

    // Each row is the closest physical effective Release Rate and the *recorded*
    // acceptable interval for that semitone. An empty interval forbids the fit.
    struct Clock {
        int best, low, high;
    };
    constexpr std::array<Clock, 25> clocks{{{44, 44, 44}, {44, 44, 44}, {46, 46, 47}, {46, 46, 47}, {47, 46, 48},
                                            {48, 47, 48}, {48, 47, 48}, {48, 48, 48}, {50, 1, 0},   {50, 50, 50},
                                            {50, 50, 51}, {51, 51, 52}, {52, 52, 52}, {52, 52, 52}, {54, 54, 55},
                                            {55, 54, 56}, {55, 54, 56}, {56, 55, 56}, {56, 56, 56}, {56, 56, 56},
                                            {58, 58, 58}, {58, 58, 58}, {58, 58, 58}, {60, 60, 60}, {60, 60, 60}}};
    constexpr std::array<Clock, 9> short_range{{{44, 44, 44},
                                                {44, 44, 44},
                                                {44, 44, 44},
                                                {46, 46, 46},
                                                {47, 47, 47},
                                                {47, 46, 47},
                                                {48, 47, 48},
                                                {48, 48, 48},
                                                {48, 48, 48}}};
    const auto clock = [&](int k) {
        return rr35 ? short_range[static_cast<std::size_t>(k - root + 4)]
                    : clocks[static_cast<std::size_t>(k - root + 12)];
    };
    // Below MIDI 49 a positive scale can slow a full-rate attack/decay.
    // Where enabled, the A-series adjustment is nonnegative and those rates stay saturated.
    const auto adj = [](int key, int scale) { return scale * ((key - 1) / 3 - 16) / 4; };
    std::optional<std::tuple<int, int, int, int>> best;
    for (int scale = 0; scale <= (low >= 49 ? 7 : 0); ++scale) {
        for (int first = clock(low).low; first <= clock(low).high; ++first) {
            const auto base = first - adj(low, scale);
            if (base < 0 || base > 127)
                continue;
            int worst = 0, total = 0, old = 0;
            bool valid = true;
            for (int k = low; k <= high; ++k) {
                const auto c = clock(k);
                const int dial = base + adj(k, scale), diff = std::abs(dial - c.best),
                          fixed = std::abs((rr35 ? 126 : 52) - c.best);
                if (dial < c.low || dial > c.high || diff > fixed) {
                    valid = false;
                    break;
                }
                worst = std::max(worst, diff);
                total += diff;
                old += fixed;
            }
            const auto choice = std::tuple{worst, total, scale, base};
            if (valid && total < old && (!best || choice < *best))
                best = choice;
        }
    }
    if (!best)
        return std::nullopt;
    return std::pair{std::get<3>(*best), std::get<2>(*best)};
}
} // namespace axk::tx16w::a_series::detail
