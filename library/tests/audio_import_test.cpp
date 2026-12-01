#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <limits>
#include <numbers>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <sndfile.h>

#include "audio_import_internal.hpp"
#include "axklib/audio.hpp"
#include "axklib/pcm_import.hpp"
#include "axklib/resample.hpp"
#include "axklib/writer.hpp"

namespace detail = axk::audio_import_detail;

TEST(NativePcmImport, EqualRatePreservesSignedExtremaAndDoesNotDither) {
    const std::array<std::int16_t, 5U> frames{-32768, -32, 0, 4656, 32767};
    const auto audio = axk::import_mono_pcm16(frames, 44100U, 44100U);
    ASSERT_TRUE(audio) << audio.error().message;
    ASSERT_EQ(audio->pcm_channels.size(), 1U);
    const std::vector<std::byte> expected{std::byte{0x00}, std::byte{0x80}, std::byte{0xe0}, std::byte{0xff},
                                          std::byte{0x00}, std::byte{0x00}, std::byte{0x30}, std::byte{0x12},
                                          std::byte{0xff}, std::byte{0x7f}};
    EXPECT_EQ(audio->pcm_channels.front(), expected);
    EXPECT_EQ(audio->output_frames, frames.size());
    EXPECT_EQ(audio->source_sample_rate, 44100U);
    EXPECT_EQ(audio->output_sample_rate, 44100U);
    EXPECT_FALSE(audio->resampled);
    EXPECT_FALSE(audio->quantized);
    EXPECT_TRUE(audio->dither_algorithm.empty());
}

TEST(NativePcmImport, RejectsEmptyInputInvalidRatesAndOversizedProjectedOutput) {
    const std::array<std::int16_t, 400U> frames{};
    EXPECT_FALSE(axk::import_mono_pcm16({}, 44100U, 44100U));
    EXPECT_FALSE(axk::import_mono_pcm16(frames, 0U, 44100U));
    EXPECT_FALSE(axk::import_mono_pcm16(frames, 44100U, 12345U));
    const auto oversized = axk::import_mono_pcm16(frames, 1U, 48000U);
    ASSERT_FALSE(oversized);
    EXPECT_EQ(oversized.error().code, axk::ErrorCode::audio_wave_data_too_large);
}

TEST(NativePcmImport, TerminalLoopResamplingDoesNotRingAgainstEndOfFileSilence) {
    constexpr std::size_t start = 2000U, repeat = 125U;
    const auto tone = [](double phase) { return 6000.0 + 5000.0 * std::cos(2.0 * std::numbers::pi * phase); };
    std::vector<std::int16_t> frames(start + repeat);
    for (std::size_t i = 0U; i < frames.size(); ++i)
        frames[i] = static_cast<std::int16_t>(std::lround(tone(static_cast<double>(i % repeat) / repeat)));

    const auto finite = axk::import_mono_pcm16(frames, 50000U, 48000U);
    const auto loop = axk::import_mono_pcm16(frames, 50000U, 48000U, start);
    ASSERT_TRUE(finite);
    ASSERT_TRUE(loop);
    ASSERT_EQ(loop->output_frames, 2040U);
    EXPECT_EQ(loop->output_frames, finite->output_frames);
    EXPECT_EQ(loop->dither_algorithm, finite->dither_algorithm);
    EXPECT_EQ(loop->clipped_samples, 0U);
    EXPECT_TRUE(std::ranges::equal(std::span{loop->pcm_channels[0]}.first(1800U),
                                   std::span{finite->pcm_channels[0]}.first(1800U)));
    const auto numeric_sample = [](const auto &pcm, std::size_t frame) {
        const auto lo = std::to_integer<int>(pcm[2U * frame]);
        const auto hi = std::to_integer<int>(pcm[2U * frame + 1U]);
        return lo + (hi >= 128 ? hi - 256 : hi) * 256;
    };
    double finite_error{};
    for (std::size_t i = 1920U; i < loop->output_frames; ++i) {
        const auto expected = tone(static_cast<double>(i % 120U) / 120.0);
        EXPECT_NEAR(numeric_sample(loop->pcm_channels[0], i), expected, 4.0) << i;
        finite_error = std::max(finite_error, std::abs(numeric_sample(finite->pcm_channels[0], i) - expected));
    }
    EXPECT_GT(finite_error, 50.0);
    EXPECT_FALSE(axk::import_mono_pcm16(frames, 50000U, 48000U, frames.size()));

    const auto same_rate_loop = axk::import_mono_pcm16(frames, 48000U, 48000U, start);
    const auto same_rate = axk::import_mono_pcm16(frames, 48000U, 48000U);
    ASSERT_TRUE(same_rate_loop);
    ASSERT_TRUE(same_rate);
    EXPECT_EQ(same_rate_loop->pcm_channels, same_rate->pcm_channels);
}

TEST(NativePcmImport, TerminalLoopContextAgreesWithLongerReferenceAtNativeRates) {
    constexpr std::size_t count = 1171U, start = 1081U;
    std::array<std::int16_t, count> input{};
    for (std::size_t i = 0U; i < input.size(); ++i)
        input[i] = static_cast<std::int16_t>(static_cast<int>(i * 137U % 203U) * 97 - 10130);
    std::vector<std::int16_t> extended(input.begin(), input.end());
    for (std::size_t i = 0U; i < 8192U; ++i)
        extended.push_back(input[start + i % (count - start)]);

    for (const auto &[source, target] : std::array<std::pair<unsigned, unsigned>, 4>{
             {{16667U, 16000U}, {33333U, 32000U}, {50000U, 48000U}, {33310U, 32000U}}}) {
        SCOPED_TRACE(source);
        const auto old = axk::import_mono_pcm16(input, source, target);
        const auto contextual = axk::import_mono_pcm16(input, source, target, start);
        const auto reference = axk::import_mono_pcm16(extended, source, target);
        ASSERT_TRUE(old);
        ASSERT_TRUE(contextual);
        ASSERT_TRUE(reference);
        EXPECT_EQ(contextual->output_frames, old->output_frames);
        EXPECT_TRUE(std::ranges::equal(contextual->pcm_channels[0], std::span{reference->pcm_channels[0]}.first(
                                                                        contextual->pcm_channels[0].size())));
    }
}

