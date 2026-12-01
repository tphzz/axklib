#include "terminal_loop_resample.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

#include "axklib/writer.hpp"

namespace axk::audio_import_detail {
namespace {

constexpr std::size_t min_source_period = 2U;
constexpr std::size_t max_source_period = 512U;
constexpr std::uint32_t max_period_copies = 8U;
constexpr std::uint64_t max_synthesized_frames = 8192U;
constexpr double trigger_pitch_error_cents = 5.0;
constexpr double target_pitch_error_cents = 1.0;
constexpr std::size_t entry_keep_frames = 4U;
constexpr std::size_t max_bridge_join_frames = 32U;

std::uint64_t scale_frames(std::uint64_t frames, std::uint32_t source_rate, std::uint32_t target_rate) {
    return (frames * static_cast<std::uint64_t>(target_rate) + static_cast<std::uint64_t>(source_rate) / 2U) /
           static_cast<std::uint64_t>(source_rate);
}

double loop_pitch_error_cents(std::uint64_t period, std::uint32_t copies, std::uint64_t length,
                              std::uint32_t source_rate, std::uint32_t target_rate) {
    const double ratio =
        (static_cast<double>(copies) * static_cast<double>(period) * static_cast<double>(target_rate)) /
        (static_cast<double>(source_rate) * static_cast<double>(length));
    return 1200.0 * std::log2(ratio);
}

} // namespace

TerminalLoopRepairResult repair_terminal_loop(std::span<const std::int16_t> source,
                                              std::span<const std::int16_t> baseline, std::size_t loop_start,
                                              std::uint32_t source_rate, std::uint32_t target_rate) {
    auto passthrough = [&](TerminalLoopRepairOutcome outcome, std::uint64_t start, std::uint64_t length,
                           std::uint32_t period = 0U, std::uint32_t copies = 0U) -> TerminalLoopRepairResult {
        return {
            .pcm = {},
            .geometry =
                {
                    .loop_start_frame = start,
                    .loop_length_frames = length,
                    .source_period_frames = period,
                    .copies = copies,
                    .bridge_frames = 0U,
                    .outcome = outcome,
                },
        };
    };

    if (source_rate == 0U || target_rate == 0U || loop_start >= source.size())
        return passthrough(TerminalLoopRepairOutcome::not_applicable, 0U, 0U);

    const std::size_t period = source.size() - loop_start;
    const std::uint64_t out_start = scale_frames(loop_start, source_rate, target_rate);
    const std::uint64_t baseline_len = baseline.size() > out_start ? baseline.size() - out_start : 0U;

    if (source_rate == target_rate || period < min_source_period || period > max_source_period || baseline_len == 0U)
        return passthrough(
            TerminalLoopRepairOutcome::not_applicable, out_start, baseline_len,
            static_cast<std::uint32_t>(std::min<std::size_t>(period, std::numeric_limits<std::uint32_t>::max())));

    const auto period_u32 = static_cast<std::uint32_t>(period);
    if (std::abs(loop_pitch_error_cents(period, 1U, baseline_len, source_rate, target_rate)) <
        trigger_pitch_error_cents)
        return passthrough(TerminalLoopRepairOutcome::not_applicable, out_start, baseline_len, period_u32);

    std::uint32_t chosen_copies = 0U;
    std::uint64_t chosen_len = 0U;
    for (std::uint32_t copies = 1U; copies <= max_period_copies; ++copies) {
        const std::uint64_t candidate_len =
            scale_frames(static_cast<std::uint64_t>(copies) * period, source_rate, target_rate);
        if (candidate_len > 1U && std::abs(loop_pitch_error_cents(period, copies, candidate_len, source_rate,
                                                                  target_rate)) <= target_pitch_error_cents) {
            chosen_copies = copies;
            chosen_len = candidate_len;
            break;
        }
    }
    if (chosen_copies == 0U || chosen_len > max_synthesized_frames)
        return passthrough(TerminalLoopRepairOutcome::not_applicable, out_start, baseline_len, period_u32);

    if (out_start > maximum_wave_data_frames_per_channel ||
        2U * chosen_len > maximum_wave_data_frames_per_channel - out_start)
        return passthrough(TerminalLoopRepairOutcome::not_applicable, out_start, baseline_len, period_u32);

    const std::size_t join = std::min<std::size_t>(
        {max_bridge_join_frames, static_cast<std::size_t>(baseline_len / 2U), static_cast<std::size_t>(chosen_len)});
    if (join <= entry_keep_frames + 1U)
        return passthrough(TerminalLoopRepairOutcome::not_applicable, out_start, baseline_len, period_u32);

    const auto cycle = source.subspan(loop_start, period);
    const double period_d = static_cast<double>(period);
    const double ratio = static_cast<double>(source_rate) / static_cast<double>(target_rate);
    const double phase = static_cast<double>(out_start) * ratio - static_cast<double>(loop_start);
    const double step = static_cast<double>(chosen_copies) * period_d / static_cast<double>(chosen_len);
    const std::size_t nyquist_bin = period / 2U;

    std::size_t usable_harmonics = 0U;
    for (std::size_t k = 0U; k <= nyquist_bin; ++k) {
        if (static_cast<double>(k) * step < period_d * 0.5)
            usable_harmonics = k + 1U;
        else
            break;
    }

    constexpr double two_pi = 2.0 * std::numbers::pi;
    std::vector<double> cos_coeff(usable_harmonics, 0.0);
    std::vector<double> sin_coeff(usable_harmonics, 0.0);
    for (std::size_t k = 0U; k < usable_harmonics; ++k) {
        const double weight = (k == 0U || (period % 2U == 0U && k * 2U == period)) ? 1.0 : 2.0;
        const double omega = two_pi * static_cast<double>(k) / period_d;
        const double c_step = std::cos(omega);
        const double s_step = std::sin(omega);
        double c = 1.0;
        double s = 0.0;
        double re = 0.0;
        double im = 0.0;
        for (std::size_t m = 0U; m < period; ++m) {
            const double x = static_cast<double>(cycle[m]);
            re += x * c;
            im += x * s;
            const double next_c = c * c_step - s * s_step;
            const double next_s = s * c_step + c * s_step;
            c = next_c;
            s = next_s;
        }
        const double scale = weight / period_d;
        cos_coeff[k] = re * scale;
        sin_coeff[k] = im * scale;
    }

    const auto synthesized_count = static_cast<std::size_t>(chosen_len);
    std::vector<std::int16_t> encoded(synthesized_count);
    for (std::size_t n = 0U; n < synthesized_count; ++n) {
        const double pos = phase + static_cast<double>(n) * step;
        const double theta = two_pi * pos / period_d;
        const double c_step = std::cos(theta);
        const double s_step = std::sin(theta);
        double c = 1.0;
        double s = 0.0;
        double value = 0.0;
        for (std::size_t k = 0U; k < usable_harmonics; ++k) {
            value += cos_coeff[k] * c + sin_coeff[k] * s;
            const double next_c = c * c_step - s * s_step;
            const double next_s = s * c_step + c * s_step;
            c = next_c;
            s = next_s;
        }
        if (!std::isfinite(value) || value > 32767.0 || value < -32768.0)
            return passthrough(TerminalLoopRepairOutcome::skipped_clipping, out_start, baseline_len, period_u32,
                               chosen_copies);
        encoded[n] = static_cast<std::int16_t>(std::llround(value));
    }

    std::vector<std::int16_t> bridge = encoded;
    for (std::size_t i = 0U; i < entry_keep_frames; ++i)
        bridge[i] = baseline[static_cast<std::size_t>(out_start) + i];
    const double denom = static_cast<double>(join - entry_keep_frames - 1U);
    for (std::size_t i = entry_keep_frames; i < join; ++i) {
        const double u = std::numbers::pi * static_cast<double>(i - entry_keep_frames) / denom;
        const double gain = 0.5 * (1.0 - std::cos(u));
        const double blended = (1.0 - gain) * static_cast<double>(baseline[static_cast<std::size_t>(out_start) + i]) +
                               gain * static_cast<double>(encoded[i]);
        bridge[i] = static_cast<std::int16_t>(std::clamp<long long>(std::llround(blended), -32768LL, 32767LL));
    }

    std::vector<std::int16_t> output;
    output.reserve(static_cast<std::size_t>(out_start) + bridge.size() + encoded.size());
    output.insert(output.end(), baseline.begin(), baseline.begin() + static_cast<std::ptrdiff_t>(out_start));
    output.insert(output.end(), bridge.begin(), bridge.end());
    output.insert(output.end(), encoded.begin(), encoded.end());

    return {
        .pcm = std::move(output),
        .geometry =
            {
                .loop_start_frame = out_start + chosen_len,
                .loop_length_frames = chosen_len,
                .source_period_frames = period_u32,
                .copies = chosen_copies,
                .bridge_frames = chosen_len,
                .outcome = TerminalLoopRepairOutcome::repaired,
            },
    };
}

} // namespace axk::audio_import_detail
