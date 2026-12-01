#include "axklib/writer.hpp"

#include "axklib/pcm_import.hpp"

#include "audio_import_internal.hpp"
#include "axklib/resample.hpp"
#include "terminal_loop_resample.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace axk {
namespace {

Error audio_import_error(std::string message) {
    return make_error(ErrorCode::audio_unsupported_format, ErrorCategory::audio, std::move(message));
}

Error wave_data_too_large_error(std::uint64_t bytes_per_channel) {
    constexpr double bytes_per_mib = 1024.0 * 1024.0;
    return make_error(
        ErrorCode::audio_wave_data_too_large, ErrorCategory::audio,
        std::format("Converted Wave Data is {:.1f} MiB per channel ({} bytes); A-series hardware supports at most "
                    "32 MiB per channel ({} bytes)",
                    static_cast<double>(bytes_per_channel) / bytes_per_mib, bytes_per_channel,
                    maximum_wave_data_pcm16_bytes_per_channel));
}

void attach_sampler_metadata(AudioSourceInfo &result, const RandomAccessReader &reader) {
    auto metadata = audio_import_detail::inspect_wav_sampler_metadata(
        reader, result.frame_count, result.source_sample_rate, result.output_sample_rate);
    if (!metadata) {
        result.issues.push_back(
            {"wav_sampler_metadata_unreadable", "WAV sampler metadata could not be read and was ignored", false});
        return;
    }
    result.sampler_defaults = std::move(metadata->settings);
    result.issues.insert(result.issues.end(), std::make_move_iterator(metadata->issues.begin()),
                         std::make_move_iterator(metadata->issues.end()));
}

} // namespace

Result<audio_import_detail::ProjectedAudioSize>
audio_import_detail::project_sampler_audio_size(std::uint64_t source_frames, std::size_t channels,
                                                std::uint32_t source_rate, std::uint32_t output_rate,
                                                std::uint8_t output_sample_width_bytes) {
    if ((channels != 1U && channels != 2U) || source_rate == 0U || output_rate == 0U ||
        (output_sample_width_bytes != 1U && output_sample_width_bytes != 2U)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument, ErrorCategory::audio,
                                          "audio size projection requires mono or stereo audio and valid rates")};
    }
    const auto whole = source_frames / source_rate;
    const auto remainder = source_frames % source_rate;
    if (whole > std::numeric_limits<std::uint64_t>::max() / output_rate) {
        return std::unexpected{
            make_error(ErrorCode::integer_overflow, ErrorCategory::audio, "projected Wave Data size overflows")};
    }
    const auto whole_output = whole * output_rate;
    const auto partial_numerator = remainder * output_rate;
    const auto partial_output = partial_numerator / source_rate + (partial_numerator % source_rate == 0U ? 0U : 1U);
    if (whole_output > std::numeric_limits<std::uint64_t>::max() - partial_output) {
        return std::unexpected{
            make_error(ErrorCode::integer_overflow, ErrorCategory::audio, "projected Wave Data size overflows")};
    }
    const auto output_frames = whole_output + partial_output;
    if (output_frames > std::numeric_limits<std::uint64_t>::max() / output_sample_width_bytes) {
        return std::unexpected{
            make_error(ErrorCode::integer_overflow, ErrorCategory::audio, "projected Wave Data size overflows")};
    }
    const auto bytes_per_channel = output_frames * output_sample_width_bytes;
    if (bytes_per_channel > std::numeric_limits<std::uint64_t>::max() / channels) {
        return std::unexpected{
            make_error(ErrorCode::integer_overflow, ErrorCategory::audio, "projected Wave Data size overflows")};
    }
    return ProjectedAudioSize{
        .output_frames = output_frames,
        .bytes_per_channel = bytes_per_channel,
        .total_bytes = bytes_per_channel * channels,
        .valid = output_frames <= maximum_wave_data_frames_per_channel,
    };
}

Result<std::uint32_t> choose_sampler_sample_rate(std::uint32_t source_rate,
                                                 std::optional<std::uint32_t> target_sample_rate) {
    if (target_sample_rate) {
        if (!std::ranges::contains(supported_sampler_sample_rates, *target_sample_rate)) {
            return std::unexpected{audio_import_error("target sample rate is not supported by A-series hardware")};
        }
        return *target_sample_rate;
    }
    return std::ranges::contains(supported_sampler_sample_rates, source_rate) ? source_rate
                                                                              : default_sampler_sample_rate;
}

