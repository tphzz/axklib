#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <utility>

#include "axklib/conversion/tx16w_to_a_series/plan.hpp"
#include "axklib/program_assignment_parameters.hpp"

namespace axk::tx16w::a_series::detail {

inline bool uses_two_lane_leaders(const Performance &p, NativeSetupLayout layout) {
    if (p.stereo_octave_layers(layout))
        return true;
    const auto &voices = p.voices;
    if (layout != NativeSetupLayout::legacy || p.bank_layout != NativeSetupLayout::legacy ||
        p.native_multiple_output_switch != 0U || p.native_header != std::array<std::uint8_t, 2>{} ||
        voices[0].voice_slot >= 32U || voices[0].audio_output > 1U || voices[8].audio_output != 2U)
        return false;
    for (std::size_t i = 0; i < voices.size(); ++i) {
        const auto &part = voices[i];
        if (part.alternative_group != i / 8U || part.voice_slot != voices[0].voice_slot ||
            part.receive_channel != 16U || part.volume != 99U || part.transpose != 0 ||
            ((i != 0U && i != 8U) && (part.audio_output != 3U || part.detune != 0)))
            return false;
    }
    return true;
}

inline std::optional<std::int8_t> measured_leader_detune(std::int8_t detune) {
    if (detune < -7 || detune > 7)
        return std::nullopt;
    // Direct Yamaha OS 2.06 detune mapping; keep -1 at -6 ticks for stereo balance.
    constexpr std::array<std::int8_t, 15> ticks{-24, -21, -19, -15, -13, -9, -6, 0, 0, 3, 6, 8, 12, 14, 18};
    return ticks[static_cast<std::size_t>(static_cast<int>(detune) + 7)];
}

inline void set_input_transpose(ProgramAssignmentParameters &parameters, std::int8_t native_transpose) {
    const int shift = -native_transpose;
    // The native split lookup accepts notes 13..108 AFTER the transpose.
    parameters.key_shift = static_cast<std::int8_t>(shift);
    parameters.key_low = static_cast<std::uint8_t>(std::max(0, 13 + shift));
    parameters.key_high = static_cast<std::uint8_t>(std::min(127, 108 + shift));
}

template <typename AvailableName>
bool append_layered_routes(ImportPlan &plan, ProgramSpec &program, const Performance &source, NativeSetupLayout layout,
                           const std::string &id, const std::map<std::uint8_t, std::string> &banks,
                           std::map<std::string, std::string> &secondary_banks, AvailableName &&name) {
    if (!uses_two_lane_leaders(source, layout))
        return false;
    const auto bank = banks.find(source.voices[0].voice_slot);
    if (bank == banks.end())
        return false;

    const auto loss = [&](std::string field, std::string target, std::string message) {
        plan.notices.push_back(
            {MappingDisposition::omitted, id, std::move(field), program.name, std::move(target), std::move(message)});
    };
    const bool left_enabled = source.voices[0].audio_output != 0U;
    std::string right_bank = bank->second;
    if (left_enabled) {
        // Use independently addressable Bank and Sample descriptors; one Sample cannot belong to two Banks.
        auto [other, inserted] = secondary_banks.try_emplace(bank->second);
        if (inserted) {
            auto clone = *std::ranges::find(plan.sample_banks, bank->second, &SampleBankSpec::name);
            clone.name = name("R " + clone.name, true);
            for (auto &member : clone.member_samples) {
                auto sample = *std::ranges::find(plan.samples, member, &SampleSpec::name);
                sample.name = name("R " + member, false);
                plan.source_objects.emplace("sample:" + sample.name, plan.source_objects.at("sample:" + member));
                member = sample.name;
                plan.samples.push_back(std::move(sample));
            }
            plan.source_objects.emplace("sample-bank:" + clone.name,
                                        plan.source_objects.at("sample-bank:" + bank->second));
            other->second = clone.name;
            plan.sample_banks.push_back(std::move(clone));
        }
        right_bank = other->second;
    }
    const auto append = [&](const PerformanceVoice &leader, const std::string &target, std::int8_t pan) {
        ProgramAssignmentSpec row{"SBAC", target};
        row.parameters.receive = ProgramReceiveInherit{};
        row.parameters.pan_offset = pan;
        row.parameters.output1_level_offset =
            std::int8_t{-20}; // Effective dry level 107 compensates the 2.50 dB hard-pan boost.
        row.parameters.fine_tune_offset = measured_leader_detune(leader.detune);
        if (leader.transpose != 0)
            set_input_transpose(row.parameters, leader.transpose);
        if (!row.parameters.fine_tune_offset)
            loss("performance_detune", "Program Fine Tune Offset",
                 "TX16W detune " + std::to_string(leader.detune) + " is outside the measured settings");
        program.assignments.push_back(std::move(row));
    };
    if (left_enabled)
        append(source.voices[0], bank->second, -63);
    append(source.voices[8], right_bank, 63);
    plan.notices.push_back({MappingDisposition::approximated, id, "performance_voice_controls", program.name,
                            "Program assignment controls",
                            "TX16W group leaders are reproduced as independent stereo "
                            "assignments with dry level compensation; Omni follows "
                            "the destination receive setting"});
    loss("performance_allocation", "voice allocation",
         "The TX16W eight-slot polyphony and voice-stealing behavior in each linked group are not reproduced");
    if (source.native_controls[4] != 0U)
        loss("performance_amplitude_modulation", "amplitude modulation",
             "TX16W Performance LFO amplitude modulation is not reproduced");
    return true;
}

inline bool static_transpose(const Performance &performance, NativeSetupLayout layout, const auto &assignments,
                             const PerformanceVoice &part) {
    if (performance.bank_layout != layout || performance.native_header != std::array<std::uint8_t, 2>{} ||
        performance.native_multiple_output_switch != 0U || part.alternative_group >= 16U || part.transpose < -24 ||
        part.transpose > 24)
        return false;
    if (layout == NativeSetupLayout::version_0200)
        return assignments.size() == 1U; // The qualified linked shape reduces to its leader.
    return std::ranges::count(assignments, part.alternative_group, &PerformanceVoice::alternative_group) == 1 &&
           std::ranges::count(assignments, part.voice_slot, &PerformanceVoice::voice_slot) == 1;
}

inline std::optional<std::int8_t> centered_performance_volume(const Performance &p, NativeSetupLayout layout,
                                                              const auto &assignments, const PerformanceVoice &part) {
    if (layout != NativeSetupLayout::legacy || p.bank_layout != layout ||
        p.native_header != std::array<std::uint8_t, 2>{} || p.native_multiple_output_switch != 0U ||
        p.native_controls[4] != 0U || p.native_controls[5] != 0U || part.audio_output != 3U || part.detune != 0 ||
        part.transpose != 0)
        return std::nullopt;

    const bool singleton =
        part.alternative_group < 16U &&
        std::ranges::count(assignments, part.voice_slot, &PerformanceVoice::voice_slot) == 1 &&
        std::ranges::count(p.voices, part.alternative_group, &PerformanceVoice::alternative_group) == 1;
    const bool linked = &part == &p.voices.front() && part.alternative_group == 0U && part.receive_channel == 16U &&
                        std::ranges::all_of(std::span{p.voices}.subspan(1U), [&](const auto &follower) {
                            return follower.voice_slot == part.voice_slot && follower.alternative_group == 0U &&
                                   follower.receive_channel == 16U && follower.audio_output == 3U &&
                                   follower.volume == 99U && follower.detune == 0 && follower.transpose == 0;
                        });
    if (!singleton && !linked)
        return std::nullopt;

    // Measured 2.06 codes, not interpolated. The dry feed attenuates after member Level and velocity.
    switch (part.volume) {
    case 75:
        return std::int8_t{-61};
    case 80:
        return std::int8_t{-48};
    case 84:
    case 85:
        return std::int8_t{-41};
    case 88:
        return std::int8_t{-33};
    case 90:
    case 91:
        return std::int8_t{-20};
    case 92:
        return std::int8_t{-15};
    case 93:
    case 94:
        return std::int8_t{-13};
    case 95:
    case 96:
        return std::int8_t{-8};
    case 97:
        return std::int8_t{-5};
    case 98:
        return std::int8_t{0};
    default:
        return std::nullopt;
    }
}

inline bool centered_banks_form_key_split(const ImportPlan &plan, const Performance &performance,
                                          const auto &assignments, const std::map<std::uint8_t, std::string> &banks) {
    if (assignments.size() != 2U || &assignments[0] != &performance.voices[0] ||
        &assignments[1] != &performance.voices[8] ||
        (performance.voices[0].volume != 92U && performance.voices[8].volume != 92U))
        return false;

    const auto extent = [&](std::size_t leader) -> std::optional<std::pair<std::uint8_t, std::uint8_t>> {
        const auto target = banks.find(performance.voices[leader].voice_slot);
        if (target == banks.end())
            return std::nullopt;
        const auto bank = std::ranges::find(plan.sample_banks, target->second, &SampleBankSpec::name);
        if (bank == plan.sample_banks.end() || bank->member_samples.empty() || bank->parameter_overrides)
            return std::nullopt;
        std::uint8_t low = 127, high = 0;
        for (const auto &member : bank->member_samples) {
            const auto sample = std::ranges::find(plan.samples, member, &SampleSpec::name);
            if (sample == plan.samples.end() || !sample->parameters.key_low || !sample->parameters.key_high ||
                sample->parameters.key_crossfade.value_or(false))
                return std::nullopt;
            low = std::min(low, *sample->parameters.key_low);
            high = std::max(high, *sample->parameters.key_high);
        }
        return std::pair{low, high};
    };
    const auto first = extent(0U), second = extent(8U);
    return first && second && (first->second < second->first || second->second < first->first);
}

inline bool append_distinct_voices(ImportPlan &plan, ProgramSpec &program, const Performance &performance,
                                   NativeSetupLayout layout, const auto &assignments,
                                   const std::map<std::uint8_t, std::string> &banks, const std::string &id) {
    std::set<std::uint8_t> assigned;
    bool omitted_transpose = false;
    bool mapped_gain = false;
    const bool key_split = centered_banks_form_key_split(plan, performance, assignments, banks);
    for (const auto &source : assignments) {
        const auto bank = banks.find(source.voice_slot);
        if (bank == banks.end())
            continue;
        if (!assigned.emplace(source.voice_slot).second) {
            omitted_transpose |= source.transpose != 0;
            continue;
        }
        ProgramAssignmentSpec row{"SBAC", bank->second};
        if (source.receive_channel == 16U) {
            row.parameters.receive = ProgramReceiveInherit{};
        } else if (source.receive_channel < 16U) {
            row.parameters.receive =
                ProgramReceiveChannel{MidiPort::a, static_cast<std::uint8_t>(source.receive_channel + 1U)};
        } else {
            plan.notices.push_back({MappingDisposition::omitted, id, "receive_channel", program.name, "receive channel",
                                    "TX16W receive channel is outside its native 0..16 range"});
            continue;
        }
        if (source.transpose != 0) {
            if (static_transpose(performance, layout, assignments, source))
                set_input_transpose(row.parameters, source.transpose);
            else
                omitted_transpose = true;
        }
        // The dual-leader gain offset at Volume 92 applies only to disjoint key splits, not overlapping layers.
        if (const auto gain = key_split && source.volume == 92U
                                  ? std::optional<std::int8_t>{std::int8_t{-17}}
                                  : centered_performance_volume(performance, layout, assignments, source)) {
            mapped_gain = true;
            row.parameters.output1_level_offset = gain;
            plan.notices.push_back({MappingDisposition::approximated, id, "performance_volume", program.name,
                                    "Program Output 1 Level Offset",
                                    "Measured centered TX16W Performance Volume " + std::to_string(source.volume) +
                                        " is approximated on the dry feed for " + bank->second +
                                        "; Sample Level is unchanged"});
        }
        program.assignments.push_back(std::move(row));
    }
    if (omitted_transpose)
        plan.notices.push_back({MappingDisposition::omitted, id, "performance_transpose", program.name,
                                "Program Key Shift",
                                "TX16W transpose is not transferred for cycling, ambiguous, or out-of-range groups"});
    return mapped_gain;
}
} // namespace axk::tx16w::a_series::detail