TEST(NativePcmImport, ShortTerminalLoopPreservesPitchAndAttackEntry) {
    constexpr std::size_t attack = 1013U, period = 71U;
    constexpr std::uint32_t source_rate = 33333U, target_rate = 32000U;
    const auto tone = [](double phase) {
        return 12000.0 * std::sin(2.0 * std::numbers::pi * phase) + 4000.0 * std::cos(4.0 * std::numbers::pi * phase);
    };
    std::vector<std::int16_t> frames(attack + period);
    for (std::size_t i = 0U; i < attack; ++i)
        frames[i] = static_cast<std::int16_t>(std::lround(0.5 * tone(static_cast<double>(i) / period)));
    for (std::size_t i = 0U; i < period; ++i)
        frames[attack + i] = static_cast<std::int16_t>(std::lround(tone(static_cast<double>(i) / period)));

    const auto baseline = axk::import_mono_pcm16(frames, source_rate, target_rate, attack);
    const auto repaired = axk::import_mono_pcm16_with_loop(frames, source_rate, target_rate, attack);
    ASSERT_TRUE(baseline) << baseline.error().message;
    ASSERT_TRUE(repaired) << repaired.error().message;
    ASSERT_TRUE(repaired->terminal_loop);
    const auto &loop = *repaired->terminal_loop;
    EXPECT_EQ(loop.outcome, axk::TerminalLoopRepairOutcome::repaired);
    EXPECT_EQ(loop.source_period_frames, period);
    EXPECT_EQ(loop.copies, 5U);
    EXPECT_EQ(loop.loop_length_frames, 341U);
    EXPECT_EQ(loop.bridge_frames, 341U);
    EXPECT_EQ(loop.loop_start_frame, 972U + 341U);
    EXPECT_EQ(repaired->audio.output_frames, 972U + 2U * 341U);
    const double residual_cents =
        1200.0 * std::log2(static_cast<double>(loop.copies * period) * target_rate /
                           (static_cast<double>(source_rate) * static_cast<double>(loop.loop_length_frames)));
    EXPECT_LE(std::abs(residual_cents), 1.0);
    // Attack history and the first four frames of the loop entry bridge match baseline bit-for-bit.
    const std::size_t preserved_bytes = (972U + 4U) * sizeof(std::int16_t);
    EXPECT_TRUE(std::ranges::equal(std::span{repaired->audio.pcm_channels[0]}.first(preserved_bytes),
                                   std::span{baseline->pcm_channels[0]}.first(preserved_bytes)));
    // Sustained loop samples match the exact band-limited periodic waveform.
    const auto numeric_sample = [](const auto &pcm, std::size_t frame) {
        const auto lo = std::to_integer<int>(pcm[2U * frame]);
        const auto hi = std::to_integer<int>(pcm[2U * frame + 1U]);
        return lo + (hi >= 128 ? hi - 256 : hi) * 256;
    };
    const double ratio = static_cast<double>(source_rate) / target_rate;
    const double phase = 972.0 * ratio - static_cast<double>(attack);
    const double step = static_cast<double>(loop.copies * period) / static_cast<double>(loop.loop_length_frames);
    for (std::size_t n = 0U; n < loop.loop_length_frames; ++n) {
        const double expected = tone((phase + static_cast<double>(n) * step) / static_cast<double>(period));
        EXPECT_NEAR(
            numeric_sample(repaired->audio.pcm_channels[0], static_cast<std::size_t>(loop.loop_start_frame) + n),
            expected, 1.5)
            << n;
    }
}

TEST(NativePcmImport, ShortTerminalLoopSkipsRepairWhenReconstructionWouldClip) {
    constexpr std::size_t attack = 1013U, period = 71U;
    std::vector<std::int16_t> frames(attack + period, 0);
    for (std::size_t i = 0U; i < period; ++i)
        frames[attack + i] = i < period / 2U ? 32767 : -32768;

    const auto baseline = axk::import_mono_pcm16(frames, 33333U, 32000U, attack);
    const auto repaired = axk::import_mono_pcm16_with_loop(frames, 33333U, 32000U, attack);
    ASSERT_TRUE(baseline) << baseline.error().message;
    ASSERT_TRUE(repaired) << repaired.error().message;
    ASSERT_TRUE(repaired->terminal_loop);
    EXPECT_EQ(repaired->terminal_loop->outcome, axk::TerminalLoopRepairOutcome::skipped_clipping);
    EXPECT_EQ(repaired->audio.output_frames, baseline->output_frames);
    EXPECT_EQ(repaired->audio.pcm_channels, baseline->pcm_channels);
}

TEST(NativePcmImport, ShortTerminalLoopLeavesLongEqualRateAndLowErrorLoopsUntouched) {
    // Equal-rate short loop stays untouched without dither.
    std::vector<std::int16_t> short_wave(1084U, 1000);
    const auto equal_rate = axk::import_mono_pcm16_with_loop(short_wave, 32000U, 32000U, 1013U);
    ASSERT_TRUE(equal_rate);
    ASSERT_TRUE(equal_rate->terminal_loop);
    EXPECT_EQ(equal_rate->terminal_loop->outcome, axk::TerminalLoopRepairOutcome::not_applicable);
    EXPECT_EQ(equal_rate->audio.output_frames, short_wave.size());
    EXPECT_FALSE(equal_rate->audio.quantized);

    // Period > 512 frames is outside the short-loop bound.
    std::vector<std::int16_t> long_wave(1600U, 1000);
    const auto long_base = axk::import_mono_pcm16(long_wave, 33333U, 32000U, 1000U);
    const auto long_loop = axk::import_mono_pcm16_with_loop(long_wave, 33333U, 32000U, 1000U);
    ASSERT_TRUE(long_base);
    ASSERT_TRUE(long_loop);
    ASSERT_TRUE(long_loop->terminal_loop);
    EXPECT_EQ(long_loop->terminal_loop->outcome, axk::TerminalLoopRepairOutcome::not_applicable);
    EXPECT_EQ(long_loop->audio.pcm_channels, long_base->pcm_channels);

    // Exact 125-frame period at 50000 -> 48000 Hz has 0 cents error (< 5 cents threshold).
    std::vector<std::int16_t> exact_wave(2125U, 1000);
    const auto exact_base = axk::import_mono_pcm16(exact_wave, 50000U, 48000U, 2000U);
    const auto exact_loop = axk::import_mono_pcm16_with_loop(exact_wave, 50000U, 48000U, 2000U);
    ASSERT_TRUE(exact_base);
    ASSERT_TRUE(exact_loop);
    ASSERT_TRUE(exact_loop->terminal_loop);
    EXPECT_EQ(exact_loop->terminal_loop->outcome, axk::TerminalLoopRepairOutcome::not_applicable);
    EXPECT_EQ(exact_loop->audio.pcm_channels, exact_base->pcm_channels);

    // Period 13 at 33333 -> 32000 Hz has >= 5 cents error, but no 1..8 copy reaches <= 1 cent.
    std::vector<std::int16_t> unbounded_wave(1013U, 1000);
    const auto unbounded_base = axk::import_mono_pcm16(unbounded_wave, 33333U, 32000U, 1000U);
    const auto unbounded_loop = axk::import_mono_pcm16_with_loop(unbounded_wave, 33333U, 32000U, 1000U);
    ASSERT_TRUE(unbounded_base);
    ASSERT_TRUE(unbounded_loop);
    ASSERT_TRUE(unbounded_loop->terminal_loop);
    EXPECT_EQ(unbounded_loop->terminal_loop->outcome, axk::TerminalLoopRepairOutcome::not_applicable);
    EXPECT_EQ(unbounded_loop->audio.pcm_channels, unbounded_base->pcm_channels);

    // Period 10 at 50000 -> 48000 Hz achieves 0 cents at 5 copies, but baseline_len/2 == 5 is too short for the bridge.
    std::vector<std::int16_t> short_bridge_wave(1010U, 1000);
    const auto short_bridge_base = axk::import_mono_pcm16(short_bridge_wave, 50000U, 48000U, 1000U);
    const auto short_bridge_loop = axk::import_mono_pcm16_with_loop(short_bridge_wave, 50000U, 48000U, 1000U);
    ASSERT_TRUE(short_bridge_base);
    ASSERT_TRUE(short_bridge_loop);
    ASSERT_TRUE(short_bridge_loop->terminal_loop);
    EXPECT_EQ(short_bridge_loop->terminal_loop->outcome, axk::TerminalLoopRepairOutcome::not_applicable);
    EXPECT_EQ(short_bridge_loop->audio.pcm_channels, short_bridge_base->pcm_channels);
}

