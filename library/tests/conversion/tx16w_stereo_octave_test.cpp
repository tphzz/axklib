#include <cstddef>
#include <cstdint>
#include <optional>

#include <gtest/gtest.h>

#include "axklib/conversion/tx16w_to_a_series/plan.hpp"

namespace {
using namespace axk::tx16w;

Inspection source() {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "TONE", 0, 0x4e, 90}};
    setup.voices = {{1, "MAIN", {{0, 0x10, 0x8e, 0, {}}}}};
    auto &p = setup.performances.emplace_back();
    p.name = "Octave";
    p.bank_layout = setup.layout;
    p.native_controls = {35, 0, 0, 1, 0, 0};
    for (std::size_t i = 0; i < p.voices.size(); ++i)
        p.voices[i] = {16, 0, static_cast<std::uint8_t>(i / 8U), 3, 99, 0, 0};
    p.voices[0] = {16, 1, 0, 1, 99, -1, 0};
    p.voices[8] = {16, 1, 1, 2, 99, 1, 12};
    return input;
}

TEST(Tx16wStereoOctave, BothLeadersRetainTheirOwnIncomingRangeAndShareWaveData) {
    auto input = source();
    auto &setup = input.setups.front();
    auto &p = setup.performances.front();
    const auto check = [&](std::optional<int> left, std::optional<int> right) {
        ASSERT_EQ(p.assignment_candidates(setup.layout).size(), 2U);
        auto plan = a_series::plan_import(input);
        ASSERT_TRUE(plan);
        ASSERT_EQ(plan->programs.size(), 1U);
        const auto &a = plan->programs.front().assignments;
        ASSERT_EQ(a.size(), 2U);
        EXPECT_EQ(a[0].target_name, "MAIN");
        EXPECT_EQ(a[1].target_name, "R MAIN");
        EXPECT_EQ(a[0].parameters.pan_offset, -63);
        EXPECT_EQ(a[1].parameters.pan_offset, 63);
        EXPECT_EQ(a[0].parameters.fine_tune_offset, -6);
        EXPECT_EQ(a[1].parameters.fine_tune_offset, 0);
        for (const auto i : {0U, 1U}) {
            const auto &param = a[i].parameters;
            const auto shift = i == 0U ? left : right;
            EXPECT_EQ(param.output1_level_offset, -20);
            EXPECT_EQ(param.key_shift, shift);
            if (shift) {
                EXPECT_EQ(param.key_low, 13 + *shift);
                EXPECT_EQ(param.key_high, 108 + *shift);
            } else {
                EXPECT_FALSE(param.key_low);
                EXPECT_FALSE(param.key_high);
            }
        }
        ASSERT_EQ(plan->wave_data.size(), 1U);
        ASSERT_EQ(plan->samples.size(), 2U);
        EXPECT_EQ(plan->samples[0].waveform_id, plan->samples[1].waveform_id);
    };
    check({}, -12);
    p.voices[8].transpose = -12;
    p.native_controls[2] = 1U;
    check({}, 12);
    p.voices[0].transpose = p.voices[8].transpose = 12;
    p.native_controls[2] = 0U;
    check(-12, -12);
}

TEST(Tx16wStereoOctave, UnmeasuredRoutingAndActiveFollowerControlsDoNotQualify) {
    const auto input = source();
    auto p = input.setups.front().performances.front();
    const auto rejected = [&] { EXPECT_EQ(p.assignment_candidates(NativeSetupLayout::legacy).size(), 16U); };
    p.voices[9].transpose = 12;
    rejected();
    p.voices[9].transpose = 0;
    p.voices[8].transpose = 7;
    rejected();
    p.voices[8].transpose = 12;
    p.voices[8].volume = 92;
    rejected();
    p.voices[8].volume = 99;
    p.voices[8].audio_output = 3;
    rejected();
    p.voices[8].audio_output = 2;
    p.native_controls[5] = 2;
    rejected();
}
} // namespace