Result<AudioSourceInfo> inspect_sampler_audio(const std::filesystem::path &path,
                                              std::optional<std::uint32_t> target_sample_rate) {
    const auto source = audio_import_detail::inspect_sndfile(path);
    if (!source)
        return std::unexpected{source.error()};
    const auto output_rate = choose_sampler_sample_rate(source->sample_rate, target_sample_rate);
    if (!output_rate)
        return std::unexpected{output_rate.error()};
    const auto projected = audio_import_detail::project_sampler_audio_size(source->frames, source->channels,
                                                                           source->sample_rate, *output_rate);
    if (!projected)
        return std::unexpected{projected.error()};
    const bool resampled = *output_rate != source->sample_rate;
    const bool dither = resampled || source->reduces_precision;
    AudioSourceInfo result{
        .source_format = source->format,
        .source_subtype = source->subtype,
        .channels = static_cast<std::uint8_t>(source->channels),
        .frame_count = source->frames,
        .source_sample_rate = source->sample_rate,
        .output_sample_rate = *output_rate,
        .source_sample_width_bits = source->sample_width_bits,
        .output_sample_width_bits = sampler_output_sample_width_bits,
        .resampled = resampled,
        .quantized = dither,
        .sample_width_converted = source->sample_width_bits != 16U,
        .dither_algorithm = dither ? std::string{audio_import_detail::dither_algorithm} : std::string{},
        .projected_output_frame_count = projected->output_frames,
        .projected_output_bytes_per_channel = projected->bytes_per_channel,
        .projected_output_bytes_total = projected->total_bytes,
        .maximum_output_bytes_per_channel = maximum_wave_data_pcm16_bytes_per_channel,
        .sampler_defaults = {},
        .valid = projected->valid,
        .issues = {},
    };
    if (auto reader = FileReader::open(path); reader)
        attach_sampler_metadata(result, **reader);
    else
        result.issues.push_back(
            {"wav_sampler_metadata_unreadable", "WAV sampler metadata could not be read and was ignored", false});
    if (!projected->valid) {
        const auto error = wave_data_too_large_error(projected->bytes_per_channel);
        result.issues.push_back({"wave_data_channel_too_large", error.message, true});
    }
    return result;
}

Result<AudioSourceInfo> inspect_sampler_audio(const RandomAccessReader &reader,
                                              std::optional<std::uint32_t> target_sample_rate) {
    const auto source = audio_import_detail::inspect_sndfile(reader);
    if (!source)
        return std::unexpected{source.error()};
    const auto output_rate = choose_sampler_sample_rate(source->sample_rate, target_sample_rate);
    if (!output_rate)
        return std::unexpected{output_rate.error()};
    const auto projected = audio_import_detail::project_sampler_audio_size(source->frames, source->channels,
                                                                           source->sample_rate, *output_rate);
    if (!projected)
        return std::unexpected{projected.error()};
    const bool resampled = *output_rate != source->sample_rate;
    const bool dither = resampled || source->reduces_precision;
    AudioSourceInfo result{
        .source_format = source->format,
        .source_subtype = source->subtype,
        .channels = static_cast<std::uint8_t>(source->channels),
        .frame_count = source->frames,
        .source_sample_rate = source->sample_rate,
        .output_sample_rate = *output_rate,
        .source_sample_width_bits = source->sample_width_bits,
        .output_sample_width_bits = sampler_output_sample_width_bits,
        .resampled = resampled,
        .quantized = dither,
        .sample_width_converted = source->sample_width_bits != 16U,
        .dither_algorithm = dither ? std::string{audio_import_detail::dither_algorithm} : std::string{},
        .projected_output_frame_count = projected->output_frames,
        .projected_output_bytes_per_channel = projected->bytes_per_channel,
        .projected_output_bytes_total = projected->total_bytes,
        .maximum_output_bytes_per_channel = maximum_wave_data_pcm16_bytes_per_channel,
        .sampler_defaults = {},
        .valid = projected->valid,
        .issues = {},
    };
    attach_sampler_metadata(result, reader);
    if (!projected->valid) {
        const auto error = wave_data_too_large_error(projected->bytes_per_channel);
        result.issues.push_back({"wave_data_channel_too_large", error.message, true});
    }
    return result;
}

