#include "axklib/conversion/tx16w_to_a_series/plan.hpp"
#include "filter_entry.hpp"
#include "full_range_touch.hpp"
#include "performance_routing.hpp"
#include "timbre_envelope.hpp"
#include "timbre_gain.hpp"
#include "timbre_playback.hpp"
#include "voice_variants.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace axk::tx16w::a_series {
namespace {

Error mapping_error(std::string message) {
    return make_error(ErrorCode::invalid_argument, ErrorCategory::object, std::move(message));
}

std::string uppercase(std::string value) {
    std::ranges::transform(value, value.begin(),
                           [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
    return value;
}

std::string wave_stem(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    auto base = path.substr(slash == std::string_view::npos ? 0U : slash + 1U);
    const auto dot = base.find_last_of('.');
    if (dot != std::string_view::npos)
        base = base.substr(0U, dot);
    auto result = uppercase(std::string{base});
    std::ranges::replace(result, '_', ' ');
    while (!result.empty() && result.back() == ' ')
        result.pop_back();
    return result;
}

std::string wave_symbol(std::string value) {
    value = uppercase(std::move(value));
    std::ranges::replace(value, '_', ' ');
    while (!value.empty() && value.back() == ' ')
        value.pop_back();
    return value;
}

bool is_compressed_wave_file(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    const auto base = path.substr(slash == std::string_view::npos ? 0U : slash + 1U);
    const auto dot = base.find_last_of('.');
    return dot != std::string_view::npos && dot + 1U < base.size() &&
           static_cast<char>(std::toupper(static_cast<unsigned char>(base[dot + 1U]))) == 'C';
}

std::string unique_name(std::string_view source, std::size_t maximum, std::set<std::string, std::less<>> &used) {
    std::string base{source.substr(0U, std::min(maximum, source.size()))};
    while (!base.empty() && base.back() == ' ')
        base.pop_back();
    if (base.empty())
        base = "TX16W";
    if (used.emplace(uppercase(base)).second)
        return base;
    for (std::size_t suffix = 2U;; ++suffix) {
        const auto suffix_text = " " + std::to_string(suffix);
        const auto prefix_size = maximum > suffix_text.size() ? maximum - suffix_text.size() : 0U;
        auto candidate = base.substr(0U, std::min(prefix_size, base.size())) + suffix_text;
        if (used.emplace(uppercase(candidate)).second)
            return candidate;
    }
}

std::uint32_t target_rate(std::uint32_t source) {
    return *std::ranges::min_element(supported_sampler_sample_rates, {}, [source](std::uint32_t candidate) {
        return candidate > source ? candidate - source : source - candidate;
    });
}

std::uint32_t scale_frames(std::uint64_t frames, std::uint32_t source_rate, std::uint32_t destination_rate) {
    const auto scaled = (static_cast<std::uint64_t>(frames) * destination_rate + source_rate / 2U) / source_rate;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(scaled, std::numeric_limits<std::uint32_t>::max()));
}

struct LoopTranslation {
    std::uint32_t start_frame{};
    std::uint32_t length_frames{};
    AudioSamplerLoopMode mode{AudioSamplerLoopMode::forward_one_shot};
};

LoopTranslation translate_loop(const Wave &wave, std::uint32_t destination_rate) {
    if (!wave.looped || wave.repeat_frames == 0U)
        return {};

    const auto total_source_frames = static_cast<std::uint64_t>(wave.attack_frames) + wave.repeat_frames;
    const auto total_frames = scale_frames(total_source_frames, wave.sample_rate, destination_rate);
    if (total_frames == 0U)
        return {};

    const auto scaled_attack = scale_frames(wave.attack_frames, wave.sample_rate, destination_rate);
    const auto start_frame = std::min(scaled_attack, total_frames - 1U);
    return {start_frame, total_frames - start_frame, AudioSamplerLoopMode::forward_loop};
}

std::optional<std::uint8_t> packed_note(unsigned key, unsigned minimum, unsigned maximum) {
    if (key < minimum || key > maximum || (key & 3U) == 3U)
        return std::nullopt;
    return static_cast<std::uint8_t>(3U * (key >> 2U) + (key & 3U) + 1U);
}

std::optional<std::uint8_t> original_pitch_note(std::uint16_t pitch) {
    const auto key = static_cast<unsigned>(pitch) >> 6U;
    // Whole semitones also use the low six bits (e.g. MIDI 60 = 0x13aa).
    if ((pitch & 63U) != (key & 3U) * 21U)
        return std::nullopt;
    return packed_note(key, 0U, 0xa6U);
}

void notice(ImportPlan &plan, MappingDisposition disposition, std::string source_object, std::string source_parameter,
            std::string target_object, std::string target_parameter, std::string message) {
    plan.notices.push_back({disposition, std::move(source_object), std::move(source_parameter),
                            std::move(target_object), std::move(target_parameter), std::move(message)});
}

struct SetupMaps {
    std::map<std::uint8_t, const Timbre *> timbres;
    std::map<std::uint8_t, std::string> banks;
    std::map<std::uint8_t, std::string> modulated_banks;
    detail::VoiceBanks touch_banks;
    std::map<std::uint8_t, std::size_t> waves;
    std::map<std::uint8_t, std::string> wave_names;
};

void map_timbre(const Timbre &timbre, std::string_view id, SampleSpec &sample, ImportPlan &plan, bool legacy,
                bool neutral_region, int fixed_tune, const std::optional<detail::TimbreGain> &full_touch, bool banded) {
    if (const auto gain = full_touch ? full_touch
                                     : detail::timbre_gain(timbre, legacy, neutral_region, *sample.parameters.key_low,
                                                           *sample.parameters.root_key, *sample.parameters.key_high)) {
        detail::set_timbre_gain(sample.parameters, *gain);
        if (const auto &touch = gain->touch)
            notice(plan, MappingDisposition::approximated, std::string{id},
                   full_touch ? (banded ? "timbre_touch_bands" : "timbre_touch_compact") : "timbre_velocity_curve",
                   sample.name, "Sample velocity response", std::string{touch->message});
        if (timbre.volume == 1)
            notice(plan, MappingDisposition::approximated, std::string{id}, "timbre_volume", sample.name,
                   "Sample Level", "The closest available Sample Level is about 1.2 dB louder than Timbre Volume 1");
    } else if (timbre.native_velocity_bias_mode != 0 && timbre.velocity_curve_switch != 0) {
        notice(plan, MappingDisposition::omitted, std::string{id}, "timbre_velocity_mode", sample.name,
               "Sample velocity response",
               timbre.native_velocity_bias_mode == 1 && timbre.velocity_curve_switch == 1
                   ? "The Timbre's velocity-dependent fade is not transferred; held notes can remain louder"
                   : "Unsupported Timbre velocity-bias mode; its velocity response is not transferred");
    } else {
        notice(plan, MappingDisposition::omitted, std::string{id}, "timbre_volume", sample.name, "Sample Level",
               "Timbre Volume outside 0..99 or with an active velocity curve is not transferred");
    }
    if (timbre.tune < -200 || timbre.tune > 200) {
        notice(plan, MappingDisposition::omitted, std::string{id}, "timbre_tune", sample.name, "Sample tuning",
               "Timbre tuning is outside the supported signed range");
        return;
    }
    // Both samplers use 1024 units per octave. Carry whole semitones only if the native offset exceeds Fine.
    int coarse = 0;
    const int tune = timbre.tune + fixed_tune;
    int fine = tune;
    while (fine < -63 || fine > 63) {
        coarse += fine < 0 ? -1 : 1;
        fine = tune - (coarse * 256 + (coarse < 0 ? -1 : 1)) / 3;
    }
    sample.parameters.coarse_tune = static_cast<std::int8_t>(coarse);
    sample.parameters.fine_tune_cents = static_cast<std::int8_t>(fine);
}

std::optional<std::uint8_t> next_program_slot(const std::set<std::uint8_t> &occupied) {
    for (std::uint16_t slot = 1U; slot <= 128U; ++slot) {
        if (!occupied.contains(static_cast<std::uint8_t>(slot)))
            return static_cast<std::uint8_t>(slot);
    }
    return std::nullopt;
}

} // namespace

Result<ImportPlan> detail::plan_touch_import(const Inspection &inspection, const TargetInventory &target,
                                             ImportMode mode, bool allow_bands) {
    ImportPlan plan;
    for (const auto &source_notice : inspection.notices) {
        const auto disposition =
            source_notice.disposition == ParseNoticeDisposition::blocked     ? MappingDisposition::blocked
            : source_notice.disposition == ParseNoticeDisposition::defaulted ? MappingDisposition::defaulted
                                                                             : MappingDisposition::omitted;
        notice(plan, disposition, source_notice.source_object, source_notice.source_parameter, {}, {},
               source_notice.message);
    }
    std::map<std::string, std::vector<std::size_t>, std::less<>> source_waves;
    for (std::size_t index = 0U; index < inspection.waves.size(); ++index)
        source_waves[wave_stem(inspection.waves[index].name)].push_back(index);

    std::set<std::string, std::less<>> wave_names;
    std::set<std::string, std::less<>> sample_names;
    std::set<std::string, std::less<>> bank_names;
    std::set<std::string, std::less<>> program_names;
    for (const auto &name : target.wave_data_names)
        wave_names.insert(uppercase(name));
    for (const auto &name : target.sample_names)
        sample_names.insert(uppercase(name));
    for (const auto &name : target.sample_bank_names)
        bank_names.insert(uppercase(name));
    for (const auto &name : target.program_names)
        program_names.insert(uppercase(name));
    std::set<std::uint8_t> occupied(target.occupied_program_slots.begin(), target.occupied_program_slots.end());
    if (std::ranges::any_of(occupied, [](std::uint8_t slot) { return slot == 0U || slot > 128U; }))
        return std::unexpected{mapping_error("occupied A-series Program slots must be between 1 and 128")};
    const auto wave_id = [&](std::size_t index) {
        return inspection.wave_object_ids.empty() ? inspection.waves.at(index).name
                                                  : inspection.wave_object_ids.at(index);
    };

    if (mode == ImportMode::wave_data_only) {
        for (std::size_t index = 0U; index < inspection.waves.size(); ++index) {
            const auto &wave = inspection.waves[index];
            const auto rate = target_rate(wave.sample_rate);
            const auto loop = translate_loop(wave, rate);
            plan.wave_data.push_back({unique_name(wave_stem(wave.name), 16U, wave_names), index, rate, 60U,
                                      loop.start_frame, loop.length_frames, loop.mode});
            notice(plan, MappingDisposition::defaulted, wave_id(index), "root_key", plan.wave_data.back().name,
                   "root_key", "Wave Data-only import defaults the A-series root key to C3 (60)");
        }
        return plan;
    }

    std::set<std::string, std::less<>> compressed_wave_symbols;
    for (const auto &unsupported : inspection.unsupported_files) {
        if (is_compressed_wave_file(unsupported)) {
            compressed_wave_symbols.insert(wave_stem(unsupported));
            notice(plan, MappingDisposition::omitted, unsupported, "compressed_wave_payload", {}, {},
                   "Compressed TX16W Wave data is present but is not decoded by the current import profile");
        } else {
            notice(plan, MappingDisposition::omitted, unsupported, "auxiliary_file", {}, {},
                   "TX16W auxiliary data is outside the current import profile");
        }
    }

    for (std::size_t setup_index = 0U; setup_index < inspection.setups.size(); ++setup_index) {
        const auto &setup = inspection.setups[setup_index];
        const auto report_filter = [&](std::uint8_t slot, const std::string &id, const std::string &name) {
            if (auto loss = tx16w::detail::filter_loss(slot, setup.filter_entries))
                notice(plan, MappingDisposition::omitted, id, "timbre_filter_slot", name, "Sample filter",
                       std::move(*loss));
        };
        const auto identity = [&](const auto &object, auto field) {
            if (inspection.setup_object_ids.empty())
                return object.name;
            return (inspection.setup_object_ids.at(setup_index).*field).at(object.slot);
        };
        SetupMaps maps;
        for (const auto &timbre : setup.timbres)
            maps.timbres.emplace(timbre.slot, &timbre);
        for (const auto &reference : setup.waves) {
            if (!inspection.resolved_setup_waves.empty()) {
                const auto &resolved = inspection.resolved_setup_waves.at(setup_index);
                if (const auto found = resolved.find(reference.slot); found != resolved.end()) {
                    maps.waves.emplace(reference.slot, found->second);
                    maps.wave_names.emplace(reference.slot, reference.name);
                }
                continue;
            }
            const auto found = source_waves.find(wave_symbol(reference.name));
            if (found == source_waves.end()) {
                const auto compressed = compressed_wave_symbols.contains(wave_symbol(reference.name));
                notice(plan, MappingDisposition::blocked, setup.name, "wave_slot", {}, "Wave Data",
                       compressed ? "Setup references TX16W Wave " + reference.name +
                                        " which is present only as unsupported compressed .Cnn data"
                                  : "Setup references TX16W Wave " + reference.name +
                                        " which is not present in the selected disk set");
                continue;
            }
            const auto source_index = std::ranges::find_if(found->second, [&](std::size_t index) {
                return inspection.waves[index].native_slot == reference.slot;
            });
            const auto source_slot_matches = std::ranges::count_if(found->second, [&](std::size_t index) {
                return inspection.waves[index].native_slot == reference.slot;
            });
            const auto all_slots_unknown = std::ranges::all_of(
                found->second, [&](std::size_t index) { return !inspection.waves[index].native_slot.has_value(); });
            if (source_slot_matches > 1 ||
                (source_slot_matches == 0 && !(all_slots_unknown && found->second.size() == 1U))) {
                notice(plan, MappingDisposition::blocked, setup.name, "wave_slot", {}, "Wave Data",
                       "Setup references TX16W Wave " + reference.name +
                           " which is ambiguous across the selected disk set");
                continue;
            }
            maps.waves.emplace(reference.slot, source_slot_matches == 1 ? *source_index : found->second.front());
            maps.wave_names.emplace(reference.slot, reference.name);
        }

        const auto lfo_owners = detail::pitch_lfo_owners(setup, maps.timbres);
        std::set<std::uint8_t> empty_voices;
        for (const auto &voice : setup.voices) {
            const auto voice_id = identity(voice, &Inspection::SetupIdentities::voices);
            const bool dry_owners = detail::neutral_release_owners(setup, voice);
            const auto touch_owners = detail::touch_owners(setup, voice);
            const bool full_range = touch_owners.centered && detail::full_range_touch_regions(setup, voice);
            const bool allow_voice_bands = allow_bands && voice.regions.size() <= maximum_sample_bank_members / 2U;
            const bool split_full_range = full_range && touch_owners.other && allow_voice_bands;
            const bool split_piano = !dry_owners && touch_owners.centered;
            SampleBankSpec bank;
            const auto first_sample = plan.samples.size();
            std::vector<std::uint8_t> filter_slots;
            std::vector<detail::TouchMember> touch_members;
            std::size_t empty_regions{};
            for (const auto &region : voice.regions) {
                const auto timbre = maps.timbres.find(region.timbre_slot);
                if (timbre == maps.timbres.end()) {
                    if (inspection.resolved_setup_waves.empty())
                        notice(plan, MappingDisposition::blocked, voice_id, "timbre_slot", {}, "Sample",
                               "Voice region references a missing TX16W Timbre slot");
                    continue;
                }
                const auto source_wave = maps.waves.find(timbre->second->wave_slot);
                if (source_wave == maps.waves.end()) {
                    const auto slot = timbre->second->wave_slot;
                    if (slot < setup.empty_wave_slots.size() && setup.empty_wave_slots[slot]) {
                        ++empty_regions;
                        notice(plan, MappingDisposition::omitted, voice_id, "empty_wave_region", {}, "Sample",
                               voice.name + ": omitted native keys " + std::to_string(region.low_key_number) + ".." +
                                   std::to_string(region.high_key_number) + " (empty Wave slot " +
                                   std::to_string(slot + 1U) + ")");
                    } else if (inspection.resolved_setup_waves.empty() &&
                               std::ranges::find(setup.waves, slot, &WaveReference::slot) == setup.waves.end()) {
                        notice(plan, MappingDisposition::blocked, voice_id, "wave_slot", {}, "Wave Data",
                               "Timbre references an unidentified Wave slot");
                    }
                    continue;
                }
                const auto root = region.original_pitch ? original_pitch_note(*region.original_pitch)
                                                        : packed_note(timbre->second->root_key_number, 0U, 0xa6U);
                const auto low = packed_note(region.low_key_number, 0x10U, 0x8eU);
                const auto high = packed_note(region.high_key_number, 0x10U, 0x8eU);
                if (!root || !low || !high) {
                    notice(plan, MappingDisposition::omitted, voice_id, "key_number", {}, "key range",
                           voice.name + ": omitted native keys " + std::to_string(region.low_key_number) + ".." +
                               std::to_string(region.high_key_number) +
                               (region.original_pitch ? ", region pitch word " : ", Timbre pitch byte ") +
                               std::to_string(region.original_pitch.value_or(timbre->second->root_key_number)) +
                               (root ? ": split outside the playable key range or invalid note code"
                                     : ": unsupported original pitch"));
                    continue;
                }
                const auto &wave = inspection.waves[source_wave->second];
                const auto wave_name = maps.wave_names.find(timbre->second->wave_slot);
                if (wave_name == maps.wave_names.end()) {
                    notice(plan, MappingDisposition::omitted,
                           identity(*timbre->second, &Inspection::SetupIdentities::timbres), "wave_slot", bank.name,
                           "Wave Data", "Timbre references an unnamed TX16W Wave slot");
                    continue;
                }
                if (bank.name.empty())
                    bank.name = unique_name(voice.name, 16U, bank_names);
                const auto wave_key = uppercase(wave_name->second);
                auto wave_plan =
                    std::ranges::find(plan.wave_data, source_wave->second, &WaveDataPlan::source_wave_index);
                if (wave_plan == plan.wave_data.end()) {
                    const auto name = unique_name(wave_key, 16U, wave_names);
                    const auto rate = target_rate(wave.sample_rate);
                    const auto loop = translate_loop(wave, rate);
                    plan.wave_data.push_back(
                        {name, source_wave->second, rate, *root, loop.start_frame, loop.length_frames, loop.mode});
                    wave_plan = std::prev(plan.wave_data.end());
                    if (rate != wave.sample_rate) {
                        notice(plan, MappingDisposition::approximated, wave_id(source_wave->second), "sample_rate",
                               name, "sample_rate", "TX16W sample rate is resampled to the nearest A-series rate");
                    }
                    if (wave.looped && wave.repeat_frames == 0U) {
                        notice(plan, MappingDisposition::defaulted, wave_id(source_wave->second), "repeat_frames", name,
                               "loop mode",
                               "TX16W loop flag has no repeat region; A-series playback defaults to one-shot");
                    }
                } else if (wave_plan->root_key != *root) {
                    notice(plan, MappingDisposition::approximated, wave_id(source_wave->second), "root_key",
                           wave_plan->name, "root_key",
                           "Shared Wave Data retains its first translated root key; each Sample "
                           "retains its own translated root key");
                }
                SampleSpec sample;
                sample.name = unique_name(timbre->second->name, 16U, sample_names);
                plan.source_objects.emplace("sample:" + sample.name,
                                            identity(*timbre->second, &Inspection::SetupIdentities::timbres));
                sample.waveform_id = wave_plan->name;
                sample.parameters.root_key = *root;
                sample.parameters.key_low = *low;
                sample.parameters.key_high = *high;
                const auto playback = detail::timbre_playback(*timbre->second, region.original_pitch.has_value());
                const bool stock_gate = playback.tracked || playback.fixed_tune.has_value();
                if (playback.fixed_tune)
                    sample.parameters.fixed_pitch = true;
                sample.parameters.loop_mode =
                    stock_gate && wave_plan->loop_mode == AudioSamplerLoopMode::forward_one_shot
                        ? AudioSamplerLoopMode::forward
                        : wave_plan->loop_mode;
                sample.parameters.loop_start_frame = wave_plan->loop_start_frame;
                sample.parameters.loop_length_frames = wave_plan->loop_length_frames;
                const auto timbre_id = identity(*timbre->second, &Inspection::SetupIdentities::timbres);
                const auto first_notice = plan.notices.size();
                if (region.original_pitch && timbre->second->native_playback_extension && !stock_gate)
                    notice(plan, MappingDisposition::omitted, timbre_id, "timbre_playback_extension", sample.name,
                           "Sample playback", "Non-neutral TX16W fixed-pitch or trigger extension is not transferred");
                const bool dry_region = !region.original_pitch && region.fade == 0 &&
                                        tx16w::detail::qualified_filter_zero(setup.filter_entries.front());
                const bool calibrated_region = dry_region && dry_owners;
                filter_slots.push_back(timbre->second->filter_slot);
                report_filter(filter_slots.back(), timbre_id, sample.name);
                const auto full_touch = detail::full_range_gain(*timbre->second, sample,
                                                                full_range && !touch_owners.other, allow_voice_bands);
                const bool banded = full_touch.has_value() && allow_voice_bands;
                map_timbre(*timbre->second, timbre_id, sample, plan, playback.tracked, calibrated_region,
                           playback.fixed_tune.value_or(0), full_touch, banded);
                if (playback.tracked)
                    detail::map_stock_envelope(*timbre->second, timbre_id, sample, plan, calibrated_region);
                if (banded)
                    detail::set_full_range_band(sample, detail::soft_touch);
                bank.member_samples.push_back(sample.name);
                plan.samples.push_back(std::move(sample));
                if (banded) {
                    auto hard = plan.samples.back();
                    hard.name = unique_name("HARD " + hard.name, 16U, sample_names);
                    detail::set_full_range_band(hard, detail::hard_touch);
                    plan.source_objects.emplace("sample:" + hard.name, timbre_id);
                    bank.member_samples.push_back(hard.name);
                    plan.samples.push_back(std::move(hard));
                    filter_slots.push_back(timbre->second->filter_slot);
                }
                if (region.fade != 0U) {
                    notice(plan, MappingDisposition::omitted, voice_id, "fade", plan.samples.back().name,
                           "key crossfade", "TX16W Voice Fade is preserved in the preview but is not authored");
                }
                if (split_piano || split_full_range)
                    touch_members.push_back(detail::touch_member(*timbre->second, plan.samples.back(), split_full_range,
                                                                 split_piano && dry_region, first_notice,
                                                                 plan.notices.size()));
            }
            if (empty_regions && empty_regions == voice.regions.size()) {
                empty_voices.insert(voice.slot);
                if (setup.performances.empty())
                    notice(plan, MappingDisposition::omitted, voice_id, "empty_voice", {}, "Sample Bank",
                           voice.name + ": omitted Voice because every region refers to an empty Wave slot");
            }
            if (!bank.member_samples.empty()) {
                maps.banks.emplace(voice.slot, bank.name);
                if (lfo_owners.modulated_voices.contains(voice.slot)) {
                    if (lfo_owners.dry_voices.contains(voice.slot)) {
                        // Sample modulation is not Program-local. Clone only the Bank and its
                        // descriptors; the original and the variant use the same Wave Data.
                        SampleBankSpec variant;
                        variant.name = unique_name("LFO " + bank.name, 16U, bank_names);
                        const auto end = plan.samples.size();
                        for (auto i = first_sample; i < end; ++i) {
                            auto sample = plan.samples[i];
                            const auto id = plan.source_objects.at("sample:" + sample.name);
                            sample.name = unique_name("LFO " + sample.name, 16U, sample_names);
                            report_filter(filter_slots.at(i - first_sample), id, sample.name);
                            detail::set_performance_vibrato(sample);
                            plan.source_objects.emplace("sample:" + sample.name, id);
                            variant.member_samples.push_back(sample.name);
                            plan.samples.push_back(std::move(sample));
                        }
                        maps.modulated_banks.emplace(voice.slot, variant.name);
                        plan.source_objects.emplace("sample-bank:" + variant.name, voice_id);
                        plan.sample_banks.push_back(std::move(variant));
                    } else {
                        for (auto i = first_sample; i < plan.samples.size(); ++i)
                            detail::set_performance_vibrato(plan.samples[i]);
                        maps.modulated_banks.emplace(voice.slot, bank.name);
                    }
                }
                if (const auto variant = detail::append_touch_bank(
                        plan, bank, voice_id, first_sample, touch_members, [&](const std::string &label, bool is_bank) {
                            return unique_name(label, 16U, is_bank ? bank_names : sample_names);
                        }))
                    maps.touch_banks.emplace(voice.slot, *variant);
                plan.source_objects.emplace("sample-bank:" + bank.name, voice_id);
                plan.sample_banks.push_back(std::move(bank));
            }
        }

        std::map<std::string, std::string> secondary_banks;
        for (const auto &performance : setup.performances) {
            const auto performance_id = identity(performance, &Inspection::SetupIdentities::performances);
            const auto assignments = performance.assignment_candidates(setup.layout);
            if (std::ranges::any_of(assignments, [&](const auto &a) { return empty_voices.contains(a.voice_slot); }) &&
                std::ranges::all_of(assignments, [&](const auto &a) {
                    return a.voice_slot == 0xffU || empty_voices.contains(a.voice_slot);
                })) {
                notice(plan, MappingDisposition::omitted, performance_id, "empty_performance", {}, "Program",
                       performance.name +
                           ": omitted Performance because every assigned Voice has only empty Wave regions");
                continue;
            }
            const auto number = next_program_slot(occupied);
            if (!number) {
                notice(plan, MappingDisposition::blocked, performance_id, "performance", {}, "Program slot",
                       "No free A-series Program slot remains");
                continue;
            }
            ProgramSpec program;
            const bool modulated = lfo_owners.performances.contains(performance.slot);
            program.number = *number;
            program.name = unique_name(performance.name, 8U, program_names);
            plan.source_objects.emplace("program:" + program.name, performance_id);
            const auto touch = detail::select_touch_bank(performance, setup.layout, maps.banks, maps.touch_banks);
            const auto &banks = touch ? *touch : modulated ? maps.modulated_banks : maps.banks;
            const bool layered = !modulated && detail::append_layered_routes(
                                                   plan, program, performance, setup.layout, performance_id, banks,
                                                   secondary_banks, [&](const std::string &label, bool bank) {
                                                       return unique_name(label, 16U, bank ? bank_names : sample_names);
                                                   });
            const bool gain_mapped =
                !layered && detail::append_distinct_voices(plan, program, performance, setup.layout, assignments, banks,
                                                           performance_id);
            if (program.assignments.size() > maximum_program_assignments) {
                notice(plan, MappingDisposition::blocked, performance_id, "voice_assignments", program.name,
                       "Program assignments", "TX16W Performance exceeds its native 16-Voice assignment capacity");
                continue;
            }
            if (!program.assignments.empty()) {
                occupied.insert(*number);
                if (modulated)
                    notice(
                        plan, MappingDisposition::approximated, performance_id, "performance_pitch_modulation",
                        program.name, "Sample pitch LFO",
                        performance.name +
                            ": Performance vibrato is approximated with a triangle Sample LFO; "
                            "shared oscillator phase, retrigger behavior and controller response are not reproduced");
                else if (const auto depth = performance.lfo_pitch_modulation_depth(); depth != 0U)
                    notice(plan, MappingDisposition::omitted, performance_id, "performance_pitch_modulation",
                           program.name, "pitch modulation",
                           performance.name + ": Performance LFO pitch modulation (PMD " + std::to_string(depth) +
                               ") is not reproduced by the converted Program");
                if (!layered)
                    notice(plan, MappingDisposition::omitted, performance_id, "performance_voice_controls",
                           program.name, "Program assignment controls",
                           gain_mapped
                               ? "TX16W per-Voice controls outside the explicitly mapped cases are not reproduced"
                               : "TX16W per-Voice volume, detune, output, and alternative-group controls are "
                                 "reported but are not authored by the current A-series adapter");
                plan.programs.push_back(std::move(program));
            }
        }
        if (setup.performances.empty()) {
            for (const auto &voice : setup.voices) {
                const auto voice_id = identity(voice, &Inspection::SetupIdentities::voices);
                const auto bank = maps.banks.find(voice.slot);
                if (bank == maps.banks.end())
                    continue;
                const auto number = next_program_slot(occupied);
                if (!number) {
                    notice(plan, MappingDisposition::blocked, voice_id, "missing_performance", {}, "Program slot",
                           "No free A-series Program slot remains");
                    continue;
                }
                ProgramSpec program;
                program.number = *number;
                occupied.insert(*number);
                program.name = unique_name(voice.name, 8U, program_names);
                plan.source_objects.emplace("program:" + program.name, voice_id);
                program.assignments.push_back({"SBAC", bank->second, {.receive = ProgramReceiveInherit{}}});
                notice(plan, MappingDisposition::defaulted, voice_id, "missing_performance", program.name, "Program",
                       "No TX16W Performance was present; an audition Program was created from the Voice");
                plan.programs.push_back(std::move(program));
            }
        }
    }
    return plan;
}

Result<ImportPlan> plan_import(const Inspection &inspection, const TargetInventory &target, ImportMode mode) {
    return detail::plan_touch_import(inspection, target, mode, false);
}

} // namespace axk::tx16w::a_series