TEST(NativePcmImport, ShortTerminalLoopHandlesZeroAttackAndUpsampledEvenNyquistBin) {
    const auto numeric_sample = [](const auto &pcm, std::size_t frame) {
        const auto lo = std::to_integer<int>(pcm[2U * frame]);
        const auto hi = std::to_integer<int>(pcm[2U * frame + 1U]);
        return lo + (hi >= 128 ? hi - 256 : hi) * 256;
    };

    // 1. Zero-attack terminal loop (loop_start == 0), period 20 at 33333 -> 32000 Hz (5 copies -> 96 frames).
    constexpr std::size_t period = 20U;
    std::vector<std::int16_t> zero_attack(period);
    for (std::size_t i = 0U; i < period; ++i)
        zero_attack[i] = static_cast<std::int16_t>(
            std::lround(10000.0 * std::sin(2.0 * std::numbers::pi * static_cast<double>(i) / period)));
    const auto za_base = axk::import_mono_pcm16(zero_attack, 33333U, 32000U, 0U);
    const auto za_rep = axk::import_mono_pcm16_with_loop(zero_attack, 33333U, 32000U, 0U);
    ASSERT_TRUE(za_base);
    ASSERT_TRUE(za_rep);
    ASSERT_TRUE(za_rep->terminal_loop);
    EXPECT_EQ(za_rep->terminal_loop->outcome, axk::TerminalLoopRepairOutcome::repaired);
    EXPECT_EQ(za_rep->terminal_loop->copies, 5U);
    EXPECT_EQ(za_rep->terminal_loop->loop_start_frame, 96U);
    EXPECT_EQ(za_rep->terminal_loop->loop_length_frames, 96U);
    EXPECT_EQ(za_rep->audio.output_frames, 192U);
    EXPECT_TRUE(std::ranges::equal(std::span{za_rep->audio.pcm_channels[0]}.first(4U * sizeof(std::int16_t)),
                                   std::span{za_base->pcm_channels[0]}.first(4U * sizeof(std::int16_t))));

    // 2. Upsampling (30000 -> 32000 Hz) with even period 20 exercises the Nyquist bin (k == period/2, weight 1.0).
    constexpr std::size_t attack = 1000U;
    std::vector<std::int16_t> up_frames(attack + period);
    for (std::size_t i = 0U; i < attack + period; ++i) {
        const double nyquist = (i % 2U == 0U) ? 4000.0 : -4000.0;
        const double value =
            6000.0 * std::sin(2.0 * std::numbers::pi * static_cast<double>(i % period) / period) + nyquist;
        up_frames[i] = static_cast<std::int16_t>(std::lround(value));
    }
    const auto up_rep = axk::import_mono_pcm16_with_loop(up_frames, 30000U, 32000U, attack);
    ASSERT_TRUE(up_rep) << up_rep.error().message;
    ASSERT_TRUE(up_rep->terminal_loop);
    EXPECT_EQ(up_rep->terminal_loop->outcome, axk::TerminalLoopRepairOutcome::repaired);
    EXPECT_EQ(up_rep->terminal_loop->copies, 3U);
    EXPECT_EQ(up_rep->terminal_loop->loop_length_frames, 64U);
    const std::uint64_t out_start = (attack * 32000ULL + 15000ULL) / 30000ULL;
    EXPECT_EQ(up_rep->terminal_loop->loop_start_frame, out_start + 64U);
    const double phase = static_cast<double>(out_start) * (30000.0 / 32000.0) - static_cast<double>(attack);
    const double step = 60.0 / 64.0;
    for (std::size_t n = 0U; n < 64U; ++n) {
        const double pos = phase + static_cast<double>(n) * step;
        const double expected =
            6000.0 * std::sin(2.0 * std::numbers::pi * pos / period) + 4000.0 * std::cos(std::numbers::pi * pos);
        EXPECT_NEAR(numeric_sample(up_rep->audio.pcm_channels[0],
                                   static_cast<std::size_t>(up_rep->terminal_loop->loop_start_frame) + n),
                    expected, 1.5)
            << n;
    }
}

namespace {

std::uint64_t pcm_hash(std::span<const std::int16_t> samples) {
    constexpr std::uint64_t offset_basis = 14'695'981'039'346'656'037ULL;
    constexpr std::uint64_t prime = 1'099'511'628'211ULL;
    std::uint64_t hash = offset_basis;
    for (const auto sample : samples) {
        const auto value = static_cast<std::uint16_t>(sample);
        hash = (hash ^ (value & 0xffU)) * prime;
        hash = (hash ^ (value >> 8U)) * prime;
    }
    return hash;
}

std::vector<double> deterministic_signal(std::size_t frames, std::size_t channels) {
    std::vector<double> result(frames * channels);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        for (std::size_t channel = 0; channel < channels; ++channel) {
            const auto numerator = static_cast<std::int32_t>((frame * 37U + channel * 11U) % 257U) - 128;
            result[frame * channels + channel] = static_cast<double>(numerator) / 160.0;
        }
    }
    return result;
}

bool write_sndfile(const std::filesystem::path &path, int format, std::uint32_t sample_rate, std::size_t channels,
                   std::span<const double> samples) {
    SF_INFO info{};
    info.channels = static_cast<int>(channels);
    info.samplerate = static_cast<int>(sample_rate);
    info.format = format;
    auto *file = sf_open(path.string().c_str(), SFM_WRITE, &info);
    if (file == nullptr)
        return false;
    const auto frames = static_cast<sf_count_t>(samples.size() / channels);
    const auto written = sf_writef_double(file, samples.data(), frames);
    return sf_close(file) == 0 && written == frames;
}

bool write_pcm_u8_wav(const std::filesystem::path &path, std::uint32_t sample_rate,
                      std::span<const std::uint8_t> samples) {
    const auto write_u16 = [](std::ostream &stream, std::uint16_t value) {
        const std::array bytes{static_cast<char>(value & 0xffU), static_cast<char>((value >> 8U) & 0xffU)};
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    };
    const auto write_u32 = [](std::ostream &stream, std::uint32_t value) {
        const std::array bytes{static_cast<char>(value & 0xffU), static_cast<char>((value >> 8U) & 0xffU),
                               static_cast<char>((value >> 16U) & 0xffU), static_cast<char>((value >> 24U) & 0xffU)};
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    };
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    if (!output)
        return false;
    output.write("RIFF", 4);
    write_u32(output, 36U + static_cast<std::uint32_t>(samples.size()));
    output.write("WAVEfmt ", 8);
    write_u32(output, 16U);
    write_u16(output, 1U);
    write_u16(output, 1U);
    write_u32(output, sample_rate);
    write_u32(output, sample_rate);
    write_u16(output, 1U);
    write_u16(output, 8U);
    output.write("data", 4);
    write_u32(output, static_cast<std::uint32_t>(samples.size()));
    output.write(reinterpret_cast<const char *>(samples.data()), static_cast<std::streamsize>(samples.size()));
    return output.good();
}