namespace {
using audio_import_detail::SourceAudioInfo;

Result<audio_import_detail::QuantizedPcm16> quantize_at_rate(std::vector<double> samples, const SourceAudioInfo &source,
                                                             std::uint32_t output_rate, bool dither,
                                                             std::optional<std::size_t> terminal_loop_start) {
    if (output_rate != source.sample_rate) {
        std::optional<std::size_t> playable;
        if (terminal_loop_start) {
            constexpr std::uint64_t context_output_frames = 2048U;
            const auto context = std::max(
                context_output_frames, (context_output_frames * source.sample_rate + output_rate - 1U) / output_rate);
            if (context > 65536U)
                return std::unexpected(audio_import_error("Terminal loop resampling ratio exceeds the context limit"));
            const auto count = samples.size();
            const auto period = count - *terminal_loop_start;
            // Match the finite soxr stream length. The repeated right context is
            // used by the filter only, never emitted or included in dither stats.
            const auto ratio = static_cast<double>(source.sample_rate) / output_rate;
            playable = static_cast<std::size_t>(std::floor(static_cast<double>(count) / ratio + 0.5));
            samples.reserve(count + static_cast<std::size_t>(context));
            for (std::size_t i = 0; i < static_cast<std::size_t>(context); ++i)
                samples.push_back(samples[*terminal_loop_start + i % period]);
        }
        auto converted = audio::resample_vhq(samples, source.channels, source.sample_rate, output_rate);
        if (!converted)
            return std::unexpected(converted.error());
        if (playable) {
            if (*playable > converted->size())
                return std::unexpected(audio_import_error("Terminal loop resampling produced incomplete PCM"));
            converted->resize(*playable);
        }
        samples = std::move(*converted);
    }
    return audio_import_detail::quantize_pcm16(samples, dither);
}

template <typename ReadInteger, typename ReadFloating>
Result<ImportedAudio> import_frames(const SourceAudioInfo &source, std::optional<std::uint32_t> target_rate,
                                    ReadInteger read_integer, ReadFloating read_floating) {
    const auto output_rate = choose_sampler_sample_rate(source.sample_rate, target_rate);
    if (!output_rate)
        return std::unexpected(output_rate.error());
    const auto projected = audio_import_detail::project_sampler_audio_size(source.frames, source.channels,
                                                                           source.sample_rate, *output_rate);
    if (!projected)
        return std::unexpected(projected.error());
    if (!projected->valid)
        return std::unexpected(wave_data_too_large_error(projected->bytes_per_channel));
    const bool resampled = *output_rate != source.sample_rate;
    const bool exact_integer = (source.is_pcm8 || source.is_pcm16) && !resampled;
    const bool dither = resampled || source.reduces_precision;
    const auto finish = [&](std::span<const std::int16_t> samples, std::uint64_t clipped) -> Result<ImportedAudio> {
        const auto frames = samples.size() / source.channels;
        if (frames > maximum_wave_data_frames_per_channel)
            return std::unexpected(wave_data_too_large_error(frames * sizeof(std::int16_t)));
        ImportedAudio result;
        result.source_format = source.format;
        result.source_subtype = source.subtype;
        result.source_channels = static_cast<std::uint8_t>(source.channels);
        result.source_sample_rate = source.sample_rate;
        result.output_sample_rate = *output_rate;
        result.source_sample_width_bits = source.sample_width_bits;
        result.output_sample_width_bits = sampler_output_sample_width_bits;
        result.output_frames = frames;
        result.pcm_channels = audio_import_detail::split_pcm16(samples, source.channels);
        result.resampled = resampled;
        result.quantized = !exact_integer;
        result.sample_width_converted = source.sample_width_bits != 16U;
        if (dither)
            result.dither_algorithm = std::string{audio_import_detail::dither_algorithm};
        result.clipped_samples = clipped;
        return result;
    };
    if (exact_integer) {
        auto decoded = read_integer();
        if (!decoded)
            return std::unexpected(decoded.error());
        return finish(*decoded, 0U);
    }
    auto decoded = read_floating();
    if (!decoded)
        return std::unexpected(decoded.error());
    auto converted = quantize_at_rate(std::move(*decoded), source, *output_rate, dither, std::nullopt);
    if (!converted)
        return std::unexpected(converted.error());
    return finish(converted->samples, converted->clipped_samples);
}

template <typename Input>
Result<ImportedAudio> import_container(const Input &input, const AudioImportOptions &options) {
    if (options.expected_channels != 1U && options.expected_channels != 2U)
        return std::unexpected(audio_import_error("expected channel count must be one or two"));
    const auto source = audio_import_detail::inspect_sndfile(input, options.expected_channels);
    if (!source)
        return std::unexpected(source.error());
    return import_frames(
        *source, options.target_sample_rate, [&] { return audio_import_detail::decode_sndfile_pcm16(input, *source); },
        [&] { return audio_import_detail::decode_sndfile_float64(input, *source); });
}
} // namespace

Result<ImportedAudio> import_sampler_audio(const std::filesystem::path &path, const AudioImportOptions &options) {
    auto result = import_container(path, options);
    if (result)
        result->source_path = path;
    return result;
}

Result<ImportedAudio> import_sampler_audio(const RandomAccessReader &reader, const AudioImportOptions &options) {
    return import_container(reader, options);
}

