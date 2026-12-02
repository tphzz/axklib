#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>

#include "axklib/conversion/tx16w_to_a_series/plan.hpp"
#include "full_range_touch.hpp"

namespace axk::tx16w::a_series::detail {

struct PitchLfoOwners {
    std::set<std::uint8_t> performances;
    std::set<std::uint8_t> dry_voices;
    std::set<std::uint8_t> modulated_voices;
};

inline PitchLfoOwners pitch_lfo_owners(const NativeSetup &setup,
                                       const std::map<std::uint8_t, const Timbre *> &timbres) {
    PitchLfoOwners out;
    std::set<std::uint8_t> eligible;
    for (const auto &voice : setup.voices) {
        if (!voice.regions.empty() && std::ranges::all_of(voice.regions, [&](const auto &region) {
                const auto timbre = timbres.find(region.timbre_slot);
                return !region.original_pitch && timbre != timbres.end() &&
                       timbre->second->native_lfo == std::array<std::uint8_t, 3>{};
            }))
            eligible.insert(voice.slot);
    }
    for (const auto &p : setup.performances) {
        const auto routed = [](const auto &a) { return a.voice_slot != 0xffU && a.receive_channel <= 16U; };
        const auto assignments = p.assignment_candidates(setup.layout);
        const bool wet =
            setup.layout == NativeSetupLayout::legacy && p.native_header == std::array<std::uint8_t, 2>{} &&
            p.native_controls == std::array<std::uint8_t, 6>{35, 0, 1, 0, 0, 2} &&
            std::ranges::all_of(assignments,
                                [&](const auto &a) { return !routed(a) || eligible.contains(a.voice_slot); });
        if (wet)
            out.performances.insert(p.slot);
        for (const auto &a : assignments) {
            if (routed(a))
                (wet ? out.modulated_voices : out.dry_voices).insert(a.voice_slot);
        }
    }
    return out;
}

inline void set_performance_vibrato(SampleSpec &sample) {
    auto &lfo = sample.parameters.lfo;
    lfo.wave = std::uint8_t{1};
    lfo.speed = std::uint8_t{72};
    lfo.pitch_mod_depth = std::uint8_t{4};
    lfo.delay_time = std::uint8_t{0};
    lfo.key_on_sync = false;
}

inline std::optional<std::uint8_t> centered_single_voice_owner(const Performance &p, NativeSetupLayout layout) {
    if (layout != NativeSetupLayout::legacy || p.bank_layout != layout ||
        p.native_header != std::array<std::uint8_t, 2>{} || p.native_multiple_output_switch != 0U ||
        p.native_controls[4] != 0U || p.native_controls[5] != 0U)
        return std::nullopt;
    const auto voice = p.voices.front().voice_slot;
    // Only the measured centered, same-Voice 16-slot polyphony layout.
    if (voice >= 32U || !std::ranges::all_of(p.voices, [voice](const auto &a) {
            return a.voice_slot == voice && a.receive_channel == 16U && a.alternative_group == 0U &&
                   a.audio_output == 3U && a.volume == 99U && a.detune == 0 && a.transpose == 0;
        }))
        return std::nullopt;
    return voice;
}

struct TouchOwners {
    bool centered{};
    bool other{};
};

inline TouchOwners touch_owners(const NativeSetup &setup, const Voice &voice) {
    TouchOwners result;
    if (setup.layout != NativeSetupLayout::legacy)
        return result;
    for (const auto &p : setup.performances) {
        if (centered_single_voice_owner(p, setup.layout) == voice.slot)
            result.centered = true;
        else if (std::ranges::any_of(p.assignment_candidates(setup.layout), [&](const auto &a) {
                     return a.voice_slot == voice.slot && a.receive_channel <= 16U;
                 }))
            result.other = true;
    }
    return result;
}

struct TouchMember {
    std::optional<TimbreGain> gain;
    bool bands;
    std::size_t first_notice;
    std::size_t end_notice;
};

inline TouchMember touch_member(const Timbre &t, const SampleSpec &s, bool bands, bool piano, std::size_t first,
                                std::size_t end) {
    if (auto gain = full_range_gain(t, s, bands, true))
        return {gain, true, first, end};
    const bool use_piano = piano && t.velocity_curve_switch == 1 && t.velocity_curve == piano_curve;
    return {use_piano
                ? timbre_gain(t, true, true, *s.parameters.key_low, *s.parameters.root_key, *s.parameters.key_high)
                : std::nullopt,
            false, first, end};
}

template <typename AvailableName>
std::optional<std::string> append_touch_bank(ImportPlan &plan, const SampleBankSpec &original,
                                             const std::string &voice_id, std::size_t first_sample,
                                             std::span<const TouchMember> members, AvailableName &&name) {
    if (std::ranges::none_of(members, [](const auto &m) { return m.gain.has_value(); }))
        return std::nullopt;
    // Native Banks cannot share a member Sample. Share the Wave Data instead.
    auto bank = original;
    bank.name = name("TOUCH " + original.name, true);
    for (std::size_t offset = 0U; offset < members.size(); ++offset) {
        auto sample = plan.samples.at(first_sample + offset);
        const auto &member = members[offset];
        const auto &source_id = plan.source_objects.at("sample:" + sample.name);
        sample.name = name("TOUCH " + sample.name, false);
        for (auto i = member.first_notice; i < member.end_notice; ++i) {
            auto n = plan.notices.at(i);
            if (member.gain && n.source_parameter == "timbre_volume" && n.disposition == MappingDisposition::omitted)
                continue;
            n.target_object = sample.name;
            plan.notices.push_back(std::move(n));
        }
        if (member.gain) {
            if (member.bands)
                set_full_range_band(sample, soft_touch);
            else
                set_timbre_gain(sample.parameters, *member.gain);
            plan.notices.push_back({MappingDisposition::approximated, source_id,
                                    member.bands ? "timbre_touch_bands" : "timbre_velocity_curve", sample.name,
                                    "Sample velocity response", std::string{member.gain->touch->message}});
        }
        if (member.bands) {
            auto hard = sample;
            hard.name = name("HARD " + sample.name, false);
            set_full_range_band(hard, hard_touch);
            plan.source_objects.emplace("sample:" + hard.name, source_id);
            bank.member_samples.push_back(hard.name);
            plan.samples.push_back(std::move(hard));
        }
        plan.source_objects.emplace("sample:" + sample.name, source_id);
        bank.member_samples.at(offset) = sample.name;
        plan.samples.push_back(std::move(sample));
    }
    const auto bank_name = bank.name;
    plan.source_objects.emplace("sample-bank:" + bank_name, voice_id);
    plan.sample_banks.push_back(std::move(bank));
    return bank_name;
}

using VoiceBanks = std::map<std::uint8_t, std::string>;

inline std::optional<VoiceBanks> select_touch_bank(const Performance &p, NativeSetupLayout layout,
                                                   const VoiceBanks &plain, const VoiceBanks &variants) {
    if (variants.empty())
        return std::nullopt;
    if (const auto voice = centered_single_voice_owner(p, layout)) {
        if (const auto bank = variants.find(*voice); bank != variants.end()) {
            auto banks = plain;
            banks.at(*voice) = bank->second;
            return banks;
        }
    }
    return std::nullopt;
}

} // namespace axk::tx16w::a_series::detail
