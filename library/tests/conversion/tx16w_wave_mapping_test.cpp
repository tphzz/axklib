#include <array>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/conversion/plan.hpp"
#include "axklib/formats/tx16w/codec.hpp"
#include "axklib/tx16w_wave_mapping.hpp"

namespace {
using namespace axk::conversion;
using namespace axk::conversion::tx16w_wave_disk;

TEST(Tx16wWaveMapping, QuantizesSignedTiesAwayFromZeroAndSaturatesPeaks) {
    const std::array<double, 10> input{-32768, -9, -8, -7, 0, 7, 8, 9, 32767, 34000};
    const std::array<std::int16_t, 10> expected{-32768, -16, -16, 0, 0, 0, 16, 16, 32752, 32752};
    for (std::size_t i = 0; i < input.size(); ++i)
        EXPECT_EQ(quantize_pcm12(input[i]), expected[i]) << input[i];
}

TEST(Tx16wWaveMapping, LoopsTrimUnplayedForwardTailAndRejectReleaseTailOrOutOfBounds) {
    WaveTransfer source{};
    source.rate = 48000U;
    source.first_frame = 12000U;
    source.frame_count = 48000U;
    source.loop_mode = WavePlayback::forward_loop;
    source.loop_start = 36000U;
    source.loop_length = 24000U;
    auto mapped = map_playback(source);
    ASSERT_TRUE(mapped);
    EXPECT_TRUE(mapped->encoding.looped);
    EXPECT_EQ(mapped->encoding.sample_rate, 50000U);
    EXPECT_EQ(mapped->encoding.attack_frames, 25000U);
    EXPECT_EQ(mapped->encoding.repeat_frames, 25000U);
    EXPECT_EQ(mapped->trimmed_tail_frames, 0U);

    // Unplayed tail after forward_loop (- -> O) is trimmed without blocking.
    source.loop_length = 23000U;
    mapped = map_playback(source);
    ASSERT_TRUE(mapped);
    EXPECT_EQ(mapped->source_frames, 47000U);
    EXPECT_EQ(mapped->trimmed_tail_frames, 1000U);
    EXPECT_EQ(mapped->encoding.attack_frames, 25000U);

    // Out-of-window loop remains blocked.
    source.loop_length = 24001U;
    EXPECT_FALSE(map_playback(source));
    source.loop_start = 11999U;
    source.loop_length = 24000U;
    EXPECT_FALSE(map_playback(source));
    source.loop_start = 36000U;
    source.loop_length = 0U;
    EXPECT_FALSE(map_playback(source));

    // Loop-to-release (-> O ->) plays the post-loop tail and must stay blocked.
    source.loop_length = 24000U;
    source.loop_mode = WavePlayback::forward_loop_release;
    EXPECT_FALSE(map_playback(source));
}

TEST(Tx16wWaveMapping, UnrollsShortLoopsAndShortOrZeroAttackExactly) {
    // Exact geometry of Yamaha A5000 PSLCD-102 "EG-S Clean 094":
    // rate=32780, wave_length=57454, loop_start=57415, loop_length=35, dead tail=4.
    WaveTransfer guitar{};
    guitar.rate = 32780U;
    guitar.first_frame = 0U;
    guitar.frame_count = 57454U;
    guitar.loop_mode = WavePlayback::forward_loop;
    guitar.loop_start = 57415U;
    guitar.loop_length = 35U;
    guitar.read_pcm = [](std::uint64_t first, std::size_t count,
                         const axk::CancellationToken &) -> axk::Result<std::vector<std::int16_t>> {
        EXPECT_EQ(first, 0U);
        EXPECT_EQ(count, 57450U);
        return std::vector<std::int16_t>(count, 4096);
    };
    const auto guitar_mapped = map_playback(guitar);
    ASSERT_TRUE(guitar_mapped) << guitar_mapped.error().message;
    EXPECT_EQ(guitar_mapped->trimmed_tail_frames, 4U);
    EXPECT_EQ(guitar_mapped->attack_loop_cycles, 0U);
    EXPECT_EQ(guitar_mapped->repeat_loop_cycles, 2U);
    EXPECT_EQ(guitar_mapped->encoding.sample_rate, 33333U);
    EXPECT_GE(guitar_mapped->encoding.repeat_frames, 64U);
    const auto guitar_rendered = render_wave(guitar, *guitar_mapped, {});
    ASSERT_TRUE(guitar_rendered) << guitar_rendered.error().message;

    // Zero-attack short single-cycle loop at native 33,333 Hz preserves exact periodicity.
    std::vector<std::int16_t> cycle(32U);
    for (std::size_t i = 0; i < cycle.size(); ++i)
        cycle[i] = static_cast<std::int16_t>((static_cast<int>(i) - 16) * 256);
    WaveTransfer single_cycle{};
    single_cycle.rate = 33333U;
    single_cycle.first_frame = 0U;
    single_cycle.frame_count = 36U; // 4 unplayed tail frames after 32-frame loop
    single_cycle.loop_mode = WavePlayback::forward_loop;
    single_cycle.loop_start = 0U;
    single_cycle.loop_length = 32U;
    single_cycle.read_pcm = [&](std::uint64_t first, std::size_t count,
                                const axk::CancellationToken &) -> axk::Result<std::vector<std::int16_t>> {
        EXPECT_EQ(first, 0U);
        EXPECT_EQ(count, 32U);
        return cycle;
    };
    const auto sc_mapped = map_playback(single_cycle);
    ASSERT_TRUE(sc_mapped) << sc_mapped.error().message;
    EXPECT_EQ(sc_mapped->trimmed_tail_frames, 4U);
    EXPECT_EQ(sc_mapped->attack_loop_cycles, 2U);
    EXPECT_EQ(sc_mapped->repeat_loop_cycles, 2U);
    EXPECT_EQ(sc_mapped->encoding.attack_frames, 64U);
    EXPECT_EQ(sc_mapped->encoding.repeat_frames, 64U);
    const auto sc_rendered = render_wave(single_cycle, *sc_mapped, {});
    ASSERT_TRUE(sc_rendered) << sc_rendered.error().message;
    const auto decoded = axk::tx16w::decode_wave(sc_rendered->bytes);
    ASSERT_TRUE(decoded) << decoded.error().message;
    ASSERT_EQ(decoded->pcm.size(), 128U);
    for (std::size_t i = 0; i < 128U; ++i)
        EXPECT_EQ(decoded->pcm[i], cycle[i % 32U]) << "frame " << i;
}

TEST(Tx16wWaveMapping, FallsBackFrom50kHzTo33kHzWhenAttackOrRepeatExceedsPartLimit) {
    WaveTransfer source{};
    source.rate = 44100U;
    source.first_frame = 0U;
    source.frame_count = 140000U;
    source.loop_mode = WavePlayback::forward_loop;
    source.loop_start = 120000U; // 136,054 frames at 50 kHz (> 131,071), 90,702 frames at 33,333 Hz
    source.loop_length = 20000U;
    const auto mapped = map_playback(source);
    ASSERT_TRUE(mapped) << mapped.error().message;
    EXPECT_TRUE(mapped->rate_fallback_to_33k);
    EXPECT_EQ(mapped->encoding.sample_rate, 33333U);
    EXPECT_LE(mapped->encoding.attack_frames, 0x1ffffU);
    EXPECT_LE(mapped->encoding.repeat_frames, 0x1ffffU);

    // Even 33,333 Hz exceeds 131,071 when attack is > 173,413 frames at 44,100 Hz.
    source.loop_start = 180000U;
    source.frame_count = 200000U;
    EXPECT_FALSE(map_playback(source));
}

TEST(Tx16wWaveMapping, OneShotNeverPadsTruncatesOrWrapsNativePartLengths) {
    WaveTransfer source{};
    source.rate = 33333U;
    source.loop_mode = WavePlayback::forward_one_shot;
    source.frame_count = 127U;
    EXPECT_FALSE(map_playback(source));
    source.frame_count = 128U;
    auto mapped = map_playback(source);
    ASSERT_TRUE(mapped);
    EXPECT_EQ(mapped->encoding.attack_frames, 64U);
    EXPECT_EQ(mapped->encoding.repeat_frames, 64U);
    source.frame_count = 262142U;
    mapped = map_playback(source);
    ASSERT_TRUE(mapped);
    EXPECT_EQ(mapped->encoding.attack_frames, 131071U);
    EXPECT_EQ(mapped->encoding.repeat_frames, 131071U);
    ++source.frame_count;
    EXPECT_FALSE(map_playback(source));
    EXPECT_EQ(wave_filename("long name 1", 1U), "LONG_NAM.W01");
    EXPECT_EQ(wave_filename("long name 2", 64U), "LONG_NAM.W64");
}

TEST(Tx16wWaveMapping, GatedForwardAudioUsesTheUnloopedWaveEncoding) {
    WaveTransfer source{};
    source.rate = 33333;
    source.frame_count = 1000;
    source.loop_mode = WavePlayback::forward;
    const auto mapped = map_playback(source);
    ASSERT_TRUE(mapped);
    EXPECT_FALSE(mapped->encoding.looped);
    EXPECT_EQ(mapped->encoding.attack_frames + mapped->encoding.repeat_frames, source.frame_count);
    source.loop_mode = WavePlayback::reverse;
    EXPECT_FALSE(map_playback(source));
}

TEST(Tx16wWaveMapping, ScaleFramesMatchesLibsoxrOnHalfInteger44k1BoundariesAndRenders) {
    // 66,150 frames at 44,100 Hz (1.5 s) hits the exact half-integer boundary where double
    // 44100.0/33333.0 rounds to 49,999 in libsoxr while integer round-half-up gave 50,000.
    WaveTransfer oneshot{};
    oneshot.rate = 44100U;
    oneshot.frame_count = 66150U;
    oneshot.loop_mode = WavePlayback::forward_one_shot;
    oneshot.read_pcm = [](std::uint64_t offset, std::size_t count,
                          const axk::CancellationToken &) -> axk::Result<std::vector<std::int16_t>> {
        std::vector<std::int16_t> pcm(count, 0);
        for (std::size_t i = 0; i < count; ++i)
            pcm[i] = static_cast<std::int16_t>(((offset + i) % 32U) * 512U);
        return pcm;
    };
    const auto mapped_oneshot = map_playback(oneshot);
    ASSERT_TRUE(mapped_oneshot);
    EXPECT_EQ(mapped_oneshot->encoding.sample_rate, 33333U);
    EXPECT_EQ(mapped_oneshot->encoding.attack_frames + mapped_oneshot->encoding.repeat_frames, 49999U);
    const auto rendered_oneshot = render_wave(oneshot, *mapped_oneshot, {});
    ASSERT_TRUE(rendered_oneshot) << rendered_oneshot.error().message;

    // 154,350 frames at 44,100 Hz (3.5 s) looped wave with long repeat triggers 50 -> 33.333 kHz
    // fallback (attack_out <= 131071, repeat_out > 131071 at 50 kHz) and renders cleanly via libsoxr.
    WaveTransfer looped_fallback{};
    looped_fallback.rate = 44100U;
    looped_fallback.frame_count = 154350U;
    looped_fallback.loop_start = 10000U;
    looped_fallback.loop_length = 144350U;
    looped_fallback.loop_mode = WavePlayback::forward_loop;
    looped_fallback.read_pcm = oneshot.read_pcm;
    const auto mapped_fallback = map_playback(looped_fallback);
    ASSERT_TRUE(mapped_fallback);
    EXPECT_EQ(mapped_fallback->encoding.sample_rate, 33333U);
    EXPECT_TRUE(mapped_fallback->rate_fallback_to_33k);
    EXPECT_EQ(mapped_fallback->encoding.attack_frames + mapped_fallback->encoding.repeat_frames, 116665U);
    const auto rendered_fallback = render_wave(looped_fallback, *mapped_fallback, {});
    ASSERT_TRUE(rendered_fallback) << rendered_fallback.error().message;
}
} // namespace