namespace {
Result<MonoPcmImportResult> import_mono_pcm16_impl(std::span<const std::int16_t> frames, std::uint32_t source_rate,
                                                   std::uint32_t target_rate,
                                                   std::optional<std::size_t> terminal_loop_start,
                                                   bool repair_short_loop) {
    if (frames.empty())
        return std::unexpected(audio_import_error("PCM source has no frames"));
    if (terminal_loop_start && *terminal_loop_start >= frames.size())
        return std::unexpected(audio_import_error("Terminal PCM loop must start inside the playable frames"));
    const SourceAudioInfo source{.format = "PCM",
                                 .subtype = "PCM_16",
                                 .channels = 1U,
                                 .frames = frames.size(),
                                 .sample_rate = source_rate,
                                 .sample_width_bits = 16U,
                                 .is_pcm16 = true};
    if (const auto bounded = audio_import_detail::validate_source_resource_limits(
            source, source_rate == target_rate ? sizeof(std::int16_t) : sizeof(double));
        !bounded)
        return std::unexpected(bounded.error());
    const auto output_rate = choose_sampler_sample_rate(source.sample_rate, target_rate);
    if (!output_rate)
        return std::unexpected(output_rate.error());
    const auto projected = audio_import_detail::project_sampler_audio_size(source.frames, source.channels,
                                                                           source.sample_rate, *output_rate);
    if (!projected)
        return std::unexpected(projected.error());
    if (!projected->valid)
        return std::unexpected(wave_data_too_large_error(projected->bytes_per_channel));
    const bool resampled = *output_rate != source.sample_rate;
    const auto finish = [&](std::span<const std::int16_t> samples, std::uint64_t clipped,
                            std::optional<TerminalLoopGeometry> geometry) -> Result<MonoPcmImportResult> {
        const auto count = samples.size();
        if (count > maximum_wave_data_frames_per_channel)
            return std::unexpected(wave_data_too_large_error(count * sizeof(std::int16_t)));
        ImportedAudio result;
        result.source_format = source.format;
        result.source_subtype = source.subtype;
        result.source_channels = 1U;
        result.source_sample_rate = source.sample_rate;
        result.output_sample_rate = *output_rate;
        result.source_sample_width_bits = source.sample_width_bits;
        result.output_sample_width_bits = sampler_output_sample_width_bits;
        result.output_frames = count;
        result.pcm_channels = audio_import_detail::split_pcm16(samples, 1U);
        result.resampled = resampled;
        result.quantized = resampled;
        result.sample_width_converted = false;
        if (resampled)
            result.dither_algorithm = std::string{audio_import_detail::dither_algorithm};
        result.clipped_samples = clipped;
        return MonoPcmImportResult{std::move(result), geometry};
    };
    if (!resampled) {
        std::optional<TerminalLoopGeometry> geometry;
        if (repair_short_loop && terminal_loop_start) {
            const auto period = frames.size() - *terminal_loop_start;
            geometry = TerminalLoopGeometry{
                .loop_start_frame = *terminal_loop_start,
                .loop_length_frames = period,
                .source_period_frames = static_cast<std::uint32_t>(
                    std::min<std::size_t>(period, std::numeric_limits<std::uint32_t>::max())),
                .copies = 0U,
                .bridge_frames = 0U,
                .outcome = TerminalLoopRepairOutcome::not_applicable,
            };
        }
        return finish(frames, 0U, geometry);
    }
    // libsndfile normalizes signed PCM16 to [-1, 32767/32768] on float reads.
    std::vector<double> normalized;
    normalized.reserve(frames.size());
    for (const auto sample : frames)
        normalized.push_back(static_cast<double>(sample) / 32768.0);
    auto converted = quantize_at_rate(std::move(normalized), source, *output_rate, true, terminal_loop_start);
    if (!converted)
        return std::unexpected(converted.error());
    std::optional<TerminalLoopGeometry> geometry;
    if (repair_short_loop && terminal_loop_start) {
        auto repaired = audio_import_detail::repair_terminal_loop(frames, converted->samples, *terminal_loop_start,
                                                                  source.sample_rate, *output_rate);
        if (repaired.geometry.outcome == TerminalLoopRepairOutcome::repaired)
            converted->samples = std::move(repaired.pcm);
        geometry = repaired.geometry;
    }
    return finish(converted->samples, converted->clipped_samples, geometry);
}
} // namespace

Result<ImportedAudio> import_mono_pcm16(std::span<const std::int16_t> frames, std::uint32_t source_rate,
                                        std::uint32_t target_rate, std::optional<std::size_t> terminal_loop_start) {
    auto imported = import_mono_pcm16_impl(frames, source_rate, target_rate, terminal_loop_start, false);
    if (!imported)
        return std::unexpected(imported.error());
    return std::move(imported->audio);
}

Result<MonoPcmImportResult> import_mono_pcm16_with_loop(std::span<const std::int16_t> frames, std::uint32_t source_rate,
                                                        std::uint32_t target_rate,
                                                        std::optional<std::size_t> terminal_loop_start) {
    return import_mono_pcm16_impl(frames, source_rate, target_rate, terminal_loop_start, true);
}

} // namespace axk
