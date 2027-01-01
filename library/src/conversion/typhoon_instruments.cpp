#include "typhoon_instruments.hpp"
#include "typhoon_envelope.hpp"
#include "typhoon_performance_routing.hpp"
#include "typhoon_touch.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "axklib/writer.hpp"

namespace axk::conversion::typhoon_to_a_series {
namespace {
// Closest A-series Sample Level for each Typhoon Group attenuation, from loudest to quietest.
constexpr auto sample_levels = std::to_array<std::uint8_t>({
    127, 122, 122, 117, 117, 112, 112, 105, 105, 100, 100, 96, 96, 92, 92, 90, 90, 86, 86, 83, 83, 79, 79, 74, 74, 71,
    71,  68,  68,  65,  65,  64,  64,  61,  61,  58,  58,  56, 56, 52, 52, 50, 50, 48, 48, 46, 46, 45, 45, 43, 43, 41,
    41,  39,  39,  37,  37,  36,  36,  34,  34,  33,  33,  32, 32, 30, 30, 29, 29, 28, 28, 26, 26, 25, 25, 24, 24, 23,
    23,  22,  22,  21,  21,  20,  20,  20,  20,  19,  19,  18, 18, 17, 17, 16, 16, 16, 16, 15, 15, 15, 15, 14, 14, 13,
    13,  13,  13,  12,  12,  11,  11,  11,  11,  11,  11,  10, 10, 10, 10, 9,  9,  9,  9,  9,  9,  8,  8,  2,
});
static_assert(sample_levels.size() == 128);
std::int8_t entry_level_offset(std::uint8_t group, std::uint8_t entry) {
    // The two native attenuations add before their shared stepped gain response.
    const auto combined = std::min(127U, static_cast<unsigned>(group) + entry);
    return static_cast<std::int8_t>(sample_levels[combined] - sample_levels[group]);
}
bool unity_touch_voice(const typhoon::Item &voice) {
    constexpr std::array<std::uint8_t, 8> routing{254, 1, 0, 0, 3, 0, 0, 7};
    std::array<bool, 128> used{};
    return !voice.additional_instrument_settings && std::ranges::all_of(voice.regions, [&](const auto &r) {
        if (r.velocity_sensitivity != 63 || r.velocity_endpoint != 127 || r.velocity_low != 0 ||
            r.velocity_high != 127 || r.raw_group_volume != 0 || r.raw_key_scaling != 3 || r.filter.assigned() ||
            !r.plain_wave_split || r.trigger_and_output != routing || !measured_wheel_routing(r) ||
            r.modulation.front().amount_high != 2 || r.aeg.level1_attenuation != 0 || r.aeg.level2_attenuation != 0 ||
            r.aeg.attack_rate != 127 || r.aeg.decay1_rate != 127 || r.aeg.decay2_rate != 127 ||
            r.aeg.release_rate != 127 || r.midi_low > r.midi_high || r.midi_high >= used.size())
            return false;
        for (unsigned key = r.midi_low; key <= r.midi_high; ++key)
            if (std::exchange(used[key], true))
                return false;
        return true;
    });
}
struct SamplePitch {
    std::int8_t coarse, fine;
    bool clipped;
};
SamplePitch sample_pitch(const typhoon::Region &region, const typhoon::Wave &wave) {
    const int pivot = 60 - wave.playback_origin.value_or(60);
    // Typhoon adds Group coarse to its origin correction in a signed byte before applying key tracking.
    const auto at_pivot = std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(pivot + region.coarse_semitones));
    const int coarse = at_pivot - (region.raw_key_scaling == 0 ? 0 : pivot);
    const int fine = region.fine_steps - wave.playback_detune_steps();

