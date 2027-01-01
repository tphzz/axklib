#include "axklib/conversion/tx16w_to_a_series/profile.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

#include "../a_series_destination.hpp"
#include "axklib/conversion/tx16w_to_a_series/plan.hpp"
#include "axklib/formats/a_series/authoring/prepare.hpp"
#include "axklib/pcm_import.hpp"
#include "full_range_touch.hpp"
#include "selection.hpp"

namespace axk::tx16w::a_series {
namespace {
namespace authoring = axk::a_series::authoring;
using namespace conversion;
constexpr std::string_view profile_id = "yamaha.tx16w-to-a-series";

Error invalid(std::string message) {
    return make_error(ErrorCode::invalid_argument, ErrorCategory::object, std::move(message));
}

Impact impact(const MappingNotice &notice) {
    if (notice.disposition == MappingDisposition::blocked)
        return Impact::blocker;
    if (notice.disposition == MappingDisposition::exact)
        return Impact::exact;
    if (notice.disposition == MappingDisposition::defaulted)
        return Impact::uncertainty;
    return Impact::loss;
}

Result<MonoPcmImportResult> materialize(const Wave &source, std::uint32_t rate) {
    const auto terminal_loop =
        source.looped && source.repeat_frames != 0U ? std::optional<std::size_t>{source.attack_frames} : std::nullopt;
    auto imported = import_mono_pcm16_with_loop(source.pcm, source.sample_rate, rate, terminal_loop);
    if (!imported)
        return std::unexpected(imported.error());
    imported->audio.source_format = "TX16W";
    imported->audio.source_subtype = "signed 12-bit packed PCM";
    imported->audio.source_sample_width_bits = 12U;
    imported->audio.sample_width_converted = true;
    return imported;
}

Result<std::shared_ptr<const PreparedPlan>> prepare_touch(const Request &request, const CancellationToken &cancellation,
                                                          ProgressSink *progress, const FreshVolume *fresh,
                                                          bool allow_bands) {
    const auto document = std::dynamic_pointer_cast<const Document>(request.source);
    if (!document)
        return std::unexpected(invalid("TX16W profile requires a native TX16W document"));
    ImportMode mode;
    authoring::Destination destination;
    try {
        if (!request.options.is_object() ||
            request.options.size() != (request.options.contains("sourceObjectIds") ? 2U : 1U) ||
            (!fresh && (!request.destination.selection.is_object() || request.destination.selection.size() != 3U)))
            return std::unexpected(invalid("Conversion options and destination contain unknown or missing fields"));
        const auto name = request.options.at("mode").get<std::string>();
        if (name != "HIERARCHY" && name != "WAVE_DATA_ONLY")
            return std::unexpected(invalid("Conversion mode must be HIERARCHY or WAVE_DATA_ONLY"));
        mode = name == "HIERARCHY" ? ImportMode::hierarchy : ImportMode::wave_data_only;
        if (fresh)
            destination.volume_name = fresh->media.volume_name;
        else {
            auto parsed = volume_destination(request.destination.selection);
            if (!parsed)
                return std::unexpected(parsed.error());
            destination = std::move(*parsed);
        }
    } catch (const nlohmann::json::exception &) {
        return std::unexpected(invalid("Malformed conversion options or destination"));
    }
    auto selection = select_source(*document, mode, request.options, request.limits);
    if (!selection)
        return std::unexpected(selection.error());
    auto source =
        inspect_document(*document, mode, cancellation, selection->included ? &*selection->included : nullptr);
    if (!source)
        return std::unexpected(source.error());
    const auto inventory = fresh ? Result<authoring::Inventory>{authoring::Inventory{}}
                                 : authoring::inventory(request.destination.reader, destination, cancellation);
    if (!inventory)
        return std::unexpected(inventory.error());
    const TargetInventory target{inventory->occupied_program_slots, inventory->wave_data_names, inventory->sample_names,
                                 inventory->sample_bank_names, inventory->program_names};
    auto mapped = detail::plan_touch_import(*source, target, mode, allow_bands);
    if (!mapped)
        return std::unexpected(mapped.error());
    Report report;
    report.source_objects = std::move(selection->catalog);
    report.profile_id = fresh ? std::string_view(fresh->profile_id) : profile_id;
    report.fidelity = request.fidelity;
    report.executable = true;
    const bool banded =
        std::ranges::any_of(mapped->notices, [](const auto &n) { return n.source_parameter == "timbre_touch_bands"; });
    const auto compact = [&] {
        *mapped = {};
        report = {};
        return prepare_touch(request, cancellation, progress, fresh, false);
    };
    auto issue = [&](Impact severity, std::string code, std::string source_id, std::string message,
                     std::string source_parameter = {}, std::string target_object = {},
                     std::string target_parameter = {}) {
        report.issues.push_back({"issue-" + std::to_string(report.issues.size() + 1U), std::move(code), severity,
                                 std::move(source_id), std::move(source_parameter), std::move(target_object),
                                 std::move(target_parameter), std::move(message)});
        if (severity == Impact::blocker ||
            (request.fidelity == Fidelity::strict && (severity == Impact::loss || severity == Impact::uncertainty)))
            report.executable = false;
    };
    for (const auto &notice : mapped->notices) {
        issue(impact(notice), "tx16w." + notice.source_parameter, notice.source_object, notice.message,
              notice.source_parameter, notice.target_object, notice.target_parameter);
        if (notice.source_parameter == "missing_performance" && impact(notice) == Impact::uncertainty)
            report.issues.back().decision = "Create audition Program " + notice.target_object + " from this Voice";
    }
    for (const auto &wave : mapped->wave_data) {
        const auto &id = source->wave_object_ids.at(wave.source_wave_index);
        report.actions.push_back({"wave-data", wave.name, id});
        report.actions.back().details = {{"Sample rate", std::to_string(wave.target_sample_rate)},
                                         {"Root key", std::to_string(wave.root_key)},
                                         {"Loop start", std::to_string(wave.loop_start_frame)},
                                         {"Loop frames", std::to_string(wave.loop_length_frames)}};
        issue(Impact::representation, "tx16w.pcm12-expansion", id,
              "Signed 12-bit PCM is expanded exactly to 16-bit PCM before any sample-rate conversion");
        if (mode == ImportMode::wave_data_only &&
            wave.target_sample_rate != source->waves[wave.source_wave_index].sample_rate)
            issue(Impact::loss, "tx16w.sample-rate", id, "Wave Data is resampled to the nearest A-series rate");
    }
    for (const auto &sample : mapped->samples) {
        report.actions.push_back({"sample", sample.name, mapped->source_objects.at("sample:" + sample.name)});
        report.actions.back().details = {{"Wave Data", sample.waveform_id.value_or("")},
                                         {"Root key", std::to_string(sample.parameters.root_key.value())},
                                         {"Key range", std::to_string(sample.parameters.key_low.value()) + ".." +
                                                           std::to_string(sample.parameters.key_high.value())}};
        auto &details = report.actions.back().details;
        if (sample.parameters.lfo.pitch_mod_depth) {
            details.push_back({"LFO Speed", std::to_string(sample.parameters.lfo.speed.value())});
            details.push_back({"LFO Pitch Depth", std::to_string(*sample.parameters.lfo.pitch_mod_depth)});
        }
        if (sample.parameters.level)
            details.push_back({"Sample Level", std::to_string(*sample.parameters.level)});
        if (sample.parameters.velocity_low && sample.parameters.velocity_high) {
            const auto &p = sample.parameters;
            details.push_back(
                {"Velocity range", std::to_string(*p.velocity_low) + ".." + std::to_string(*p.velocity_high)});
            details.push_back({"Velocity sensitivity", std::to_string(p.velocity_sensitivity.value_or(0))});
            details.push_back({"Velocity offset", std::to_string(p.velocity_offset.value_or(0))});
        }
        if (sample.parameters.coarse_tune && sample.parameters.fine_tune_cents) {
            details.push_back({"Coarse Tune", std::to_string(*sample.parameters.coarse_tune)});
            details.push_back({"Fine Tune", std::to_string(*sample.parameters.fine_tune_cents)});
        }
        if (sample.parameters.aeg.release_rate)
            details.push_back({"AEG Release Rate", std::to_string(*sample.parameters.aeg.release_rate)});
        if (sample.parameters.aeg.attack_rate)
            details.push_back({"AEG Attack Rate (mode 0)", std::to_string(*sample.parameters.aeg.attack_rate)});
        issue(Impact::representation, "tx16w.key_number", report.actions.back().source_object,
              "Native split limits and original pitch are converted to MIDI note numbers", "key_number", sample.name,
              "MIDI key");
        issue(Impact::uncertainty, "a-series.sample-defaults", report.actions.back().source_object,
              "Destination-only Sample controls use the A-series writer defaults", {}, sample.name);
    }
    for (const auto &bank : mapped->sample_banks) {
        report.actions.push_back({"sample-bank", bank.name, mapped->source_objects.at("sample-bank:" + bank.name)});
        for (const auto &sample : bank.member_samples)
            report.actions.back().details.push_back({"Sample", sample});
    }
    for (const auto &program : mapped->programs) {
        report.actions.push_back({"program", program.name, mapped->source_objects.at("program:" + program.name)});
        report.actions.back().details.push_back({"Program slot", std::to_string(program.number)});
        for (const auto &assignment : program.assignments) {
            auto &details = report.actions.back().details;
            details.push_back({assignment.target_kind, assignment.target_name});
            const auto &p = assignment.parameters;
            if (p.key_shift) {
                details.push_back({"Key Shift", std::to_string(*p.key_shift)});
                details.push_back(
                    {"Incoming Key Range", std::to_string(*p.key_low) + ".." + std::to_string(*p.key_high)});
            }
            if (p.pan_offset)
                details.push_back({"Pan Offset", std::to_string(*p.pan_offset)});
            if (p.fine_tune_offset)
                details.push_back({"Fine Tune Offset", std::to_string(*p.fine_tune_offset)});
            if (p.output1_level_offset)
                details.push_back({"Output 1 Level Offset", std::to_string(*p.output1_level_offset)});
        }
    }
    if (report.actions.empty())
        issue(Impact::blocker, "conversion.empty", {}, "No convertible objects were found for this mode");
    if (report.actions.size() > request.limits.maximum_actions ||
        report.issues.size() > request.limits.maximum_issues) {
        if (banded && report.executable)
            return compact();
        return std::unexpected(invalid("Conversion report exceeds its bounded size"));
    }
    describe_blocker_owners(*document, report, selection->included);
    std::uint64_t retained_bytes = report_bytes(report);
    if (retained_bytes > request.limits.maximum_bytes) {
        if (banded && report.executable)
            return compact();
        return std::unexpected(invalid("Conversion report exceeds its memory limit"));
    }
    if (!report.executable)
        return blocked_volume_plan(request, std::move(report));

    authoring::Bundle bundle;
    bundle.samples = std::move(mapped->samples);
    bundle.sample_banks = std::move(mapped->sample_banks);
    bundle.programs = std::move(mapped->programs);
    std::uint64_t pcm_bytes{};
    for (const auto &wave : mapped->wave_data) {
        if (const auto active = cancellation.check(); !active)
            return std::unexpected(active.error());
        const auto &header = source->waves.at(wave.source_wave_index);
        const auto frames = static_cast<std::uint64_t>(header.attack_frames) + header.repeat_frames;
        const auto output_bound = (frames * wave.target_sample_rate + header.sample_rate - 1U) / header.sample_rate;
        const auto bytes = (frames + output_bound) * sizeof(std::int16_t);
        // Reserve room for conversion scratch, encoded objects and both patch images before allocating PCM.
        if (bytes > (request.limits.maximum_bytes - retained_bytes) / 8U - pcm_bytes) {
            if (banded) {
                bundle = {};
                return compact();
            }
            return std::unexpected(invalid("Conversion audio exceeds its preparation memory limit"));
        }
        pcm_bytes += bytes;
        auto decoded = document->read_wave(source->wave_object_ids.at(wave.source_wave_index), cancellation);
        if (!decoded)
            return std::unexpected(decoded.error());
        auto imported = materialize(*decoded, wave.target_sample_rate);
        if (!imported)
            return std::unexpected(imported.error());
        auto &audio = imported->audio;
        if (audio.output_frames > output_bound) {
            const auto extra_bytes = (audio.output_frames - output_bound) * sizeof(std::int16_t);
            if (extra_bytes > (request.limits.maximum_bytes - retained_bytes) / 8U - pcm_bytes) {
                if (banded) {
                    bundle = {};
                    return compact();
                }
                return std::unexpected(invalid("Conversion audio exceeds its preparation memory limit"));
            }
            pcm_bytes += extra_bytes;
        }
        WaveformSpec spec;
        spec.name = wave.name;
        spec.root_key = wave.root_key;
        spec.target_sample_rate = wave.target_sample_rate;
        spec.loop_mode = wave.loop_mode;
        if (wave.loop_mode == AudioSamplerLoopMode::forward_loop) {
            if (imported->terminal_loop && imported->terminal_loop->outcome == TerminalLoopRepairOutcome::repaired) {
                const auto first = imported->terminal_loop->loop_start_frame;
                const auto length = imported->terminal_loop->loop_length_frames;
                if (length == 0U || first + length > audio.output_frames ||
                    audio.output_frames > std::numeric_limits<std::uint32_t>::max())
                    return std::unexpected(invalid("Converted loop has no representable PCM frames"));
                spec.loop_start_frame = static_cast<std::uint32_t>(first);
                spec.loop_length_frames = static_cast<std::uint32_t>(length);
            } else {
                if (audio.output_frames == 0U || audio.output_frames > std::numeric_limits<std::uint32_t>::max())
                    return std::unexpected(invalid("Converted loop has no representable PCM frames"));
                spec.loop_start_frame = static_cast<std::uint32_t>(
                    std::min<std::uint64_t>(wave.loop_start_frame, audio.output_frames - 1U));
                spec.loop_length_frames = static_cast<std::uint32_t>(audio.output_frames - spec.loop_start_frame);
            }
            if (imported->terminal_loop &&
                imported->terminal_loop->outcome == TerminalLoopRepairOutcome::skipped_clipping) {
                issue(Impact::loss, "tx16w.loop_period_clipping", source->wave_object_ids.at(wave.source_wave_index),
                      "Short terminal loop period preservation would exceed 16-bit headroom; kept baseline resampled "
                      "loop",
                      "loop_period", wave.name, "Wave Data loop");
                if (report.issues.size() > request.limits.maximum_issues) {
                    if (banded) {
                        bundle = {};
                        return compact();
                    }
                    return std::unexpected(invalid("Conversion report exceeds its bounded size"));
                }
            }
        }
        for (auto &sample : bundle.samples) {
            if (sample.waveform_id == wave.name) {
                sample.parameters.loop_start_frame = spec.loop_start_frame;
                sample.parameters.loop_length_frames = spec.loop_length_frames;
            }
        }
        const auto action = std::ranges::find_if(
            report.actions, [&](const auto &item) { return item.kind == "wave-data" && item.name == wave.name; });
        if (action != report.actions.end()) {
            for (auto &detail : action->details) {
                if (detail.label == "Loop start")
                    detail.value = std::to_string(spec.loop_start_frame);
                else if (detail.label == "Loop frames")
                    detail.value = std::to_string(spec.loop_length_frames);
            }
        }
        retained_bytes = report_bytes(report);
        if (retained_bytes > request.limits.maximum_bytes ||
            pcm_bytes > (request.limits.maximum_bytes - retained_bytes) / 8U) {
            if (banded) {
                bundle = {};
                return compact();
            }
            return std::unexpected(invalid("Conversion report exceeds its memory limit"));
        }
        bundle.wave_data.push_back({std::move(spec), std::move(audio)});
    }
    auto plan =
        finish_volume_plan(request, destination, std::move(bundle), std::move(report), cancellation, progress, fresh);
    if (banded && retry_compact_volume(plan))
        return compact();
    return plan;
}

Result<std::shared_ptr<const PreparedPlan>> prepare(const Request &request, const CancellationToken &cancellation,
                                                    ProgressSink *progress, const FreshVolume *fresh) {
    const bool allow_bands =
        request.fidelity == Fidelity::best && (!fresh || fresh->media.format == BuildManifestKind::hds);
    return prepare_touch(request, cancellation, progress, fresh, allow_bands);
}
} // namespace

conversion::Profile profile() {
    return {
        std::string{profile_id},
        "TX16W to A-series",
        "yamaha.tx16w",
        "yamaha.a-series",
        {{"type", "object"},
         {"additionalProperties", false},
         {"required", {"mode"}},
         {"properties",
          {{"mode", {{"type", "string"}, {"enum", {"HIERARCHY", "WAVE_DATA_ONLY"}}}},
           {"sourceObjectIds",
            {{"type", "array"}, {"minItems", 1}, {"uniqueItems", true}, {"items", {{"type", "string"}}}}}}}},
        [](const Request &r, const CancellationToken &token, ProgressSink *p) { return prepare(r, token, p, nullptr); },
        OutputKind::existing_image,
        existing_sfs_route()};
}

std::vector<conversion::Profile> fresh_profiles() { return conversion::fresh_volume_profiles(profile(), prepare); }
} // namespace axk::tx16w::a_series