bool write_pcm_s8_aiff(const std::filesystem::path &path, std::span<const std::uint8_t> samples) {
    const auto write_u16 = [](std::ostream &stream, std::uint16_t value) {
        const std::array bytes{static_cast<char>((value >> 8U) & 0xffU), static_cast<char>(value & 0xffU)};
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    };
    const auto write_u32 = [](std::ostream &stream, std::uint32_t value) {
        const std::array bytes{static_cast<char>((value >> 24U) & 0xffU), static_cast<char>((value >> 16U) & 0xffU),
                               static_cast<char>((value >> 8U) & 0xffU), static_cast<char>(value & 0xffU)};
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    };
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    if (!output)
        return false;
    const auto padded_size = samples.size() + (samples.size() % 2U);
    output.write("FORM", 4);
    write_u32(output, static_cast<std::uint32_t>(4U + 8U + 18U + 8U + 8U + padded_size));
    output.write("AIFFCOMM", 8);
    write_u32(output, 18U);
    write_u16(output, 1U);
    write_u32(output, static_cast<std::uint32_t>(samples.size()));
    write_u16(output, 8U);
    constexpr std::array<char, 10> sample_rate_44100{static_cast<char>(0x40),
                                                     static_cast<char>(0x0e),
                                                     static_cast<char>(0xac),
                                                     static_cast<char>(0x44),
                                                     0,
                                                     0,
                                                     0,
                                                     0,
                                                     0,
                                                     0};
    output.write(sample_rate_44100.data(), static_cast<std::streamsize>(sample_rate_44100.size()));
    output.write("SSND", 4);
    write_u32(output, static_cast<std::uint32_t>(8U + samples.size()));
    write_u32(output, 0U);
    write_u32(output, 0U);
    output.write(reinterpret_cast<const char *>(samples.data()), static_cast<std::streamsize>(samples.size()));
    if (padded_size != samples.size())
        output.put(0);
    return output.good();
}

void append_u32(std::vector<std::byte> &bytes, std::uint32_t value, bool big_endian = false) {
    for (std::size_t index = 0; index < 4U; ++index) {
        const auto shift = big_endian ? (3U - index) * 8U : index * 8U;
        bytes.push_back(static_cast<std::byte>((value >> shift) & 0xffU));
    }
}

void append_fourcc(std::vector<std::byte> &bytes, std::string_view value) {
    ASSERT_EQ(value.size(), 4U);
    for (const auto character : value)
        bytes.push_back(static_cast<std::byte>(character));
}

void append_chunk(std::vector<std::byte> &bytes, std::string_view id, std::span<const std::byte> payload,
                  bool big_endian = false) {
    append_fourcc(bytes, id);
    append_u32(bytes, static_cast<std::uint32_t>(payload.size()), big_endian);
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    if (payload.size() % 2U != 0U)
        bytes.push_back(std::byte{});
}

std::vector<std::byte> sampler_wav(std::uint32_t unity_note, std::uint32_t pitch_fraction,
                                   std::span<const std::array<std::uint32_t, 4>> loops,
                                   std::optional<std::array<std::int8_t, 7>> instrument = {}, bool big_endian = false,
                                   std::span<const std::byte> sampler_data = {}) {
    std::vector<std::byte> smpl(28U);
    append_u32(smpl, static_cast<std::uint32_t>(loops.size()), big_endian);
    append_u32(smpl, static_cast<std::uint32_t>(sampler_data.size()), big_endian);
    const auto overwrite = [&](std::size_t offset, std::uint32_t value) {
        for (std::size_t index = 0; index < 4U; ++index) {
            const auto shift = big_endian ? (3U - index) * 8U : index * 8U;
            smpl[offset + index] = static_cast<std::byte>((value >> shift) & 0xffU);
        }
    };
    overwrite(12U, unity_note);
    overwrite(16U, pitch_fraction);
    for (std::size_t index = 0; index < loops.size(); ++index) {
        append_u32(smpl, static_cast<std::uint32_t>(index + 1U), big_endian);
        append_u32(smpl, loops[index][0], big_endian);
        append_u32(smpl, loops[index][1], big_endian);
        append_u32(smpl, loops[index][2], big_endian);
        append_u32(smpl, 0U, big_endian);
        append_u32(smpl, loops[index][3], big_endian);
    }
    smpl.insert(smpl.end(), sampler_data.begin(), sampler_data.end());

    std::vector<std::byte> bytes;
    append_fourcc(bytes, big_endian ? "RIFX" : "RIFF");
    append_u32(bytes, 0U, big_endian);
    append_fourcc(bytes, "WAVE");
    append_chunk(bytes, "smpl", smpl, big_endian);
    if (instrument) {
        std::vector<std::byte> inst;
        inst.reserve(instrument->size());
        for (const auto value : *instrument)
            inst.push_back(static_cast<std::byte>(static_cast<std::uint8_t>(value)));
        append_chunk(bytes, "inst", inst, big_endian);
    }
    const auto riff_size = static_cast<std::uint32_t>(bytes.size() - 8U);
    for (std::size_t index = 0; index < 4U; ++index) {
        const auto shift = big_endian ? (3U - index) * 8U : index * 8U;
        bytes[4U + index] = static_cast<std::byte>((riff_size >> shift) & 0xffU);
    }
    return bytes;
}

} // namespace

TEST(WavSamplerMetadata, MapsInfiniteForwardSmplLoopAndPitchToResampledAseriesSettings) {
    constexpr std::array<std::array<std::uint32_t, 4>, 1> loops{{{0U, 4U, 83U, 0U}}};
    axk::MemoryReader reader{sampler_wav(64U, 0x40000000U, loops)};

    const auto metadata = detail::inspect_wav_sampler_metadata(reader, 92U, 10'512U, 44'100U);
    ASSERT_TRUE(metadata) << metadata.error().message;
    EXPECT_EQ(metadata->settings.root_key, 64U);
    EXPECT_EQ(metadata->settings.fine_tune_cents, 25);
    EXPECT_EQ(metadata->settings.pitch_source, "WAV_SMPL");
    EXPECT_EQ(metadata->settings.loop_mode, axk::AudioSamplerLoopMode::forward_loop);
    EXPECT_EQ(metadata->settings.loop_start_frame, 17U);
    EXPECT_EQ(metadata->settings.loop_length_frames, 335U);
    EXPECT_EQ(metadata->settings.loop_source, "WAV_SMPL");
    EXPECT_TRUE(metadata->issues.empty());
}

TEST(WavSamplerMetadata, NormalizesFiniteForwardSmplLoopToAseriesForwardPlayback) {
    constexpr std::array<std::array<std::uint32_t, 4>, 1> loops{{{0U, 0U, 599U, 1U}}};
    axk::MemoryReader reader{sampler_wav(60U, 0U, loops)};

    const auto metadata = detail::inspect_wav_sampler_metadata(reader, 600U, 44'100U, 44'100U);
    ASSERT_TRUE(metadata) << metadata.error().message;
    EXPECT_EQ(metadata->settings.loop_mode, axk::AudioSamplerLoopMode::forward_loop);
    EXPECT_EQ(metadata->settings.loop_start_frame, 0U);
    EXPECT_EQ(metadata->settings.loop_length_frames, 600U);
    EXPECT_EQ(metadata->settings.loop_source, "WAV_SMPL");
    ASSERT_EQ(metadata->issues.size(), 1U);
    EXPECT_EQ(metadata->issues.front().code, "wav_sampler_loop_repeat_count_normalized");
    EXPECT_FALSE(metadata->issues.front().fatal);
}

