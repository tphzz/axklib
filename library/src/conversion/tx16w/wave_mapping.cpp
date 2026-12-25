#include "axklib/tx16w_wave_mapping.hpp"

#include <algorithm>
#include <cmath>
#include <expected>
#include <limits>
#include <utility>
#include <vector>

#include "axklib/resample.hpp"

namespace axk::conversion::tx16w_wave_disk {
namespace {
constexpr std::uint32_t minimum_part_frames = 64U;
constexpr std::uint32_t maximum_part_frames = 0x1ffffU;

std::uint64_t scale_frames(std::uint64_t frames, std::uint32_t source_rate, std::uint32_t target_rate) noexcept {
    if (source_rate == target_rate)
        return frames;
    const auto ratio = static_cast<double>(source_rate) / static_cast<double>(target_rate);
    return static_cast<std::uint64_t>(std::floor(static_cast<double>(frames) / ratio + 0.5));
}

std::uint64_t min_source_for_output(std::uint64_t target_frames, std::uint32_t source_rate,
                                    std::uint32_t target_rate) noexcept {
    const auto lhs = target_frames * source_rate;
    const auto half = static_cast<std::uint64_t>(source_rate / 2U);
    if (lhs <= half)
        return 0U;
    return (lhs - half + target_rate - 1U) / target_rate;
}

enum class RateAttemptError { none, exceeded_maximum, invalid_range };

struct RateAttempt {
    RateAttemptError error{RateAttemptError::none};
    MappedWave mapped{};
};

RateAttempt map_looped_at_rate(const WaveTransfer &wave, std::uint32_t attack_src, std::uint32_t active_source_frames,
                               std::uint32_t trimmed_tail_frames, std::uint32_t rate, bool fallback) {
    const auto loop_src = static_cast<std::uint64_t>(wave.loop_length);
    std::uint64_t attack_cycles = 0U;
    auto attack_total_src = static_cast<std::uint64_t>(attack_src);
    auto attack_out = scale_frames(attack_total_src, wave.rate, rate);
    if (attack_out < minimum_part_frames) {
        const auto needed = min_source_for_output(minimum_part_frames, wave.rate, rate);
        attack_cycles = needed > attack_src ? (needed - attack_src + loop_src - 1U) / loop_src : 1U;
        if (attack_cycles == 0U)
            attack_cycles = 1U;
        while (attack_cycles > 1U &&
               scale_frames(attack_src + (attack_cycles - 1U) * loop_src, wave.rate, rate) >= minimum_part_frames)
            --attack_cycles;
        while (scale_frames(attack_src + attack_cycles * loop_src, wave.rate, rate) < minimum_part_frames)
            ++attack_cycles;
        attack_total_src = attack_src + attack_cycles * loop_src;
        attack_out = scale_frames(attack_total_src, wave.rate, rate);
    }
    if (attack_out > maximum_part_frames)
        return {RateAttemptError::exceeded_maximum, {}};
    if (attack_out < minimum_part_frames)
        return {RateAttemptError::invalid_range, {}};

    const auto total_needed_src = min_source_for_output(attack_out + minimum_part_frames, wave.rate, rate);
    std::uint64_t repeat_cycles =
        total_needed_src > attack_total_src ? (total_needed_src - attack_total_src + loop_src - 1U) / loop_src : 1U;
    if (repeat_cycles == 0U)
        repeat_cycles = 1U;
    while (repeat_cycles > 1U &&
           scale_frames(attack_total_src + (repeat_cycles - 1U) * loop_src, wave.rate, rate) - attack_out >=
               minimum_part_frames)
        --repeat_cycles;
    while (scale_frames(attack_total_src + repeat_cycles * loop_src, wave.rate, rate) - attack_out <
           minimum_part_frames)
        ++repeat_cycles;

    const auto total_src = attack_total_src + repeat_cycles * loop_src;
    const auto total_out = scale_frames(total_src, wave.rate, rate);
    const auto repeat_out = total_out - attack_out;
    if (repeat_out > maximum_part_frames)
        return {RateAttemptError::exceeded_maximum, {}};
    if (repeat_out < minimum_part_frames || total_src > std::numeric_limits<std::uint32_t>::max() ||
        attack_cycles > std::numeric_limits<std::uint32_t>::max() ||
        repeat_cycles > std::numeric_limits<std::uint32_t>::max())
        return {RateAttemptError::invalid_range, {}};

    return {RateAttemptError::none,
            MappedWave{tx16w::WaveEncoding{rate, static_cast<std::uint32_t>(attack_out),
                                           static_cast<std::uint32_t>(repeat_out), true},
                       active_source_frames, trimmed_tail_frames, static_cast<std::uint32_t>(attack_cycles),
                       static_cast<std::uint32_t>(repeat_cycles), fallback}};
}
} // namespace

Result<MappedWave> map_playback(const WaveTransfer &wave) {
    const auto fail = [](const char *reason) -> Result<MappedWave> {
        return std::unexpected(make_error(ErrorCode::unsupported_profile, ErrorCategory::audio, reason));
    };
    const bool looped = wave.loop_mode == WavePlayback::forward_loop;
    if (!wave.rate ||
        (!looped && wave.loop_mode != WavePlayback::forward_one_shot && wave.loop_mode != WavePlayback::forward))
        return fail("Only unlooped forward playback and forward loops without release tails can be written");

    if (!looped) {
        constexpr std::uint32_t rate = 33333U;
        const auto frames = scale_frames(wave.frame_count, wave.rate, rate);
        if (frames < 2U * minimum_part_frames || frames > 2U * maximum_part_frames)
            return fail("TX16W attack and repeat each require 64 to 131071 frames; padding or truncation would change "
                        "playback");
        const auto attack = std::min(static_cast<std::uint32_t>(frames) - minimum_part_frames, maximum_part_frames);
        const auto repeat = static_cast<std::uint32_t>(frames) - attack;
        return MappedWave{tx16w::WaveEncoding{rate, attack, repeat, false}, wave.frame_count, 0U, 0U, 1U, false};
    }

    if (wave.loop_length == 0U)
        return fail("Source forward loop has zero length");
    if (wave.loop_start < wave.first_frame || static_cast<std::uint64_t>(wave.loop_start) + wave.loop_length >
                                                  static_cast<std::uint64_t>(wave.first_frame) + wave.frame_count)
        return fail("Source loop extends outside the playback window");

    const auto attack_src = wave.loop_start - wave.first_frame;
    const auto active_source_frames = attack_src + wave.loop_length;
    const auto trimmed_tail_frames = wave.frame_count - active_source_frames;

    // Of the proven encodings, 50 kHz is available only for looped Waves. If 50 kHz exceeds
    // TX16W's 131071-frame per-part limit, step down to 33333 Hz before rejecting the Wave.
    if (wave.rate >= 41667U) {
        const auto high =
            map_looped_at_rate(wave, attack_src, active_source_frames, trimmed_tail_frames, 50000U, false);
        if (high.error == RateAttemptError::none)
            return high.mapped;
        if (high.error == RateAttemptError::exceeded_maximum) {
            const auto low =
                map_looped_at_rate(wave, attack_src, active_source_frames, trimmed_tail_frames, 33333U, true);
            if (low.error == RateAttemptError::none)
                return low.mapped;
        }
        return fail("Mapped loop is outside the TX16W attack or repeat length range");
    }

    const auto low = map_looped_at_rate(wave, attack_src, active_source_frames, trimmed_tail_frames, 33333U, false);
    if (low.error == RateAttemptError::none)
        return low.mapped;
    return fail("Mapped loop is outside the TX16W attack or repeat length range");
}

std::int16_t quantize_pcm12(double value) {
    return static_cast<std::int16_t>(std::clamp(std::round(value / 16.0), -2048.0, 2047.0) * 16.0);
}

Result<RenderedWave> render_wave(const WaveTransfer &wave, const MappedWave &mapped, const CancellationToken &cancel) {
    const auto &encoding = mapped.encoding;
    const auto frames = encoding.attack_frames + encoding.repeat_frames;
    auto samples = wave.read(0U, mapped.source_frames, cancel);
    if (!samples)
        return std::unexpected(samples.error());

    if (encoding.looped && (mapped.attack_loop_cycles > 0U || mapped.repeat_loop_cycles > 1U)) {
        const auto attack_src = static_cast<std::size_t>(wave.loop_start - wave.first_frame);
        if (attack_src > samples->size())
            return std::unexpected(make_error(ErrorCode::invalid_argument, ErrorCategory::audio,
                                              "Loop attack boundary exceeds the source Wave Data"));
        const auto loop_src = static_cast<std::size_t>(wave.loop_length);
        const auto cycles = static_cast<std::size_t>(mapped.attack_loop_cycles) + mapped.repeat_loop_cycles;
        std::vector<std::int16_t> unrolled;
        unrolled.reserve(attack_src + cycles * loop_src);
        unrolled.insert(unrolled.end(), samples->begin(), samples->begin() + static_cast<std::ptrdiff_t>(attack_src));
        for (std::size_t c = 0U; c < cycles; ++c)
            unrolled.insert(unrolled.end(), samples->begin() + static_cast<std::ptrdiff_t>(attack_src), samples->end());
        *samples = std::move(unrolled);
    }

    bool rounded = false;
    if (wave.rate != encoding.sample_rate) {
        std::vector<double> input(samples->begin(), samples->end());
        auto result = audio::resample_vhq(input, 1, wave.rate, encoding.sample_rate);
        if (!result)
            return std::unexpected(result.error());
        if (result->size() != frames)
            return std::unexpected(make_error(ErrorCode::audio_unsupported_format, ErrorCategory::audio,
                                              "Resampling did not produce the reviewed frame count"));
        samples->resize(frames);
        for (std::size_t n = 0; n < frames; ++n) {
            (*samples)[n] = quantize_pcm12((*result)[n]);
            rounded |= static_cast<double>((*samples)[n]) != (*result)[n];
        }
    } else {
        for (auto &value : *samples) {
            const auto q = quantize_pcm12(value);
            rounded |= q != value;
            value = q;
        }
    }

    if (auto active = cancel.check(); !active)
        return std::unexpected(active.error());
    auto encoded = tx16w::encode_wave(encoding, *samples);
    if (!encoded)
        return std::unexpected(encoded.error());
    return RenderedWave{std::move(*encoded), rounded};
}

std::string wave_filename(std::string_view source_name, std::size_t slot) {
    std::string name;
    for (auto c : source_name) {
        if (name.size() == 8U)
            break;
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
        name += ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') ? c : '_';
    }
    if (name.empty())
        name = "WAVE";
    return name + (slot < 10U ? ".W0" : ".W") + std::to_string(slot);
}
} // namespace axk::conversion::tx16w_wave_disk
