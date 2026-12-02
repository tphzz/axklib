#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

#include "axklib/conversion/tx16w_to_a_series/plan.hpp"
#include "axklib/writer.hpp"
#include "timbre_gain.hpp"

namespace axk::tx16w::a_series::detail {

[[nodiscard]] Result<ImportPlan> plan_touch_import(const Inspection &, const TargetInventory &, ImportMode,
                                                   bool allow_bands);

inline bool full_range_touch_regions(const NativeSetup &setup, const Voice &voice) {
    if (setup.layout != NativeSetupLayout::legacy || setup.filter_entries.front() != FilterEntry::reference)
        return false;

    std::array<bool, 256> used{};
    for (const auto &r : voice.regions) {
        if (r.original_pitch || r.fade != 0U || r.low_key_number > r.high_key_number)
            return false;
        for (unsigned key = r.low_key_number; key <= r.high_key_number; ++key) {
            if (used[key])
                return false;
            used[key] = true;
        }
    }
    return true;
}

struct FullRangeTouchBand {
    std::uint8_t low, high, level;
    std::int8_t sensitivity, offset;
};

inline constexpr FullRangeTouchBand soft_touch{1, 52, 66, 53, 22};
inline constexpr FullRangeTouchBand hard_touch{53, 127, 127, 120, -3};

inline std::optional<TimbreGain> full_range_gain(const Timbre &t, const SampleSpec &sample, bool owner,
                                                 bool allow_bands) {
    if (!owner || t.volume != 99U || t.velocity_curve_switch != 1U || t.filter_slot != 0U || t.tune < -20 ||
        t.tune > 20 || t.native_lfo != std::array<std::uint8_t, 3>{} ||
        t.velocity_curve != std::array<std::uint8_t, 6>{0, 50, 50, 99, 99, 0} ||
        *sample.parameters.root_key < *sample.parameters.key_low ||
        *sample.parameters.root_key > *sample.parameters.key_high)
        return std::nullopt;
    // Measured single-Sample fit for media or Volumes that cannot hold two descriptors.
    return TimbreGain{
        allow_bands ? soft_touch.level : std::uint8_t{127},
        allow_bands
            ? TimbreTouch{soft_touch.sensitivity, 0, soft_touch.offset,
                          "Exclusive velocity bands approximate the Timbre touch response and share Wave Data"}
            : TimbreTouch{95, 22, -1,
                          "A compact Sample velocity curve approximates Timbre touch; soft and middle strikes can "
                          "differ by several dB"}};
}

inline void set_full_range_band(SampleSpec &sample, FullRangeTouchBand band) {
    auto &p = sample.parameters;
    p.velocity_low = band.low;
    p.velocity_high = band.high;
    p.level = band.level;
    p.velocity_sensitivity = band.sensitivity;
    p.velocity_low_limit = std::uint8_t{0};
    p.velocity_offset = band.offset;
}

} // namespace axk::tx16w::a_series::detail