TEST(WavSamplerMetadata, UsesInstPitchAndRangesWhenSmplPitchIsUnavailable) {
    constexpr std::array<std::array<std::uint32_t, 4>, 0> loops{};
    constexpr std::array<std::int8_t, 7> instrument{57, -12, 3, 24, 96, 10, 110};
    axk::MemoryReader reader{sampler_wav(200U, 0U, loops, instrument, true)};

    const auto metadata = detail::inspect_wav_sampler_metadata(reader, 100U, 44'100U, 44'100U);
    ASSERT_TRUE(metadata) << metadata.error().message;
    EXPECT_EQ(metadata->settings.root_key, 57U);
    EXPECT_EQ(metadata->settings.fine_tune_cents, -12);
    EXPECT_EQ(metadata->settings.key_low, 24U);
    EXPECT_EQ(metadata->settings.key_high, 96U);
    EXPECT_EQ(metadata->settings.velocity_low, 10U);
    EXPECT_EQ(metadata->settings.velocity_high, 110U);
    EXPECT_EQ(metadata->settings.pitch_source, "WAV_INST");
    EXPECT_EQ(metadata->settings.range_source, "WAV_INST");
    EXPECT_EQ(metadata->settings.loop_mode, axk::AudioSamplerLoopMode::forward_one_shot);
}

TEST(WavSamplerMetadata, KeepsSmplPitchWhenInstDisagreesAndReportsTheConflict) {
    constexpr std::array<std::array<std::uint32_t, 4>, 0> loops{};
    constexpr std::array<std::int8_t, 7> instrument{57, -12, 0, 0, 127, 0, 127};
    axk::MemoryReader reader{sampler_wav(64U, 0U, loops, instrument)};

    const auto metadata = detail::inspect_wav_sampler_metadata(reader, 100U, 44'100U, 44'100U);
    ASSERT_TRUE(metadata) << metadata.error().message;
    EXPECT_EQ(metadata->settings.root_key, 64U);
    EXPECT_EQ(metadata->settings.fine_tune_cents, 0);
    EXPECT_EQ(metadata->settings.pitch_source, "WAV_SMPL");
    ASSERT_EQ(metadata->issues.size(), 1U);
    EXPECT_EQ(metadata->issues.front().code, "wav_sampler_pitch_conflict");
    EXPECT_FALSE(metadata->issues.front().fatal);
}

TEST(WavSamplerMetadata, RejectsUnsupportedLoopSemanticsWithoutApproximatingThem) {
    constexpr std::array<std::array<std::uint32_t, 4>, 2> loops{{{1U, 4U, 83U, 0U}, {0U, 8U, 40U, 2U}}};
    axk::MemoryReader reader{sampler_wav(60U, 0U, loops)};

    const auto metadata = detail::inspect_wav_sampler_metadata(reader, 92U, 10'512U, 44'100U);
    ASSERT_TRUE(metadata) << metadata.error().message;
    EXPECT_EQ(metadata->settings.loop_mode, axk::AudioSamplerLoopMode::forward_one_shot);
    EXPECT_EQ(metadata->settings.loop_start_frame, 0U);
    EXPECT_EQ(metadata->settings.loop_length_frames, 0U);
    EXPECT_EQ(metadata->settings.loop_source, "DEFAULT");
    ASSERT_EQ(metadata->issues.size(), 1U);
    EXPECT_EQ(metadata->issues.front().code, "wav_sampler_multiple_loops_unsupported");
    EXPECT_FALSE(metadata->issues.front().fatal);
}

TEST(WavSamplerMetadata, DistinguishesUnsupportedStandardAndNonstandardLoopTypes) {
    constexpr std::array cases{std::pair{1U, std::string_view{"wav_sampler_alternating_loop_unsupported"}},
                               std::pair{2U, std::string_view{"wav_sampler_backward_loop_unsupported"}},
                               std::pair{32U, std::string_view{"wav_sampler_loop_type_unsupported"}}};
    for (const auto &[type, code] : cases) {
        const std::array<std::array<std::uint32_t, 4>, 1> loops{{{type, 4U, 83U, 0U}}};
        axk::MemoryReader reader{sampler_wav(60U, 0U, loops)};
        const auto metadata = detail::inspect_wav_sampler_metadata(reader, 92U, 10'512U, 44'100U);
        ASSERT_TRUE(metadata) << metadata.error().message;
        EXPECT_EQ(metadata->settings.loop_mode, axk::AudioSamplerLoopMode::forward_one_shot);
        ASSERT_EQ(metadata->issues.size(), 1U);
        EXPECT_EQ(metadata->issues.front().code, code);
    }
}

TEST(WavSamplerMetadata, ReportsSamplerSpecificDataWithoutDiscardingUsableMetadata) {
    constexpr std::array<std::array<std::uint32_t, 4>, 0> loops{};
    constexpr std::array sampler_data{std::byte{0xaaU}, std::byte{0xbbU}};
    axk::MemoryReader reader{sampler_wav(60U, 0U, loops, {}, false, sampler_data)};
    const auto metadata = detail::inspect_wav_sampler_metadata(reader, 92U, 44'100U, 44'100U);
    ASSERT_TRUE(metadata) << metadata.error().message;
    EXPECT_EQ(metadata->settings.root_key, 60U);
    ASSERT_EQ(metadata->issues.size(), 1U);
    EXPECT_EQ(metadata->issues.front().code, "wav_sampler_specific_data_ignored");
}

TEST(Pcm16Quantizer, UsesStableAxkTpdfPcg32V1Sequence) {
    const std::array<double, 32> silence{};
    const auto quantized = detail::quantize_pcm16(silence, true);
    ASSERT_TRUE(quantized);
    EXPECT_EQ(quantized->samples, (std::vector<std::int16_t>{0, -1, 0, 0, 0,  0, 0, 1, 0, 0, 0, 0,  0, 0,  1,  -1,
                                                             0, 0,  1, 0, -1, 0, 0, 0, 0, 0, 0, -1, 0, -1, -1, -1}));
    EXPECT_EQ(detail::dither_algorithm, "axk-tpdf-pcg32-v1");
}

TEST(Pcm16Quantizer, RoundsClipsAndRejectsNonFiniteInput) {
    const std::array input{0.0, 0.5 / 32'768.0, -0.5 / 32'768.0, 1.25, -1.25};
    const auto quantized = detail::quantize_pcm16(input, false);
    ASSERT_TRUE(quantized);
    EXPECT_EQ(quantized->samples, (std::vector<std::int16_t>{0, 1, 0, 32'767, -32'768}));
    EXPECT_EQ(quantized->clipped_samples, 2U);

    const std::array invalid{0.0, std::numeric_limits<double>::infinity()};
    EXPECT_FALSE(detail::quantize_pcm16(invalid, false));
}

