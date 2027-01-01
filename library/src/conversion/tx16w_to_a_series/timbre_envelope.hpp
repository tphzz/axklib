#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "axklib/conversion/tx16w_to_a_series/plan.hpp"
#include "axklib/writer.hpp"
#include "release_scaling.hpp"
#include "timbre_gain.hpp"

namespace axk::tx16w::a_series::detail {

inline void map_stock_envelope(const Timbre &timbre, std::string_view id, SampleSpec &sample, ImportPlan &plan,
                               bool neutral_region) {
    const auto add_notice = [&](std::string source_parameter, std::string target_parameter, std::string message) {
        plan.notices.push_back({MappingDisposition::approximated, std::string{id}, std::move(source_parameter),
                                sample.name, std::move(target_parameter), std::move(message)});
    };
    const auto &source = timbre.aeg;
    auto &dst = sample.parameters.aeg;
    const int low = *sample.parameters.key_low, root = *sample.parameters.root_key, high = *sample.parameters.key_high;
    const bool string_curve_match =
        (timbre.volume == 95 || timbre.volume == 99) && timbre.velocity_curve == detail::string_curve;
    const bool single_key_curve = timbre.volume == 90 && low == root && high == root &&
                                  timbre.velocity_curve == std::array<std::uint8_t, 6>{0, 25, 50, 87, 99, 0};
    if (neutral_region && source.level1 == 99 && source.level2 == 99 && source.attack_rate == 30 &&
        source.decay1_rate == 99 && source.decay2_rate == 99 && source.release_rate == 37 && timbre.tune == 0 &&
        timbre.filter_slot == 0 && timbre.native_lfo == std::array<std::uint8_t, 3>{} &&
        timbre.velocity_curve_switch == 1 && (string_curve_match || single_key_curve) && root >= 40 && root <= 60 &&
        low <= root && root <= high && low >= root - 4 && high <= root + 4) {
        dst.attack_mode = std::uint8_t{0};
        dst.attack_rate = std::uint8_t{37};
        dst.release_rate = std::uint8_t{48};
        add_notice("timbre_attack_release", "AEG Attack and Release Rates",
                   "The rising attack and its interrupted release are approximated at the Wave root; "
                   "their timing changes across the source key range are not transferred");
        return;
    }
    if (source.level1 == 99 && source.level2 == 99 && (source.attack_rate == 32 || source.attack_rate == 48)) {
        dst.attack_mode = std::uint8_t{0};
        dst.attack_rate = source.attack_rate == 32 ? std::uint8_t{40} : std::uint8_t{56};
        add_notice("timbre_attack", "AEG Attack Rate",
                   "Timbre attack to full sustain is approximated at the Wave root; envelope key scaling is not "
                   "transferred");
    }
    // A single target decay to zero represents these isolated stages, not a general two-stage Timbre envelope.
    const bool first_fade = source.level1 == 0 && source.level2 == 0;
    const bool second_fade = source.level1 == 99 && source.level2 == 0 && source.decay1_rate == 99;
    if (source.attack_rate == 99 && (first_fade || second_fade)) {
        const auto rate = first_fade ? source.decay1_rate : source.decay2_rate;
        if (rate == 32 || rate == 40) {
            dst.attack_mode = std::uint8_t{0};
            dst.attack_rate = std::uint8_t{127};
            dst.decay_rate = rate == 32 ? std::uint8_t{42} : std::uint8_t{54};
            dst.sustain_level = std::uint8_t{0};
            add_notice("timbre_decay", "AEG Decay Rate",
                       "The Timbre's isolated decay to silence is approximated at the Wave root; "
                       "envelope key scaling is not transferred");
        }
    } else if (source.attack_rate == 99 && source.decay1_rate == 99 && source.level1 == source.level2) {
        // Compare destination sustain plateaus, not Timbre Volume units.
        for (const auto &[native, target] :
             std::array<std::pair<int, int>, 4>{{{75, 32}, {80, 48}, {90, 80}, {95, 112}}}) {
            if (source.level1 != native)
                continue;
            dst.attack_mode = std::uint8_t{0};
            dst.attack_rate = std::uint8_t{127};
            dst.decay_rate = std::uint8_t{127};
            dst.sustain_level = static_cast<std::uint8_t>(target);
            add_notice("timbre_sustain", "AEG Sustain Level",
                       "The fast-decay Timbre plateau is approximated; the initial transient can differ");
        }
    }
    // Bounded monotone root-key lookup for TX16W Timbre release 30..64 onto A-series AEG Release.
    static constexpr std::array<std::uint8_t, 35> release_lut{
        40, 41, 42, 44, 45, 47, 48, 48, 50, 51, 52, 54, 56, 56, 58, 59, 60, 62,
        64, 64, 65, 66, 67, 69, 70, 71, 72, 73, 74, 74, 75, 76, 77, 77, 78,
    };
    const auto rr = source.release_rate;
    if (rr >= 30U && rr <= 64U && timbre.native_lfo[2] == 0U)
        dst.release_rate = release_lut[static_cast<std::size_t>(rr - 30U)];
    if (dst.release_rate) {
        if (neutral_region && (rr == 35U || rr == 40U)) {
            const auto scaled = detail::scaled_release(timbre, *sample.parameters.root_key, *sample.parameters.key_low,
                                                       *sample.parameters.key_high);
            if (scaled) {
                dst.release_rate = static_cast<std::uint8_t>(scaled->first);
                dst.rate_key_scaling = static_cast<std::int8_t>(scaled->second);
                add_notice("timbre_release", "AEG Release Rate",
                           "The release is approximated over the full Sample key range");
                return;
            }
        }
        add_notice("timbre_release", "AEG Release Rate",
                   "Timbre release is approximated at the Wave root; its rate change across "
                   "the keyboard is not transferred");
    }
}

} // namespace axk::tx16w::a_series::detail
