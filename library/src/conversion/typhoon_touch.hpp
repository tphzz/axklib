#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "typhoon_instruments.hpp"

namespace axk::conversion::typhoon_to_a_series {

inline bool unmodulated_amplitude(const typhoon::Region &region) {
    return region.modulation_understood && std::ranges::none_of(region.modulation, [](const auto &row) {
               return row.active() && (row.target == 1 || row.target == 4 || row.target == 5);
           });
}

inline bool unmodulated_touch(const typhoon::Region &r) {
    return r.trigger == typhoon::TriggerMode::normal && unmodulated_amplitude(r) &&
           std::ranges::none_of(r.modulation, [](const auto &row) { return row.active() && row.source <= 1; });
}

struct SampleTouch {
    std::int8_t sensitivity;
    std::uint8_t low_limit;
    std::int8_t offset;
};

inline std::optional<SampleTouch> approximate_velocity(const typhoon::Region &r) {
    if (!unmodulated_touch(r))
        return std::nullopt;
    // The offset fits were measured across the full playing range, not velocity-switched layers.
    if (r.velocity_low > 1 || r.velocity_high != 127) {
        if (r.raw_group_volume == 0 && r.velocity_endpoint == 96 &&
            (r.velocity_sensitivity == 31 || r.velocity_sensitivity == 32))
            return SampleTouch{80, 0, 0};
        return std::nullopt;
    }
    if (const auto g = r.raw_group_volume; g != 0) {
        // Only these attenuation/touch pairs have independent mixed-gain checks.
        const bool shared = g == 7 || g == 8 || g == 25 || g == 50;
        const bool measured31 = r.velocity_sensitivity == 31 && (shared || g == 9);
        const bool measured32 = r.velocity_sensitivity == 32 && (shared || g == 5 || g == 6 || g == 12 || g == 14);
        if (!measured31 && !measured32)
            return std::nullopt;
    }
    if (r.velocity_sensitivity == 31 && r.velocity_endpoint == 96)
        return SampleTouch{127, 15, 22};
    if (r.velocity_sensitivity == 32 && r.velocity_endpoint == 96)
        return SampleTouch{116, 13, 17};
    if (r.velocity_sensitivity == 63 && r.velocity_endpoint == 109)
        return SampleTouch{127, 23, -12};
    return std::nullopt;
}

inline bool centered_touch_entry(const typhoon::Item &performance, const typhoon::Part &part) {
    constexpr std::array<std::uint8_t, 4> settings{0, 255, 4, 0};
    constexpr std::array<std::uint8_t, 6> routing{3, 0, 0, 7, 2, 0};
    return !performance.additional_instrument_settings && performance.performance_parameters == settings &&
           performance.parts.size() == 1 && part.channel == 0 && part.volume_attenuation == 0 &&
           part.native_key_low == 0 && part.native_key_high == 108 && part.fine_steps == 0 &&
           (part.transpose == 0 || part.transpose == 12) && part.routing == routing;
}

struct TouchBand {
    std::uint8_t high, level;
    std::int8_t sensitivity, offset;
    std::uint8_t low_limit{};
};

inline std::span<const TouchBand> touch_bands(std::uint8_t endpoint) {
    // Stepped velocity bands fitted to the destination integer gain curve.
    // Ranges are consecutive from 1 (Note On) through 127, ending at full gain.
    static constexpr TouchBand endpoint_96[]{
        {16, 29, 73, 12},   {29, 52, 91, 0},   {38, 56, 86, -3},  {53, 114, 110, -19}, {64, 100, 77, -24},
        {75, 107, 22, -63}, {83, 110, 8, -76}, {89, 127, 7, -86}, {93, 122, 0, 0},     {127, 127, 0, 0}};
    static constexpr TouchBand endpoint_103[]{{18, 29, 73, 12},   {32, 51, 90, -1},   {50, 77, 97, -13},
                                              {66, 107, 70, -38}, {76, 119, 39, -61}, {89, 127, 22, -75},
                                              {95, 127, 7, -92},  {99, 122, 0, 0},    {127, 127, 0, 0}};
    static constexpr TouchBand endpoint_127[]{{15, 30, 123, 32, 2},    {31, 32, 57, -4, 18},  {47, 45, 57, -20, 34},
                                              {63, 64, 57, -36, 50},   {79, 90, 57, -52, 66}, {95, 127, 57, -68, 82},
                                              {111, 127, 23, -95, 99}, {119, 127, 7, -114},   {127, 127, 96, -4}};
    if (endpoint == 96)
        return endpoint_96;
    if (endpoint == 103)
        return endpoint_103;
    if (endpoint == 127)
        return endpoint_127;
    return {};
}

inline std::size_t steep_touch_member_count(const typhoon::Item &voice) {
    constexpr std::array<std::uint8_t, 8> routing{254, 1, 0, 0, 3, 0, 0, 7};
    std::array<bool, 128> used{};
    std::size_t count = 0;
    if (voice.additional_instrument_settings)
        return 0;
    for (const auto &r : voice.regions) {
        const auto bands = touch_bands(r.velocity_endpoint);
        // Endpoint 127 uses a separate, stronger envelope and ownership guard.
        if (r.velocity_endpoint == 127 || bands.empty() || r.velocity_sensitivity != 63 || r.velocity_low > 1 ||
            r.velocity_high != 127 || r.raw_group_volume != 0 || r.raw_key_scaling != 3 || r.filter.assigned() ||
            !r.plain_wave_split || !unmodulated_touch(r) || r.trigger_and_output != routing ||
            r.midi_low > r.midi_high || r.midi_high >= used.size())
            return 0;
        for (unsigned key = r.midi_low; key <= r.midi_high; ++key)
            if (std::exchange(used[key], true))
                return 0;
        count += bands.size();
    }
    return count;
}

template <typename AvailableName>
void append_touch_bands(const SampleSpec &sample, std::span<const TouchBand> bands, a_series::authoring::Bundle &bundle,
                        std::vector<std::string> &members, Report &report, AvailableName &&name) {
    auto original = std::move(report.actions.back());
    report.actions.pop_back();
    std::uint8_t low = 1;
    for (const auto &band : bands) {
        auto zone = sample;
        if (low != 1)
            zone.name = name(sample.name);
        auto action = original;
        action.name = zone.name;
        auto &p = zone.parameters;
        p.velocity_low = low;
        p.velocity_high = band.high;
        p.level = band.level;
        p.velocity_sensitivity = band.sensitivity;
        p.velocity_low_limit = band.low_limit;
        p.velocity_offset = band.offset;
        for (auto &d : action.details) {
            if (d.label == "Velocity range")
                d.value = std::format("{}..{}", low, band.high);
            else if (d.label == "Sample Level")
                d.value = std::to_string(band.level);
        }
        action.details.push_back({"Velocity sensitivity", std::format("{} (approximate)", band.sensitivity)});
        action.details.push_back({"Velocity low limit", std::to_string(band.low_limit)});
        action.details.push_back({"Velocity offset", std::to_string(band.offset)});
        members.push_back(zone.name);
        bundle.samples.push_back(std::move(zone));
        report.actions.push_back(std::move(action));
        low = static_cast<std::uint8_t>(band.high + 1U);
    }
}
} // namespace axk::conversion::typhoon_to_a_series