TEST(Pcm16Quantizer, FullScaleEndpointsAreQuantizationNotOverload) {
    const std::array input{-1.0, 1.0, 8'388'607.0 / 8'388'608.0, 32'767.25 / 32'768.0, -1.25, 1.25};
    for (const bool dither : {false, true}) {
        const auto quantized = detail::quantize_pcm16(input, dither);
        ASSERT_TRUE(quantized);
        EXPECT_EQ(quantized->clipped_samples, 2U);
        EXPECT_EQ(quantized->samples.front(), -32'768);
        EXPECT_EQ(quantized->samples[1], 32'767);
        EXPECT_EQ(quantized->samples[2], 32'767);
        EXPECT_EQ(quantized->samples[4], -32'768);
        EXPECT_EQ(quantized->samples[5], 32'767);
    }
}

TEST(Pcm16Quantizer, IsRepeatableAndKeepsTpdfWithinOneQuantizationStep) {
    const std::array<double, 4096> silence{};
    const auto first = detail::quantize_pcm16(silence, true);
    const auto second = detail::quantize_pcm16(silence, true);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    EXPECT_EQ(first->samples, second->samples);
    EXPECT_TRUE(std::ranges::all_of(first->samples, [](std::int16_t value) { return value >= -1 && value <= 1; }));
    EXPECT_EQ(first->clipped_samples, 0U);
}

TEST(AudioChannels, SplitsInterleavedPcm16IntoLittleEndianMonoStreams) {
    const std::array<std::int16_t, 4> stereo{0x1234, -2, -32'768, 32'767};
    const auto channels = detail::split_pcm16(stereo, 2U);
    ASSERT_EQ(channels.size(), 2U);
    EXPECT_EQ(channels[0],
              (std::vector<std::byte>{std::byte{0x34}, std::byte{0x12}, std::byte{0x00}, std::byte{0x80}}));
    EXPECT_EQ(channels[1],
              (std::vector<std::byte>{std::byte{0xfe}, std::byte{0xff}, std::byte{0xff}, std::byte{0x7f}}));
}

TEST(AudioResampler, ConvertsCompleteFramesAndRejectsPartialFrames) {
    constexpr std::size_t input_frames = 480U;
    std::vector<double> stereo(input_frames * 2U);
    for (std::size_t frame = 0; frame < input_frames; ++frame) {
        stereo[frame * 2U] = std::sin(static_cast<double>(frame) * 0.1);
        stereo[frame * 2U + 1U] = std::cos(static_cast<double>(frame) * 0.1);
    }
    const auto converted = axk::audio::resample_vhq(stereo, 2U, 48'000U, 44'100U);
    ASSERT_TRUE(converted);
    EXPECT_EQ(converted->size() % 2U, 0U);
    EXPECT_NEAR(static_cast<double>(converted->size() / 2U), 441.0, 1.0);

    EXPECT_FALSE(axk::audio::resample_vhq(std::span{stereo}.first(3U), 2U, 48'000U, 44'100U));
}

TEST(AudioResampler, CoversIntegerNonIntegerShortAndLongRatiosDeterministically) {
    struct Case {
        std::size_t frames;
        std::size_t channels;
        std::uint32_t source_rate;
        std::uint32_t output_rate;
        std::uint64_t expected_hash;
    };
    constexpr std::array cases{
        Case{960U, 1U, 96'000U, 44'100U, 11'324'634'534'566'153'592ULL},
        Case{480U, 2U, 48'000U, 22'050U, 168'989'938'245'749'797ULL},
        Case{17U, 1U, 44'100U, 32'000U, 17'998'663'411'573'447'457ULL},
        Case{4096U, 2U, 44'100U, 24'000U, 1'900'267'954'302'172'028ULL},
    };
    for (const auto &item : cases) {
        const auto input = deterministic_signal(item.frames, item.channels);
        const auto first = axk::audio::resample_vhq(input, item.channels, item.source_rate, item.output_rate);
        const auto second = axk::audio::resample_vhq(input, item.channels, item.source_rate, item.output_rate);
        ASSERT_TRUE(first);
        ASSERT_TRUE(second);
        EXPECT_EQ(*first, *second);
        const auto expected_frames =
            static_cast<double>(item.frames) * item.output_rate / static_cast<double>(item.source_rate);
        EXPECT_NEAR(static_cast<double>(first->size() / item.channels), expected_frames, 1.0);
        const auto quantized = detail::quantize_pcm16(*first, true);
        ASSERT_TRUE(quantized);
        EXPECT_EQ(pcm_hash(quantized->samples), item.expected_hash)
            << item.frames << " frames, " << item.channels << " channels, " << item.source_rate << " -> "
            << item.output_rate;
    }
}

TEST(AudioImportLimits, ProjectsConvertedPcm16PerPhysicalChannelAtExactBoundaries) {
    const auto exact =
        detail::project_sampler_audio_size(axk::maximum_wave_data_frames_per_channel, 2U, 44'100U, 44'100U);
    ASSERT_TRUE(exact) << exact.error().message;
    EXPECT_EQ(exact->output_frames, axk::maximum_wave_data_frames_per_channel);
    EXPECT_EQ(exact->bytes_per_channel, axk::maximum_wave_data_pcm16_bytes_per_channel);
    EXPECT_EQ(exact->total_bytes, 2U * axk::maximum_wave_data_pcm16_bytes_per_channel);
    EXPECT_TRUE(exact->valid);

    const auto over =
        detail::project_sampler_audio_size(axk::maximum_wave_data_frames_per_channel + 1U, 1U, 44'100U, 44'100U);
    ASSERT_TRUE(over) << over.error().message;
    EXPECT_EQ(over->output_frames, axk::maximum_wave_data_frames_per_channel + 1U);
    EXPECT_EQ(over->bytes_per_channel, axk::maximum_wave_data_pcm16_bytes_per_channel + 2U);
    EXPECT_FALSE(over->valid);

    const auto resampled =
        detail::project_sampler_audio_size(axk::maximum_wave_data_frames_per_channel / 2U + 1U, 1U, 22'050U, 44'100U);
    ASSERT_TRUE(resampled) << resampled.error().message;
    EXPECT_EQ(resampled->output_frames, axk::maximum_wave_data_frames_per_channel + 2U);
    EXPECT_FALSE(resampled->valid);
}

TEST(AudioImportPolicy, PublishesTheSingleAuthoritativeRateAndWidthPolicy) {
    EXPECT_EQ(axk::supported_sampler_sample_rates,
              (std::array<std::uint32_t, 12>{4'000U, 5'512U, 6'000U, 8'000U, 11'025U, 12'000U, 16'000U, 22'050U,
                                             24'000U, 32'000U, 44'100U, 48'000U}));
    EXPECT_EQ(axk::default_sampler_sample_rate, 44'100U);
    EXPECT_EQ(axk::sampler_output_sample_width_bits, 16U);
    EXPECT_EQ(axk::supported_sampler_output_sample_widths_bits, (std::array<std::uint8_t, 1>{16U}));
    EXPECT_EQ(axk::sampler_sample_width_policy, "PRESERVE_PCM16_EXPAND_PCM8");
}

TEST(AudioImport, PreservesPcm16AtEverySupportedSamplerRate) {
    const std::vector<std::byte> pcm{std::byte{0x00}, std::byte{0x80}, std::byte{0x34},
                                     std::byte{0x12}, std::byte{0xff}, std::byte{0x7f}};
    for (const auto rate : axk::supported_sampler_sample_rates) {
        const auto path =
            std::filesystem::temp_directory_path() / ("axklib-audio-import-" + std::to_string(rate) + ".wav");
        std::error_code error;
        std::filesystem::remove(path, error);
        axk::Waveform waveform;
        waveform.format = {1U, 2U, rate};
        waveform.frame_count = 3U;
        waveform.pcm = pcm;
        ASSERT_TRUE(axk::write_wav_atomic(path, waveform));
        axk::AudioImportOptions options;
        options.expected_channels = 1U;
        const auto imported = axk::import_sampler_audio(path, options);
        ASSERT_TRUE(imported) << rate;
        EXPECT_EQ(imported->output_sample_rate, rate);
        EXPECT_FALSE(imported->resampled);
        EXPECT_FALSE(imported->quantized);
        EXPECT_EQ(imported->source_sample_width_bits, 16U);
        EXPECT_EQ(imported->output_sample_width_bits, 16U);
        EXPECT_FALSE(imported->sample_width_converted);
        EXPECT_TRUE(imported->dither_algorithm.empty());
        ASSERT_EQ(imported->pcm_channels.size(), 1U);
        EXPECT_EQ(imported->pcm_channels.front(), pcm);
        std::filesystem::remove(path, error);
    }
}

TEST(AudioImport, ExpandsNativePcm8ToPcm16ExactlyWithoutDither) {
    const auto path = std::filesystem::temp_directory_path() / "axklib-audio-import-pcm-u8.wav";
    std::error_code error;
    std::filesystem::remove(path, error);
    constexpr std::array<std::uint8_t, 7> source{0U, 1U, 127U, 128U, 129U, 254U, 255U};
    ASSERT_TRUE(write_pcm_u8_wav(path, 44'100U, source));

    const auto inspected = axk::inspect_sampler_audio(path);
    ASSERT_TRUE(inspected) << inspected.error().message;
    EXPECT_EQ(inspected->source_sample_width_bits, 8U);
    EXPECT_EQ(inspected->output_sample_width_bits, 16U);
    EXPECT_TRUE(inspected->sample_width_converted);
    EXPECT_FALSE(inspected->quantized);
    EXPECT_TRUE(inspected->dither_algorithm.empty());

    axk::AudioImportOptions options;
    options.expected_channels = 1U;
    const auto imported = axk::import_sampler_audio(path, options);
    ASSERT_TRUE(imported) << imported.error().message;
    const auto retained = axk::FileReader::open(path);
    ASSERT_TRUE(retained) << retained.error().message;
    const auto retained_inspection = axk::inspect_sampler_audio(**retained);
    ASSERT_TRUE(retained_inspection) << retained_inspection.error().message;
    EXPECT_EQ(retained_inspection->source_sample_width_bits, inspected->source_sample_width_bits);
    const auto retained_import = axk::import_sampler_audio(**retained, options);
    ASSERT_TRUE(retained_import) << retained_import.error().message;
    EXPECT_EQ(retained_import->pcm_channels, imported->pcm_channels);
    EXPECT_EQ(imported->source_sample_width_bits, 8U);
    EXPECT_EQ(imported->output_sample_width_bits, 16U);
    EXPECT_TRUE(imported->sample_width_converted);
    EXPECT_FALSE(imported->quantized);
    EXPECT_TRUE(imported->dither_algorithm.empty());
    ASSERT_EQ(imported->pcm_channels.size(), 1U);
    EXPECT_EQ(
        imported->pcm_channels.front(),
        (std::vector<std::byte>{std::byte{0x00}, std::byte{0x80}, std::byte{0x00}, std::byte{0x81}, std::byte{0x00},
                                std::byte{0xff}, std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01},
                                std::byte{0x00}, std::byte{0x7e}, std::byte{0x00}, std::byte{0x7f}}));
    std::filesystem::remove(path, error);
}

TEST(AudioImport, ExpandsSignedPcm8AiffToPcm16ExactlyWithoutDither) {
    const auto path = std::filesystem::temp_directory_path() / "axklib-audio-import-pcm-s8.aiff";
    std::error_code error;
    std::filesystem::remove(path, error);
    constexpr std::array<std::uint8_t, 6> source{0x80U, 0xffU, 0x00U, 0x01U, 0x7eU, 0x7fU};
    ASSERT_TRUE(write_pcm_s8_aiff(path, source));

    axk::AudioImportOptions options;
    options.expected_channels = 1U;
    const auto imported = axk::import_sampler_audio(path, options);
    ASSERT_TRUE(imported) << imported.error().message;
    EXPECT_EQ(imported->source_format, "AIFF");
    EXPECT_EQ(imported->source_subtype, "PCM_S8");
    EXPECT_EQ(imported->source_sample_width_bits, 8U);
    EXPECT_EQ(imported->output_sample_width_bits, 16U);
    EXPECT_TRUE(imported->sample_width_converted);
    EXPECT_FALSE(imported->quantized);
    EXPECT_TRUE(imported->dither_algorithm.empty());
    ASSERT_EQ(imported->pcm_channels.size(), 1U);
    EXPECT_EQ(imported->pcm_channels.front(),
              (std::vector<std::byte>{std::byte{0x00}, std::byte{0x80}, std::byte{0x00}, std::byte{0xff},
                                      std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01},
                                      std::byte{0x00}, std::byte{0x7e}, std::byte{0x00}, std::byte{0x7f}}));
    std::filesystem::remove(path, error);
}

TEST(AudioImport, DecodesPcm24AiffFlacAndFloatWaveWithStablePolicyMetadata) {
    struct Case {
        std::string_view extension;
        int format;
        std::string_view expected_format;
        std::string_view expected_subtype;
        std::uint32_t sample_rate;
        bool resampled;
    };
    constexpr std::array cases{
        Case{"aiff", SF_FORMAT_AIFF | SF_FORMAT_PCM_24, "AIFF", "PCM_24", 44'100U, false},
        Case{"flac", SF_FORMAT_FLAC | SF_FORMAT_PCM_24, "FLAC", "PCM_24", 44'100U, false},
        Case{"wav", SF_FORMAT_WAV | SF_FORMAT_FLOAT, "WAV", "FLOAT", 96'000U, true},
    };
    const auto samples = deterministic_signal(257U, 2U);
    for (const auto &item : cases) {
        const auto path =
            std::filesystem::temp_directory_path() / ("axklib-audio-import-converted." + std::string{item.extension});
        std::error_code error;
        std::filesystem::remove(path, error);
        ASSERT_TRUE(write_sndfile(path, item.format, item.sample_rate, 2U, samples));
        axk::AudioImportOptions options;
        options.expected_channels = 2U;
        const auto first = axk::import_sampler_audio(path, options);
        const auto second = axk::import_sampler_audio(path, options);
        ASSERT_TRUE(first) << item.extension;
        ASSERT_TRUE(second) << item.extension;
        EXPECT_EQ(first->source_format, item.expected_format);
        EXPECT_EQ(first->source_subtype, item.expected_subtype);
        EXPECT_EQ(first->resampled, item.resampled);
        EXPECT_TRUE(first->quantized);
        EXPECT_GT(first->source_sample_width_bits, first->output_sample_width_bits);
        EXPECT_TRUE(first->sample_width_converted);
        EXPECT_EQ(first->dither_algorithm, detail::dither_algorithm);
        EXPECT_EQ(first->pcm_channels, second->pcm_channels);
        ASSERT_EQ(first->pcm_channels.size(), 2U);
        EXPECT_EQ(first->pcm_channels[0].size(), first->pcm_channels[1].size());
        std::filesystem::remove(path, error);
    }
}

TEST(AudioImport, InspectsMonoAndStereoWithoutDecodingPcm) {
    const auto mono_path = std::filesystem::temp_directory_path() / "axklib-audio-inspect-mono.wav";
    const auto stereo_path = std::filesystem::temp_directory_path() / "axklib-audio-inspect-stereo.flac";
    std::error_code error;
    std::filesystem::remove(mono_path, error);
    std::filesystem::remove(stereo_path, error);

    ASSERT_TRUE(
        write_sndfile(mono_path, SF_FORMAT_WAV | SF_FORMAT_PCM_16, 44'100U, 1U, deterministic_signal(441U, 1U)));
    ASSERT_TRUE(
        write_sndfile(stereo_path, SF_FORMAT_FLAC | SF_FORMAT_PCM_24, 96'000U, 2U, deterministic_signal(960U, 2U)));

    const auto mono = axk::inspect_sampler_audio(mono_path);
    ASSERT_TRUE(mono) << mono.error().message;
    EXPECT_EQ(mono->source_format, "WAV");
    EXPECT_EQ(mono->source_subtype, "PCM_16");
    EXPECT_EQ(mono->channels, 1U);
    EXPECT_EQ(mono->frame_count, 441U);
    EXPECT_EQ(mono->source_sample_rate, 44'100U);
    EXPECT_EQ(mono->output_sample_rate, 44'100U);
    EXPECT_FALSE(mono->resampled);
    EXPECT_FALSE(mono->quantized);
    EXPECT_EQ(mono->source_sample_width_bits, 16U);
    EXPECT_EQ(mono->output_sample_width_bits, 16U);
    EXPECT_FALSE(mono->sample_width_converted);
    EXPECT_TRUE(mono->dither_algorithm.empty());
    EXPECT_EQ(mono->projected_output_frame_count, 441U);
    EXPECT_EQ(mono->projected_output_bytes_per_channel, 882U);
    EXPECT_EQ(mono->projected_output_bytes_total, 882U);
    EXPECT_EQ(mono->maximum_output_bytes_per_channel, axk::maximum_wave_data_pcm16_bytes_per_channel);
    EXPECT_TRUE(mono->valid);
    EXPECT_TRUE(mono->issues.empty());

    const auto stereo = axk::inspect_sampler_audio(stereo_path);
    ASSERT_TRUE(stereo) << stereo.error().message;
    EXPECT_EQ(stereo->source_format, "FLAC");
    EXPECT_EQ(stereo->source_subtype, "PCM_24");
    EXPECT_EQ(stereo->channels, 2U);
    EXPECT_EQ(stereo->frame_count, 960U);
    EXPECT_EQ(stereo->source_sample_rate, 96'000U);
    EXPECT_EQ(stereo->output_sample_rate, 44'100U);
    EXPECT_TRUE(stereo->resampled);
    EXPECT_TRUE(stereo->quantized);
    EXPECT_EQ(stereo->source_sample_width_bits, 24U);
    EXPECT_EQ(stereo->output_sample_width_bits, 16U);
    EXPECT_TRUE(stereo->sample_width_converted);
    EXPECT_EQ(stereo->dither_algorithm, detail::dither_algorithm);
    EXPECT_EQ(stereo->projected_output_frame_count, 441U);
    EXPECT_EQ(stereo->projected_output_bytes_per_channel, 882U);
    EXPECT_EQ(stereo->projected_output_bytes_total, 1'764U);
    EXPECT_TRUE(stereo->valid);
    EXPECT_TRUE(stereo->issues.empty());

    std::filesystem::remove(mono_path, error);
    std::filesystem::remove(stereo_path, error);
}

TEST(AudioImport, RejectsCompressedAndUnknownSamplerInputSubtypes) {
    const auto path = std::filesystem::temp_directory_path() / "axklib-audio-import-ulaw.wav";
    std::error_code error;
    std::filesystem::remove(path, error);
    ASSERT_TRUE(write_sndfile(path, SF_FORMAT_WAV | SF_FORMAT_ULAW, 44'100U, 1U, deterministic_signal(32U, 1U)));
    const auto inspected = axk::inspect_sampler_audio(path);
    ASSERT_FALSE(inspected);
    EXPECT_EQ(inspected.error().code, axk::ErrorCode::audio_unsupported_format);
    EXPECT_NE(inspected.error().message.find("compressed or unsupported"), std::string::npos);
    std::filesystem::remove(path, error);
}

TEST(AudioImport, RejectsEmptyChannelMismatchAndSurroundSources) {
    const auto mono_path = std::filesystem::temp_directory_path() / "axklib-audio-import-mono.wav";
    const auto surround_path = std::filesystem::temp_directory_path() / "axklib-audio-import-surround.wav";
    const auto empty_path = std::filesystem::temp_directory_path() / "axklib-audio-import-empty.wav";
    std::error_code error;
    for (const auto &path : {mono_path, surround_path, empty_path})
        std::filesystem::remove(path, error);

    const auto mono = deterministic_signal(16U, 1U);
    const auto surround = deterministic_signal(16U, 3U);
    ASSERT_TRUE(write_sndfile(mono_path, SF_FORMAT_WAV | SF_FORMAT_FLOAT, 44'100U, 1U, mono));
    ASSERT_TRUE(write_sndfile(surround_path, SF_FORMAT_WAV | SF_FORMAT_FLOAT, 44'100U, 3U, surround));
    ASSERT_TRUE(write_sndfile(empty_path, SF_FORMAT_WAV | SF_FORMAT_FLOAT, 44'100U, 1U, {}));

    axk::AudioImportOptions stereo_options;
    stereo_options.expected_channels = 2U;
    EXPECT_FALSE(axk::import_sampler_audio(mono_path, stereo_options));
    EXPECT_FALSE(axk::import_sampler_audio(surround_path, stereo_options));
    axk::AudioImportOptions mono_options;
    mono_options.expected_channels = 1U;
    EXPECT_FALSE(axk::import_sampler_audio(empty_path, mono_options));

    for (const auto &path : {mono_path, surround_path, empty_path})
        std::filesystem::remove(path, error);
}

TEST(AudioImport, RejectsOversizedDecodedSourceMetadataBeforeAllocation) {
    detail::SourceAudioInfo source{.format = "WAV",
                                   .subtype = "DOUBLE",
                                   .channels = 2U,
                                   .frames =
                                       static_cast<std::size_t>(axk::maximum_audio_source_frames_per_channel + 1U),
                                   .sample_rate = 192'000U,
                                   .sample_width_bits = 64U,
                                   .reduces_precision = true};

    const auto rejected = detail::validate_source_resource_limits(source, sizeof(double));
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, axk::ErrorCode::audio_wave_data_too_large);

    source.frames = static_cast<std::size_t>(axk::maximum_audio_source_frames_per_channel);
    EXPECT_TRUE(detail::validate_source_resource_limits(source, sizeof(double)));
}
