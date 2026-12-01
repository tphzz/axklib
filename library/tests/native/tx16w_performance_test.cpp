#include <cstddef>
#include <cstdint>

#include <gtest/gtest.h>

#include "axklib/formats/tx16w/codec.hpp"

TEST(Tx16wPerformance, CenteredTwoGroupsKeepTheOctaveOnOnlyItsLeader) {
    using Layout = axk::tx16w::NativeSetupLayout;
    axk::tx16w::Performance p;
    p.bank_layout = Layout::legacy;
    p.native_controls = {35, 0, 0, 1, 0, 0};
    for (std::size_t i = 0; i < p.voices.size(); ++i)
        p.voices[i] = {16, 0, static_cast<std::uint8_t>(i / 8U), 3, 99, 0, 0};
    p.voices[0].voice_slot = 5;
    p.voices[8].voice_slot = 2;

    const auto check = [&](bool first_shifted) {
        const auto assignments = p.assignment_candidates(Layout::legacy);
        ASSERT_EQ(assignments.size(), 2U);
        EXPECT_EQ(assignments[0].voice_slot, 5U);
        EXPECT_EQ(assignments[1].voice_slot, 2U);
        EXPECT_EQ(assignments[0].transpose, first_shifted ? std::int8_t{12} : std::int8_t{0});
        EXPECT_EQ(assignments[1].transpose, first_shifted ? std::int8_t{0} : std::int8_t{12});
    };
    p.voices[0].transpose = 12;
    check(true);
    p.voices[0].transpose = 0;
    p.voices[8].transpose = 12;
    check(false);

    const auto count = [](const auto &r) { return r.assignment_candidates(Layout::legacy).size(); };
    auto two_octaves = p;
    two_octaves.voices[0].transpose = 12;
    EXPECT_EQ(count(two_octaves), 16U);
    auto below = p;
    below.voices[8].transpose = -12;
    EXPECT_EQ(count(below), 16U);
    auto cycling = p;
    cycling.voices[9].transpose = 12;
    EXPECT_EQ(count(cycling), 16U);
    auto gain = p;
    gain.voices[0].volume = 92;
    EXPECT_EQ(count(gain), 16U);
    auto other_controls = p;
    other_controls.native_controls[3] = 0;
    EXPECT_EQ(count(other_controls), 16U);
    auto same_voice = p;
    same_voice.voices[8].voice_slot = 5;
    EXPECT_EQ(count(same_voice), 16U);
    EXPECT_EQ(p.assignment_candidates(Layout::version_0200).size(), 16U);
}