    // Keep the native dial values when possible. Otherwise trade a semitone for 1024/12 fine steps.
    int target = std::clamp(coarse, -64, 63);
    const auto remainder = [&](int semitones) {
        const int thirds = (coarse - semitones) * 256;
        return fine + (thirds + (thirds < 0 ? -1 : 1)) / 3;
    };
    while (remainder(target) > 63 && target < 63)
        ++target;
    while (remainder(target) < -63 && target > -64)
        --target;
    const int residual = remainder(target);
    const int stored = std::clamp(residual, -63, 63);
    return {static_cast<std::int8_t>(target), static_cast<std::int8_t>(stored), stored != residual};
}
struct Playback {
    AudioSamplerLoopMode mode;
    std::string_view loss{};
};
Playback group_playback(typhoon::TriggerMode trigger, bool looped) {
    using enum typhoon::TriggerMode;
    const auto gated = looped ? AudioSamplerLoopMode::forward_loop : AudioSamplerLoopMode::forward;
    switch (trigger) {
    case normal:
        return {gated};
    case one_shot:
        if (looped)
            return {gated, "Looped One-shot cannot be reproduced; keeping the loop with normal note-off"};
        return {AudioSamplerLoopMode::forward_one_shot};
    case glide:
        return {gated, "Glide is not transferred; using normal note-on and note-off"};
    case release:
        return {looped ? gated : AudioSamplerLoopMode::forward_one_shot,
                "Release trigger is not transferred; the Sample will start on note-on instead of note-off"};
    }
    std::unreachable();
}
std::string unique(std::string name, std::size_t length, Ids &used) {
    if (name.empty())
        name = "TYPHOON";
    name.resize(std::min(name.size(), length));
    auto key = [](std::string s) {
        for (auto &c : s)
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        return s;
    };
    if (used.insert(key(name)).second)
        return name;
    for (std::size_t n = 2;; ++n) {
        auto suffix = " " + std::to_string(n);
        auto value = name.substr(0, length - suffix.size()) + suffix;
        if (used.insert(key(value)).second)
            return value;
    }
}
Ids used_names(const std::vector<std::string> &names) {
    Ids result;
    for (auto n : names) {
        for (auto &c : n)
            if (c >= 'a' && c <= 'z')
                c = static_cast<char>(c - 'a' + 'A');
        result.insert(std::move(n));
    }
    return result;
}
} // namespace
void select_instruments(const typhoon::Document &doc, bool subset, Ids &chosen, Report &report, const Notice &issue) {
    const bool has_performance =
        std::ranges::any_of(doc.catalog().objects, [](const auto &o) { return o.type == "performance"; });
    const bool has_voice = std::ranges::any_of(doc.catalog().objects, [](const auto &o) { return o.type == "voice"; });
    const auto root_type = has_performance ? "performance" : has_voice ? "voice" : "wave";
    for (const auto &obj : doc.catalog().objects) {
        const auto &item = *doc.find(obj.id);
        if (item.type != "performance" && item.type != "voice" && item.type != "wave")
            continue;
        const bool root = item.type == root_type;
        SourceObject row{item.id, item.name, item.type, item.occurrence, root};
        for (const auto &r : item.references)
            if (r.target)
                row.dependencies.push_back(*r.target);
        report.source_objects.push_back(std::move(row));
        if (!subset && root)
            chosen.insert(item.id);
    }
    std::vector<std::string> work(chosen.begin(), chosen.end());
    for (std::size_t i = 0; i < work.size(); ++i) {
        const auto &item = *doc.find(work[i]);
        if (!item.mapping_error.empty()) {
            issue(Impact::blocker, "typhoon.instrument-layout", item.id, item.mapping_error);
            continue;
        }
        auto require = [&](std::size_t index) {
            const auto &r = item.references.at(index);
            if (!r.target) {
                std::string parents;
                for (const auto &row : report.source_objects) {
                    if (row.kind != "performance" || !chosen.contains(row.id) ||
                        std::ranges::find(row.dependencies, item.id) == row.dependencies.end())
                        continue;
                    parents += (parents.empty() ? " Required by: " : ", ") + row.name;
                }
                issue(Impact::blocker, "typhoon.unresolved-reference", item.id,
                      std::format("{} needs {} {} (version {:08X}){}. {}.{} Add the disk containing this version or "
                                  "remove the affected instruments from the selection.",
                                  item.name, r.type == "wave" ? "Wave" : "Voice", r.name, r.version,
                                  r.disk.empty() ? "" : " from " + r.disk,
                                  r.ambiguous ? "Multiple items match" : "This version is missing",
                                  parents.empty() ? "" : parents + "."));
            } else if (chosen.insert(*r.target).second)
                work.push_back(*r.target);
        };
        for (const auto &r : item.regions)
            require(r.reference);
        for (const auto &p : item.parts)
            require(p.reference);
    }
}
bool map_instruments(const typhoon::Document &doc, const Ids &chosen, const Waves &waves,
                     const a_series::authoring::Inventory &inventory, a_series::authoring::Bundle &bundle,
                     Report &report, const Notice &issue, bool allow_touch_bands) {
    auto samples = used_names(inventory.sample_names), banks = used_names(inventory.sample_bank_names),
         programs = used_names(inventory.program_names);
    struct VoiceBank {
        std::string name;
        bool fixed;
        std::uint8_t group_attenuation;
    };
    std::map<std::string, std::vector<VoiceBank>> voice_banks;
    Ids transposed_voices;
    Ids touch_owners, excluded_touch_owners;
    std::map<std::string, std::set<std::uint8_t>> entry_volumes;
    for (const auto &obj : doc.catalog().objects) {
        const auto &item = *doc.find(obj.id);
        if (item.type == "performance" && chosen.contains(item.id))
            for (const auto &part : item.parts)
                if (const auto &voice = item.references.at(part.reference).target; voice) {
                    (centered_touch_entry(item, part) ? touch_owners : excluded_touch_owners).insert(*voice);
                    if (part.transpose)
                        transposed_voices.insert(*voice);
                    if (part.volume_attenuation)
                        entry_volumes[*voice].insert(part.volume_attenuation);
                }
    }
    Ids unmapped_silent_voices;
    std::set<unsigned> slots(inventory.occupied_program_slots.begin(), inventory.occupied_program_slots.end());
    bool bands_used = false;
    for (const auto &obj : doc.catalog().objects) {
        const auto &item = *doc.find(obj.id);
        if (item.type != "voice" || !chosen.contains(item.id))
            continue;
        struct MemberGroup {
            std::vector<std::string> samples;
            std::uint8_t attenuation{};
        };
        // Members may share a Bank exactly when every selected Program needs the same offsets.
        using BankKey = std::pair<bool, std::vector<int>>;
        std::map<BankKey, MemberGroup> bank_members;
        const auto &volumes = entry_volumes[item.id];
        const bool touch_owner = report.fidelity == Fidelity::best && touch_owners.contains(item.id) &&
                                 !excluded_touch_owners.contains(item.id);
        const bool unity_touch = touch_owner && !transposed_voices.contains(item.id) && unity_touch_voice(item);
        const auto touch_members = unity_touch   ? item.regions.size() * touch_bands(127).size()
                                   : touch_owner ? steep_touch_member_count(item)
                                                 : 0U;
        const bool use_bands = allow_touch_bands && touch_members > 0U && touch_members <= maximum_sample_bank_members;
        if (use_bands) {
            bands_used = true;
            issue(Impact::loss, "typhoon.velocity-bands", item.id,
                  "Exclusive Sample velocity ranges approximate the Group touch response; they share Wave Data. "
                  "Stepped gain does not match at every velocity.");
        }
        std::set<std::uint8_t> reported_scalings;
        std::set<std::uint8_t> reported_volumes;
        std::set<std::uint8_t> reported_releases;
        std::set<typhoon::TriggerMode> reported_triggers;
        bool has_mapped_aeg = false;
        bool reported_held_loss = false;
        bool reported_rise_loss = false;
        bool reported_touch_loss = false;
        bool reported_unmapped_touch = false;
        bool reported_bend = false;
        bool reported_wheel = false;
        bool reported_filter = false;
        for (const auto &r : item.regions) {
            const auto &ref = item.references.at(r.reference);
            if (!ref.target || !waves.contains(*ref.target))
                continue;
            const auto &w = waves.at(*ref.target);
            const auto &source_wave = *doc.find(*ref.target)->wave;
            SampleSpec sample;
            sample.name = unique(ref.name, 16, samples);
            sample.waveform_id = w.name;
            sample.parameters.root_key = w.root_key;
            sample.parameters.key_low = r.midi_low;
            sample.parameters.key_high = r.midi_high;
            sample.parameters.velocity_low = r.velocity_low;
            sample.parameters.velocity_high = r.velocity_high;
            const auto level = sample_levels[r.raw_group_volume];
            sample.parameters.level = level;
            if ((r.raw_group_volume == 123 || r.raw_group_volume == 124 || r.raw_group_volume == 127) &&
                reported_volumes.insert(r.raw_group_volume).second)
                issue(Impact::loss, "typhoon.group-volume-approximation", item.id,
                      std::format("Group Volume (raw {}) maps to Sample Level {}, about {} dB louder than the source",
                                  r.raw_group_volume, level, r.raw_group_volume == 127 ? "5.9" : "1.2"));
            const bool fixed = r.raw_key_scaling == 0;
            sample.parameters.fixed_pitch = fixed;
            const auto pitch = sample_pitch(r, source_wave);
            sample.parameters.coarse_tune = pitch.coarse;
            sample.parameters.fine_tune_cents = pitch.fine;
            if (pitch.clipped)
                issue(Impact::loss, "typhoon.pitch-range", item.id,
                      std::format("Pitch for Sample {} exceeds the destination range; using Coarse Tune {} and Fine "
                                  "Tune {}",
                                  sample.name, pitch.coarse, pitch.fine));
            if (!fixed && r.raw_key_scaling != 3 && reported_scalings.insert(r.raw_key_scaling).second)
                issue(Impact::loss, "typhoon.key-scaling", item.id,
                      std::format("Group key scaling 0x{:02X} is not supported; using normal tracking",
                                  r.raw_key_scaling));
            const auto playback = group_playback(r.trigger, source_wave.loop.has_value());
            sample.parameters.loop_mode = playback.mode;
            if (!playback.loss.empty() && reported_triggers.insert(r.trigger).second)
                issue(Impact::loss, "typhoon.trigger-mode", item.id, std::string(playback.loss));
            sample.parameters.loop_start_frame = w.loop_start_frame;
            sample.parameters.loop_length_frames = w.loop_length_frames;
            BankKey key{fixed && transposed_voices.contains(item.id), {}};
            for (const auto volume : volumes)
                key.second.push_back(entry_level_offset(r.raw_group_volume, volume));
            auto &group = bank_members[std::move(key)];
            group.attenuation = std::max(group.attenuation, r.raw_group_volume);
            report.actions.push_back({"sample", sample.name, item.id});
            report.actions.back().details = {
                {"Wave Data", w.name},
                {"Key range", std::to_string(r.midi_low) + ".." + std::to_string(r.midi_high)},
                {"Velocity range", std::to_string(r.velocity_low) + ".." + std::to_string(r.velocity_high)},
                {"Root key", std::to_string(w.root_key)},
                {"Sample Level", std::to_string(level)},
                {"Fixed Pitch", fixed ? "On" : "Off"},
                {"Coarse Tune", std::to_string(pitch.coarse)},
                {"Fine Tune", std::to_string(pitch.fine)},
                {"Source Group filter", std::format("Slot {} ({}), Axis {}, Dyn {}, Fix {}", r.filter.slot,
                                                    r.filter.assigned() ? "not transferred" : "bypass", r.filter.axis,
                                                    r.filter.dyn, r.filter.fix)}};
            if (r.filter.assigned() && !std::exchange(reported_filter, true))
                issue(Impact::loss, "typhoon.filter-unmapped", item.id,
                      "Assigned Group filters are not transferred. See the source slot and settings for each Sample.");
            const auto touch = use_bands             ? std::nullopt
                               : unity_touch         ? std::optional{SampleTouch{127, 6, 3}}
                               : touch_members != 0U ? std::optional{SampleTouch{127, 14, -4}}
                                                     : approximate_velocity(r);
            if (touch) {
                sample.parameters.velocity_sensitivity = touch->sensitivity;
                sample.parameters.velocity_low_limit = touch->low_limit;
                sample.parameters.velocity_offset = touch->offset;
                auto &details = report.actions.back().details;
                details.push_back({"Velocity sensitivity", std::format("{} (approximate)", touch->sensitivity)});
                details.push_back({"Velocity low limit", std::to_string(touch->low_limit)});
                details.push_back({"Velocity offset", std::to_string(touch->offset)});
                if (!std::exchange(reported_touch_loss, true))
                    issue(Impact::loss, "typhoon.velocity-approximation", item.id,
                          unity_touch ? "Sample touch keeps full level at velocities 124-127 and reduces the flat "
                                        "response error. Middle velocities can still differ by about 14.5 dB."
                          : touch_members != 0U
                              ? "A compact Sample velocity curve is used instead of "
                                "velocity bands; the loud end can differ by several dB."
                              : "Sample velocity controls approximate the Group level steps; the level and "
                                "step boundaries do not match at every velocity");
            } else if (!use_bands && r.velocity_sensitivity != 0 && !std::exchange(reported_unmapped_touch, true)) {
                issue(Impact::loss, "typhoon.velocity-unmapped", item.id,
                      "An unlisted Group velocity response uses the destination default sensitivity; velocity "
                      "ranges are kept");
            }
            if (apply_wheel_vibrato(r, sample.parameters)) {
                report.actions.back().details.push_back(
                    {"Modulation wheel", "Triangle pitch modulation, speed 74, range +11"});
                if (!std::exchange(reported_wheel, true))
                    issue(Impact::loss, "typhoon.wheel-vibrato-approximation", item.id,
                          "The modulation wheel controls an approximately 6.1 Hz pitch vibrato. Depth between wheel "
                          "steps, phase and synchronization across notes may differ");
            }
            if (const auto bend = normal_bend_range(r)) {
                sample.parameters.pitch_bend_type = std::uint8_t{0};
                sample.parameters.pitch_bend_range = *bend;
                report.actions.back().details.push_back({"Normal pitch bend range", std::to_string(*bend)});
                if (!std::exchange(reported_bend, true))
                    issue(Impact::loss, "typhoon.pitch-bend-approximation", item.id,
                          "The normal pitch bend range preserves the nominal excursion in semitones, not the exact "
                          "wheel response between center and either end");
            }
            auto decay = held_decay(r, source_wave.loop.has_value());
            if (!decay) {
                decay = partial_held_decay(r, source_wave.loop.has_value());
                if (decay && !std::exchange(reported_held_loss, true))
                    issue(Impact::loss, "typhoon.held-stage-approximation", item.id,
                          "One Sample decay to silence approximates two Group decay stages. The transition is lost; "
                          "the level can differ by several dB on held notes");
            }
            if (decay) {
                sample.parameters.aeg.decay_rate = *decay;
                sample.parameters.aeg.sustain_level = std::uint8_t{0};
                auto &details = report.actions.back().details;
                details.push_back({"AEG Decay Rate", std::to_string(*decay)});
                details.push_back({"AEG Sustain Level", std::to_string(*sample.parameters.aeg.sustain_level)});
                has_mapped_aeg = true;
            }
            const auto rise = rising_attack(r, source_wave.loop.has_value());
            if (rise && !std::exchange(reported_rise_loss, true))
                issue(
                    Impact::loss, "typhoon.rising-envelope-approximation", item.id,
                    "The listed Sample Attack and Release 52 approximate the Group rise and fade. Short notes released "
                    "during the rise can differ in level and tail length");
            if (const auto rate = rise ? std::optional<std::uint8_t>{std::uint8_t{52}}
                                       : release_rate(r, source_wave.loop.has_value())) {
                sample.parameters.aeg.release_rate = *rate;
                report.actions.back().details.push_back({"AEG Release Rate", std::to_string(*rate)});
                has_mapped_aeg = true;
            } else if (source_wave.loop && r.trigger == typhoon::TriggerMode::normal &&
                       reported_releases.insert(r.aeg.release_rate).second) {
                issue(Impact::loss, "typhoon.release-unmapped", item.id,
                      "Group release " + std::to_string(r.aeg.release_rate) +
                          " has no measured match for this envelope; the Sample uses the default AEG Release Rate");
            }
            if (rise || (source_wave.loop && r.trigger == typhoon::TriggerMode::normal && r.aeg.attack_rate == 24 &&
                         r.aeg.level1_attenuation == 0 && r.aeg.level2_attenuation == 0)) {
                const auto rate = rise.value_or(r.aeg.attack_rate);
                sample.parameters.aeg.attack_mode = std::uint8_t{0};
                sample.parameters.aeg.attack_rate = rate;
                report.actions.back().details.push_back({"AEG Attack Rate (mode 0)", std::to_string(rate)});
                has_mapped_aeg = true;
            }
            if (use_bands)
                append_touch_bands(sample, touch_bands(r.velocity_endpoint), bundle, group.samples, report,
                                   [&](const auto &sample_name) { return unique("VEL " + sample_name, 16, samples); });
            else {
                group.samples.push_back(sample.name);
                bundle.samples.push_back(std::move(sample));
            }
        }
        if (bank_members.empty()) {
            if (item.mapping_error.empty() && item.has_split_table && item.regions.empty()) {
                unmapped_silent_voices.insert(item.id);
                issue(Impact::loss, "typhoon.silent-voice", item.id,
                      "The Voice has no Wave assigned to playable keys; its empty Sample Bank is omitted");
            } else {
                issue(Impact::blocker, "typhoon.empty-voice", item.id, "Voice has no playable Wave regions");
            }
            continue;
        }
        issue(Impact::loss, "typhoon.voice-controls", item.id,
              has_mapped_aeg ? "Only the listed amplitude envelope settings are approximated. Other envelope settings "
                               "use destination defaults; output and unlisted modulation are not transferred"
                             : "Group envelopes, output and unlisted modulation are not transferred");
        for (auto &[key, members] : bank_members) {
            SampleBankSpec bank;
            auto &variants = voice_banks[item.id];
            bank.name =
                unique(variants.empty() ? item.name : variants.front().name + (key.first ? " FIX" : " LV"), 16, banks);
            bank.member_samples = std::move(members.samples);
            variants.push_back({bank.name, key.first, members.attenuation});
            report.actions.push_back({"sample-bank", bank.name, item.id});
            bundle.sample_banks.push_back(std::move(bank));
        }
    }
    RoutingBankCopies routing_copies;
    for (const auto &obj : doc.catalog().objects) {
        const auto &item = *doc.find(obj.id);
        if (item.type != "performance" || !chosen.contains(item.id))
            continue;
        unsigned n = 1;
        while (n <= 128 && slots.contains(n))
            ++n;
        if (n > 128) {
            issue(Impact::blocker, "typhoon.program-capacity", item.id, "No free Program slot");
            continue;
        }
        ProgramSpec program;
        program.number = static_cast<std::uint8_t>(n);
        program.name = unique(item.name, 8, programs);
        const bool dry_routing = supports_dry_entry_routing(doc, item);
        std::size_t silent_entries = 0;
        bool clipped_entry_detune = false;
        bool terminal_entry_level = false;
        for (const auto &p : item.parts) {
            const auto &ref = item.references.at(p.reference);
            if (ref.target && unmapped_silent_voices.contains(*ref.target)) {
                ++silent_entries;
                continue;
            }
            if (!ref.target || !voice_banks.contains(*ref.target))
                continue;
            // The entry gates the incoming key, then transposes it before the Voice's split lookup.
            const int bottom = std::max<int>(p.native_key_low, -p.transpose);
            const int top = std::min<int>(p.native_key_high, 108 - p.transpose);
            if (bottom > top) {
                ++silent_entries;
                continue;
            }
            ProgramAssignmentSpec assignment;
            assignment.target_kind = "SBAC";
            if (p.transpose || bottom != 0 || top != 108) {
                assignment.parameters.key_low = static_cast<std::uint8_t>(12 + bottom);
                assignment.parameters.key_high = static_cast<std::uint8_t>(12 + top);
                assignment.parameters.key_shift = static_cast<std::int8_t>(-p.transpose);
            }
            if (p.fine_steps != 0) {
                const auto fine = std::max<int>(p.fine_steps, -127);
                assignment.parameters.fine_tune_offset = static_cast<std::int8_t>(fine);
                clipped_entry_detune |= fine != p.fine_steps;
            }
            if (p.channel < 16)
                assignment.parameters.receive =
                    ProgramReceiveChannel{MidiPort::a, static_cast<std::uint8_t>(p.channel + 1)};
            else if (p.channel == 255)
                issue(Impact::loss, "typhoon.any-channel", item.id,
                      "Any-channel receive is replaced by the destination default");
            else {
                issue(Impact::blocker, "typhoon.channel", item.id, "Unknown Performance receive channel");
                continue;
            }
            if (dry_routing)
                set_dry_entry_routing(p, assignment);
            for (const auto &bank : voice_banks.at(*ref.target)) {
                auto row = assignment;
                row.target_name = bank.name;
                if (p.volume_attenuation) {
                    const auto offset = entry_level_offset(bank.group_attenuation, p.volume_attenuation);
                    terminal_entry_level |= p.volume_attenuation + bank.group_attenuation >= 127;
                    if (offset)
                        row.parameters.level_offset = offset;
                }
                // Key shift changes pitch even in A-series Fixed Pitch mode; a Typhoon fixed Group ignores key.
                if (bank.fixed && p.transpose)
                    row.parameters.coarse_tune_offset = static_cast<std::int8_t>(-p.transpose);
                program.assignments.push_back(std::move(row));
            }
        }
        if (program.assignments.empty()) {
            if (!item.parts.empty() && silent_entries == item.parts.size())
                issue(Impact::loss, "typhoon.silent-performance", item.id,
                      "No entry reaches a playable Voice key; this Performance is omitted");
            else
                issue(Impact::blocker, "typhoon.empty-performance", item.id, "Performance has no playable entries");
            continue;
        }
        if (clipped_entry_detune)
            issue(Impact::loss, "typhoon.entry-detune-range", item.id,
                  "Entry fine detune -128 exceeds the Program offset range; -127 is one pitch step higher");
        if (terminal_entry_level)
            issue(Impact::loss, "typhoon.entry-volume-floor", item.id,
                  "Combined entry and Group attenuation reaches the quietest step. Sample Level 2 approximates it; "
                  "it is not digital silence");
        if (!dry_routing)
            issue(Impact::loss, "typhoon.entry-routing", item.id,
                  "Performance output overrides outside the supported dry Left/Right/Mono context are not transferred");
        issue(Impact::loss, "typhoon.performance-controls", item.id,
              "Priority, individual outputs, global settings and program-change mappings are not transferred");
        const auto reserve_name = [&](std::string name, bool bank) {
            return unique(std::move(name), 16, bank ? banks : samples);
        };
        separate_routed_targets(program, bundle, report, routing_copies, reserve_name);
        slots.insert(n);
        report_program(report, program, item.id);
        bundle.programs.push_back(std::move(program));
    }
    return bands_used;
}
} // namespace axk::conversion::typhoon_to_a_series
