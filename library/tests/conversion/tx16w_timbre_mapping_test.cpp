#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>

#include <gtest/gtest.h>

#include "axklib/conversion/tx16w_to_a_series/plan.hpp"

namespace {
using namespace axk::tx16w;

auto single_timbre(Timbre timbre, bool legacy = true) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {timbre};
    setup.voices = {
        {0,
         "VOICE",
         {{0, 0x48, 0x50, 0, legacy ? std::nullopt : std::optional<std::uint16_t>{std::uint16_t{0x13aa}}}}}};
    return a_series::plan_import(input);
}

TEST(Tx16wASeries, UsesMeasuredStockTimbrePlateausAndIsolatedDecayOnly) {
    Timbre timbre{0, "PIANO", 0, 0x4c};
    for (const auto &[aeg, decay, sustain] :
         std::array<std::tuple<TimbreAmplitudeEnvelope, int, int>, 6>{{{{0, 0, 99, 32, 80, 48}, 42, 0},
                                                                       {{99, 0, 99, 99, 40, 48}, 54, 0},
                                                                       {{75, 75, 99, 99, 99, 48}, 127, 32},
                                                                       {{80, 80, 99, 99, 99, 48}, 127, 48},
                                                                       {{90, 90, 99, 99, 99, 48}, 127, 80},
                                                                       {{95, 95, 99, 99, 99, 48}, 127, 112}}}) {
        timbre.aeg = aeg;
        const auto plan = single_timbre(timbre);
        ASSERT_TRUE(plan);
        ASSERT_EQ(plan->samples.size(), 1U);
        const auto &p = plan->samples.front().parameters.aeg;
        EXPECT_EQ(p.attack_mode, 0);
        EXPECT_EQ(p.attack_rate, 127);
        EXPECT_EQ(p.decay_rate, decay);
        EXPECT_EQ(p.sustain_level, sustain);
        EXPECT_EQ(p.release_rate, 64);
    }
    timbre.aeg = {75, 0, 99, 32, 40, 56};
    const auto partial = single_timbre(timbre);
    ASSERT_TRUE(partial);
    ASSERT_EQ(partial->samples.size(), 1U);
    EXPECT_FALSE(partial->samples.front().parameters.aeg.decay_rate.has_value());
    EXPECT_EQ(partial->samples.front().parameters.aeg.release_rate, 72);
    const auto v2 = single_timbre(timbre, false);
    ASSERT_TRUE(v2);
    ASSERT_EQ(v2->samples.size(), 1U);
    EXPECT_FALSE(v2->samples.front().parameters.aeg.release_rate.has_value());
}

TEST(Tx16wASeries, ActiveVelocityRequiresQualifiedBreakpointsAndBracketedVolume) {
    Timbre t{0, "TOUCH", 0, 0x4c, 75, 1};
    t.velocity_curve = {0, 25, 50, 87, 99, 0};
    const auto sound = single_timbre(t);
    ASSERT_TRUE(sound);
    ASSERT_EQ(sound->samples.size(), 1U);
    EXPECT_EQ(sound->samples.front().parameters.level, 65);
    EXPECT_EQ(sound->samples.front().parameters.velocity_sensitivity, 127);
    EXPECT_EQ(sound->samples.front().parameters.velocity_low_limit, 18);
    EXPECT_EQ(sound->samples.front().parameters.velocity_offset, -1);
    EXPECT_TRUE(std::ranges::any_of(sound->notices, [](const auto &n) {
        return n.source_parameter == "timbre_velocity_curve" &&
               n.disposition == a_series::MappingDisposition::approximated;
    }));
    EXPECT_FALSE(single_timbre(t, false)->samples.at(0).parameters.velocity_sensitivity.has_value());
    t.volume = 74;
    const auto low = single_timbre(t);
    ASSERT_TRUE(low);
    EXPECT_FALSE(low->samples.at(0).parameters.velocity_sensitivity.has_value());
    t.volume = 99;
    t.velocity_curve[4] = 98;
    const auto different = single_timbre(t);
    ASSERT_TRUE(different);
    EXPECT_FALSE(different->samples.at(0).parameters.velocity_sensitivity.has_value());
}

TEST(Tx16wASeries, CommonStockTouchRequiresItsFullCurveAndDryOwners) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "TOUCH", 0, 0x4c, 99, 1}};
    auto &t = setup.timbres.front();
    t.velocity_curve = {0, 50, 0, 75, 99, 0};
    setup.voices = {{0, "VOICE", {{0, 0x48, 0x50, 0, {}}}}};
    setup.performances.emplace_back().name = "DRY";
    setup.performances.push_back(setup.performances.front());
    setup.performances.back().name = "OTHER";
    setup.performances.back().slot = 1;
    const auto read = [&] {
        const auto plan = a_series::plan_import(input).value();
        EXPECT_EQ(plan.samples.size(), 1U);
        EXPECT_EQ(plan.programs.size(), 2U);
        return plan.samples.front().parameters;
    };
    const auto p = read();
    EXPECT_EQ(p.level, 127);
    EXPECT_EQ(p.velocity_sensitivity, 125);
    EXPECT_EQ(p.velocity_low_limit, 12);
    EXPECT_EQ(p.velocity_offset, 20);
    const auto unmapped = [&] { EXPECT_FALSE(read().velocity_sensitivity); };
    for (auto &point : t.velocity_curve) {
        ++point;
        unmapped();
        --point;
    }
    t.volume = 90;
    unmapped();
    t.volume = 99;
    t.filter_slot = 1;
    unmapped();
    t.filter_slot = 0;
    setup.filter_entries.front() = FilterEntry::non_reference;
    unmapped();
    setup.filter_entries.front() = FilterEntry::reference;
    setup.performances.back().voices.front().transpose = 1;
    unmapped();
    setup.performances.back().voices.front().transpose = 0;
    t.native_lfo[2] = 1;
    unmapped();
    t.native_lfo[2] = 0;
    setup.voices.front().regions.front().fade = 1;
    unmapped();
}

TEST(Tx16wASeries, ReportsUnmappedTimbreFilterSelectionOnTheEmittedSample) {
    Timbre t{0, "STRINGS", 0, 0x4c};
    for (const auto slot : std::array<std::uint8_t, 3>{0, 1, 7}) {
        t.filter_slot = slot;
        const auto plan = single_timbre(t);
        ASSERT_TRUE(plan);
        ASSERT_EQ(plan->samples.size(), 1U);
        const auto &name = plan->samples.front().name;
        const auto matches = std::ranges::count_if(plan->notices, [&](const auto &n) {
            return n.disposition == a_series::MappingDisposition::omitted &&
                   n.source_parameter == "timbre_filter_slot" && n.target_object == name &&
                   n.target_parameter == "Sample filter" && n.message.find(std::to_string(slot)) != std::string::npos;
        });
        EXPECT_EQ(matches, slot == 0 ? 0 : 1);
    }
}

TEST(Tx16wASeries, AdditionalStockTouchRequiresTheMeasuredCurveAndDryFullVolume) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "BRASS", 0, 0x4c, 99, 1}};
    auto &t = setup.timbres.front();
    t.velocity_curve = {0, 70, 50, 87, 99, 0};
    t.tune = -29;
    setup.voices = {{0, "VOICE", {{0, 0x48, 0x50, 0, {}}}}};
    setup.performances.emplace_back().name = "OWNER";
    const auto read = [&] { return a_series::plan_import(input).value().samples.at(0).parameters; };
    const auto p = read();
    EXPECT_EQ(p.level, 127);
    EXPECT_EQ(p.velocity_sensitivity, 62);
    EXPECT_EQ(p.velocity_low_limit, 18);
    EXPECT_EQ(p.velocity_offset, 7);
    const auto unmapped = [&] { EXPECT_FALSE(read().velocity_sensitivity.has_value()); };
    t.native_lfo[1] = 3;
    EXPECT_EQ(read().velocity_sensitivity, 62);
    t.native_lfo[2] = 1;
    unmapped();
    t.native_lfo = {};
    t.volume = 98;
    unmapped();
    t.volume = 99;
    ++t.velocity_curve[5];
    unmapped();
    --t.velocity_curve[5];
    t.tune = -32;
    unmapped();
    t.tune = -29;
    setup.filter_entries.front() = FilterEntry::non_reference;
    unmapped();
    setup.filter_entries.front() = FilterEntry::reference;
    setup.performances.front().voices.front().transpose = 1;
    unmapped();
    setup.performances.front().voices.front().transpose = 0;
    t.tune = 7;
    t.velocity_curve = {0, 75, 50, 70, 99, 50};
    const auto guitar = read();
    EXPECT_EQ(guitar.level, 127);
    EXPECT_EQ(guitar.velocity_sensitivity, 76);
    EXPECT_EQ(guitar.velocity_low_limit, 7);
    EXPECT_EQ(guitar.velocity_offset, 32);
    t.native_lfo[2] = 1;
    unmapped();
}

TEST(Tx16wASeries, StringTouchRequiresTheMeasuredCurveGainRegionAndDryOwners) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &s = input.setups.emplace_back();
    s.waves = {{0, "TONE"}};
    s.timbres = {{0, "SAMPLE", 0, 0x3e, 99, 1}};
    auto &t = s.timbres.front();
    t.velocity_curve = {0, 50, 50, 87, 99, 0};
    t.aeg = {99, 99, 30, 99, 99, 37};
    s.voices = {{0, "VOICE", {{0, 0x39, 0x40, 0, {}}}}};
    auto &g = s.voices.front().regions.front();
    s.performances.emplace_back().name = "OWNER";
    const auto check = [&](std::optional<int> level) {
        const auto plan = a_series::plan_import(input);
        ASSERT_TRUE(plan);
        ASSERT_EQ(plan->samples.size(), 1U);
        const auto &p = plan->samples.front().parameters;
        if (level) {
            EXPECT_EQ(p.level, *level);
            EXPECT_EQ(p.velocity_sensitivity, 102);
            EXPECT_EQ(p.velocity_low_limit, 19);
            EXPECT_EQ(p.velocity_offset, 4);
        } else {
            EXPECT_FALSE(p.level);
            EXPECT_FALSE(p.velocity_sensitivity);
            EXPECT_FALSE(p.velocity_low_limit);
            EXPECT_FALSE(p.velocity_offset);
        }
    };
    check(127);
    t.volume = 95;
    check(117);
    t.volume = 96;
    check({});
    t.volume = 95;
    t.aeg.attack_rate = t.aeg.release_rate = 99;
    check(117);
    t.velocity_curve[1] = 49;
    check({});
    t.velocity_curve[1] = 50;
    t.aeg.level1 = 98;
    check({});
    t.aeg.level1 = 99;
    t.filter_slot = 1;
    check({});
    t.filter_slot = 0;
    s.filter_entries.front() = FilterEntry::non_reference;
    check({});
    s.filter_entries.front() = FilterEntry::reference;
    check(117);
    g.fade = 1;
    check({});
    g.fade = 0;
    g.original_pitch = std::uint16_t{0x13aa};
    check({});
    g.original_pitch.reset();
    s.performances.front().native_controls[4] = 1;
    check({});
    s.performances.clear();
    check({});
}

TEST(Tx16wASeries, StockReleaseMapsMonotonicallyWithinBoundedMeasuredRange) {
    Timbre t{0, "RELEASE", 0, 0x4c, 99, 0};
    const auto mapped = [&](const Timbre &in, bool legacy = true) {
        return single_timbre(in, legacy).value().samples.at(0).parameters.aeg.release_rate;
    };
    for (const auto &[rate, expected] : std::array<std::pair<std::uint8_t, std::uint8_t>, 12>{{{30, 40},
                                                                                               {32, 42},
                                                                                               {35, 47},
                                                                                               {37, 48},
                                                                                               {40, 52},
                                                                                               {42, 56},
                                                                                               {43, 56},
                                                                                               {45, 59},
                                                                                               {48, 64},
                                                                                               {50, 65},
                                                                                               {56, 72},
                                                                                               {64, 78}}}) {
        t.aeg = {99, 99, 99, 99, 99, rate};
        EXPECT_EQ(mapped(t), expected);
        EXPECT_FALSE(mapped(t, false));
    }
    std::uint8_t prev = 0U;
    for (std::uint8_t rate = 30U; rate <= 64U; ++rate) {
        t.aeg = {99, 99, 99, 99, 99, rate};
        const auto value = mapped(t);
        ASSERT_TRUE(value) << static_cast<int>(rate);
        EXPECT_GE(*value, prev) << static_cast<int>(rate);
        prev = *value;
    }
    for (const auto rate : {0, 29, 65, 99}) {
        t.aeg = {99, 99, 99, 99, 99, static_cast<std::uint8_t>(rate)};
        EXPECT_FALSE(mapped(t)) << rate;
    }
    t.aeg = {99, 99, 99, 99, 99, 37};
    t.native_lfo[2] = 1;
    EXPECT_FALSE(mapped(t));
}

TEST(Tx16wASeries, StockAttack48UsesMeasuredRootApproximationOnlyAtFullSustain) {
    Timbre timbre{0, "HELD", 0, 0x4c};
    timbre.aeg = {99, 99, 48, 99, 99, 48};
    const auto mapped = single_timbre(timbre);
    ASSERT_TRUE(mapped);
    ASSERT_EQ(mapped->samples.size(), 1U);
    const auto &envelope = mapped->samples.front().parameters.aeg;
    EXPECT_EQ(envelope.attack_rate, 56);
    EXPECT_EQ(envelope.attack_mode, 0);
    EXPECT_EQ(envelope.release_rate, 64);
    const auto v2 = single_timbre(timbre, false);
    ASSERT_TRUE(v2);
    EXPECT_FALSE(v2->samples.at(0).parameters.aeg.attack_rate.has_value());
    for (const auto &aeg : std::array<TimbreAmplitudeEnvelope, 3>{
             {{90, 99, 48, 99, 99, 48}, {99, 90, 48, 99, 99, 48}, {99, 99, 50, 99, 99, 48}}}) {
        timbre.aeg = aeg;
        const auto different = single_timbre(timbre);
        ASSERT_TRUE(different);
        EXPECT_FALSE(different->samples.at(0).parameters.aeg.attack_rate.has_value());
    }
}

TEST(Tx16wASeries, ApproximatesInterruptedSlowAttackOnlyOnQualifiedRegionsAndOwners) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &s = input.setups.emplace_back();
    s.waves = {{0, "TONE"}};
    s.timbres = {{0, "SAMPLE", 0, 0x3e, 99, 1}};
    auto &t = s.timbres.front();
    t.aeg = {99, 99, 30, 99, 99, 37};
    t.velocity_curve = {0, 50, 50, 87, 99, 0};
    s.voices = {{0, "VOICE", {{0, 0x39, 0x40, 0, {}}}}};
    auto &g = s.voices.front().regions.front();
    s.performances.emplace_back().name = "DRY";
    const auto check = [&](bool accepted) {
        const auto plan = a_series::plan_import(input);
        ASSERT_TRUE(plan);
        ASSERT_EQ(plan->samples.size(), 1U);
        const auto &p = plan->samples.front().parameters.aeg;
        if (accepted) {
            EXPECT_EQ(p.attack_mode, 0);
            EXPECT_EQ(p.attack_rate, 37);
            EXPECT_EQ(p.release_rate, 48);
        } else {
            EXPECT_FALSE(p.attack_rate.has_value());
            if (t.native_lfo[2] == 0U && !g.original_pitch)
                EXPECT_EQ(p.release_rate, t.aeg.release_rate == 38U ? 50U : 48U);
            else
                EXPECT_FALSE(p.release_rate.has_value());
        }
        EXPECT_FALSE(p.rate_key_scaling.has_value());
    };
    check(true);
    t.volume = 95;
    check(true);
    t.volume = 94;
    check(false);
    t.volume = 99;
    g.low_key_number = 0x34;
    check(false);
    g.low_key_number = 0x39;
    g.fade = 1;
    check(false);
    g.fade = 0;
    t.tune = 1;
    check(false);
    t.tune = 0;
    t.filter_slot = 1;
    check(false);
    t.filter_slot = 0;
    s.filter_entries.front() = FilterEntry::unresolved;
    check(false);
    s.filter_entries.front() = FilterEntry::reference;
    check(true);
    t.native_lfo[2] = 1;
    check(false);
    t.native_lfo[2] = 0;
    t.aeg.decay2_rate = 98;
    check(false);
    t.aeg.decay2_rate = 99;
    t.aeg.release_rate = 38;
    check(false);
    t.aeg.release_rate = 37;
    t.velocity_curve_switch = 0;
    check(false);
    t.velocity_curve_switch = 1;
    t.volume = 90;
    t.velocity_curve[1] = 25;
    check(false);
    g.low_key_number = g.high_key_number = t.root_key_number;
    check(true);
    g.original_pitch = std::uint16_t{0x13aa};
    check(false);
    g.original_pitch.reset();
    s.performances.front().native_controls[4] = 1;
    check(false);
    s.performances.front().native_controls[4] = 0;
    s.performances.front().voices.front().transpose = 1;
    check(false);
    s.performances.clear();
    check(false);
}

TEST(Tx16wASeries, ScaleStockReleaseOnlyAcrossFullyQualifiedRegionsAndOwners) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "B3", 0, 0x5d}};
    setup.timbres.front().aeg.release_rate = 40;
    setup.voices = {{0, "VOICE", {{0, 0x59, 0x62, 0, {}}}}};
    setup.performances.emplace_back().name = "DRY";
    const auto read = [&] {
        const auto plan = a_series::plan_import(input).value();
        EXPECT_EQ(plan.samples.size(), 1U);
        EXPECT_EQ(plan.wave_data.size(), 1U);
        EXPECT_EQ(plan.sample_banks.size(), 1U);
        EXPECT_EQ(plan.sample_banks.front().member_samples.size(), 1U);
        return plan.samples.front().parameters;
    };
    const auto sample = read();
    EXPECT_EQ(sample.root_key, 71);
    EXPECT_EQ(sample.key_low, 68);
    EXPECT_EQ(sample.key_high, 75);
    EXPECT_EQ(sample.aeg.release_rate, 40);
    EXPECT_EQ(sample.aeg.rate_key_scaling, 7);
    const auto fallback = [&] {
        const auto p = read();
        EXPECT_EQ(p.aeg.release_rate, 52);
        EXPECT_FALSE(p.aeg.rate_key_scaling);
    };
    auto &region = setup.voices.front().regions.front();
    region.low_key_number = 0x58; // The added semitone has no qualified physical dial.
    fallback();
    region.low_key_number = 0x59;
    region.fade = 1;
    fallback();
    region.fade = 0;
    auto &t = setup.timbres.front();
    t.filter_slot = 1;
    fallback();
    t.filter_slot = 0;
    setup.filter_entries.front() = FilterEntry::non_reference;
    fallback();
    setup.filter_entries.front() = FilterEntry::reference;
    EXPECT_EQ(read().aeg.rate_key_scaling, 7);
    t.aeg.attack_rate = 48;
    fallback();
    t.aeg.attack_rate = 99;
    t.velocity_curve_switch = 1;
    fallback();
    t.velocity_curve = {0, 50, 0, 75, 99, 0};
    EXPECT_EQ(read().aeg.rate_key_scaling, 7);
    setup.performances.push_back(setup.performances.front());
    setup.performances.back().slot = 1;
    setup.performances.back().name = "WET";
    setup.performances.back().native_controls[4] = 1;
    fallback();
    setup.performances.back().native_controls[4] = 0;
    setup.performances.back().voices.front().transpose = 1;
    fallback();
    setup.performances.clear();
    fallback();
}

TEST(Tx16wASeries, StockRelease35KeyScalingRequiresTheRootAndQualifiedSettings) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "BASS", 0, 0x44}};
    setup.timbres.front().aeg.release_rate = 35;
    setup.voices = {{0, "VOICE", {{0, 0x42, 0x49, 0, {}}}}};
    setup.performances.emplace_back().name = "DRY";
    const auto read = [&] {
        const auto plan = a_series::plan_import(input).value();
        EXPECT_EQ(plan.samples.size(), 1U);
        return plan.samples.front().parameters.aeg;
    };
    EXPECT_EQ(read().release_rate, 46);
    EXPECT_EQ(read().rate_key_scaling, 4);
    auto &r = setup.voices.front().regions.front();
    r.low_key_number = r.high_key_number = 0x44;
    EXPECT_EQ(read().release_rate, 47);
    EXPECT_EQ(read().rate_key_scaling, 0);
    const auto root_fallback = [&] {
        const auto aeg = read();
        EXPECT_EQ(aeg.release_rate, 47);
        EXPECT_FALSE(aeg.rate_key_scaling.has_value());
    };
    r.low_key_number = r.high_key_number = 0x45;
    root_fallback();
    r.low_key_number = 0x44;
    r.high_key_number = 0x50;
    root_fallback();
    r.high_key_number = 0x44;
    setup.timbres.front().tune = -1;
    root_fallback();
    setup.timbres.front().tune = 0;
    setup.filter_entries.front() = FilterEntry::non_reference;
    root_fallback();
    setup.filter_entries.front() = FilterEntry::reference;
    setup.timbres.front().aeg.decay1_rate = 98;
    root_fallback();
}

TEST(Tx16wASeries, AssignsOnlyThePolyphonicLeaderWithoutChangingASecondProgramsLayers) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "A", 0, 0x4c}};
    setup.voices = {{0, "SECTION", {{0, 0x48, 0x50, 0, {}}}}, {1, "MUTED", {{0, 0x48, 0x50, 0, {}}}}};
    Performance linked;
    linked.name = "LINKED";
    linked.bank_layout = NativeSetupLayout::legacy;
    linked.voices.fill({16, 0, 0, 3, 99, 0, 0});
    linked.voices.front().voice_slot = 1;
    auto split = linked;
    split.name = "LAYER";
    split.slot = 1;
    for (auto &v : std::span{split.voices}.subspan(8))
        v.alternative_group = 1;
    setup.performances = {linked, split};
    const auto plan = a_series::plan_import(input);
    ASSERT_TRUE(plan);
    ASSERT_EQ(plan->programs.size(), 2U);
    ASSERT_EQ(plan->programs[0].assignments.size(), 1U);
    EXPECT_EQ(plan->programs[0].assignments[0].target_name, "MUTED");
    ASSERT_EQ(plan->programs[1].assignments.size(), 2U);
    EXPECT_EQ(plan->programs[1].assignments[0].target_name, "MUTED");
    EXPECT_EQ(plan->programs[1].assignments[1].target_name, "SECTION");
    EXPECT_EQ(plan->wave_data.size(), 1U);
}

TEST(Tx16wASeries, PerformanceVibratoSeparatesOwnersButNotWaveData) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "A", 0, 0x4c}};
    setup.voices = {{0, "VOICE", {{0, 0x48, 0x50, 0, {}}}}};
    Performance wet;
    wet.name = "WET";
    wet.native_controls = {35, 0, 1, 0, 0, 2};
    auto dry = wet;
    dry.name = "DRY";
    dry.slot = 1;
    dry.native_controls[5] = 0;
    setup.performances = {dry, wet};
    setup.filter_entries.front() = FilterEntry::non_reference;
    auto plan = a_series::plan_import(input);
    ASSERT_TRUE(plan);
    ASSERT_EQ(plan->samples.size(), 2U);
    for (const auto &s : plan->samples)
        EXPECT_EQ(std::ranges::count_if(plan->notices,
                                        [&](const auto &n) {
                                            return n.source_object == "A" &&
                                                   n.source_parameter == "timbre_filter_slot" &&
                                                   n.target_object == s.name;
                                        }),
                  1);
    EXPECT_EQ(plan->wave_data.size(), 1U);
    ASSERT_EQ(plan->sample_banks.size(), 2U);
    ASSERT_EQ(plan->programs.size(), 2U);
    const auto bank_for = [&](const axk::ProgramSpec &p) {
        const auto &name = p.assignments.at(0).target_name;
        return std::ranges::find(plan->sample_banks, name, &axk::SampleBankSpec::name);
    };
    const auto &a = bank_for(plan->programs[0]);
    const auto &b = bank_for(plan->programs[1]);
    ASSERT_NE(a, plan->sample_banks.end());
    ASSERT_NE(b, plan->sample_banks.end());
    EXPECT_NE(a->name, b->name);
    EXPECT_EQ(a->member_samples.at(0), "A");
    EXPECT_EQ(b->member_samples.at(0), "LFO A");
    EXPECT_EQ(plan->samples[0].waveform_id, plan->samples[1].waveform_id);
    EXPECT_FALSE(plan->samples[0].parameters.lfo.pitch_mod_depth.has_value());
    const auto &p = plan->samples[1].parameters.lfo;
    EXPECT_EQ(p.pitch_mod_depth, 4);
    EXPECT_EQ(p.speed, 72);
    EXPECT_EQ(p.wave, 1);
    EXPECT_EQ(p.delay_time, 0);
    EXPECT_EQ(p.key_on_sync, false);

    setup.performances = {wet};
    plan = a_series::plan_import(input);
    ASSERT_TRUE(plan);
    ASSERT_EQ(plan->samples.size(), 1U);
    EXPECT_EQ(plan->samples.front().name, "A");
    EXPECT_EQ(plan->samples.front().parameters.lfo.pitch_mod_depth, 4);

    const auto check_dry = [&] {
        const auto result = a_series::plan_import(input);
        ASSERT_TRUE(result);
        ASSERT_EQ(result->samples.size(), 1U);
        EXPECT_FALSE(result->samples.front().parameters.lfo.pitch_mod_depth.has_value());
    };
    for (auto &field : setup.performances.front().native_controls) {
        ++field;
        check_dry();
        --field;
    }
    setup.performances.front().native_header[1] = 1;
    check_dry();
    setup.performances.front() = wet;
    for (auto &field : setup.timbres.front().native_lfo) {
        ++field;
        check_dry();
        --field;
    }
    setup.layout = NativeSetupLayout::version_0200;
    check_dry();
}
TEST(Tx16wASeries, MapsStockTransposeOnlyForQualifiedStaticGroups) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "TONE", 0, 0x4e}};
    setup.voices = {{0, "VOICE", {{0, 0x4e, 0x4e, 0, {}}}}, {1, "FOLLOWER", {{0, 0x10, 0x8e, 0, {}}}}};
    auto &p = setup.performances.emplace_back();
    p.name = "TRANSPOSE";
    p.bank_layout = setup.layout;
    p.voices.fill({16, 255, 255, 3, 99, 0, 0});
    p.voices[0] = {0, 0, 0, 3, 99, 0, 12};
    p.voices[1] = {0, 1, 1, 3, 99, 0, -12};
    auto plan = a_series::plan_import(input).value();
    ASSERT_EQ(plan.wave_data.size(), 1U);
    EXPECT_EQ(plan.samples.at(0).parameters.root_key, 60U);
    EXPECT_EQ(plan.samples.at(0).parameters.key_low, 60U);
    const auto &rows = plan.programs.at(0).assignments;
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_EQ(rows[0].parameters.key_shift, -12);
    EXPECT_EQ(rows[0].parameters.key_low, 1);
    EXPECT_EQ(rows[0].parameters.key_high, 96);
    EXPECT_EQ(rows[1].parameters.key_shift, 12);
    EXPECT_EQ(rows[1].parameters.key_low, 25);
    EXPECT_EQ(rows[1].parameters.key_high, 120);

    p.voices[1].alternative_group = 0;
    plan = a_series::plan_import(input).value();
    EXPECT_FALSE(plan.programs.at(0).assignments.at(0).parameters.key_shift);
    EXPECT_FALSE(plan.programs.at(0).assignments.at(1).parameters.key_shift);

    setup.layout = NativeSetupLayout::version_0200;
    for (auto &v : setup.voices)
        v.regions[0].original_pitch = std::uint16_t{0x13aa};
    p.bank_layout = setup.layout;
    p.voices.fill({16, 1, 0, 3, 99, 0, 0});
    p.voices[0] = {0, 0, 0, 3, 99, 0, 12};
    p.native_controls = {35, 0, 1, 1, 0, 0};
    plan = a_series::plan_import(input).value();
    ASSERT_EQ(plan.programs.at(0).assignments.size(), 1U);
    EXPECT_EQ(plan.programs.at(0).assignments.front().target_name, "VOICE");
    EXPECT_EQ(plan.programs.at(0).assignments.front().parameters.key_shift, -12);
}

TEST(Tx16wASeries, PreservesTwoStockRoutingGroupsWithoutDuplicatingWaveData) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "A", 0, 0x4c}};
    setup.voices = {{0, "VOICE", {{0, 0x48, 0x50, 0, std::nullopt}}}};
    Performance chorus;
    chorus.name = "CHORUS";
    chorus.bank_layout = NativeSetupLayout::legacy;
    for (std::size_t i = 0; i < chorus.voices.size(); ++i)
        chorus.voices[i] = {16, 0, static_cast<std::uint8_t>(i / 8), 3, 99, 0, 0};
    chorus.voices[0].audio_output = 1;
    chorus.voices[0].detune = -1;
    chorus.voices[8].audio_output = 2;
    chorus.voices[8].detune = 1;
    chorus.native_controls[5] = 1;
    auto mute = chorus;
    mute.slot = 1;
    mute.name = "MUTE L";
    mute.voices[0].audio_output = 0;
    auto dry = chorus;
    dry.slot = 2;
    dry.name = "DRY";
    dry.voices.fill({16, 0, 0, 3, 99, 0, 0});
    dry.native_controls = {};
    auto other = chorus;
    other.slot = 3;
    other.name = "UNCAL";
    other.voices[0].detune = -22;
    setup.performances = {chorus, mute, dry, other};

    const auto plan = a_series::plan_import(input);
    ASSERT_TRUE(plan);
    ASSERT_EQ(plan->programs.size(), 4U);
    const auto &rows = plan->programs[0].assignments;
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_NE(rows[0].target_name, rows[1].target_name);
    EXPECT_EQ(rows[0].parameters.pan_offset, -63);
    EXPECT_EQ(rows[1].parameters.pan_offset, 63);
    EXPECT_EQ(rows[0].parameters.output1_level_offset, -20);
    EXPECT_EQ(rows[1].parameters.output1_level_offset, -20);
    EXPECT_EQ(rows[0].parameters.fine_tune_offset, -6);
    EXPECT_EQ(rows[1].parameters.fine_tune_offset, 0);
    ASSERT_EQ(plan->programs[1].assignments.size(), 1U);
    EXPECT_EQ(plan->programs[1].assignments[0].parameters.pan_offset, 63);
    ASSERT_EQ(plan->programs[2].assignments.size(), 1U);
    EXPECT_FALSE(plan->programs[2].assignments[0].parameters.pan_offset);
    ASSERT_EQ(plan->programs[3].assignments.size(), 2U);
    EXPECT_EQ(plan->programs[3].assignments[1].target_name, rows[1].target_name);
    EXPECT_FALSE(plan->programs[3].assignments[0].parameters.fine_tune_offset);
    ASSERT_EQ(plan->wave_data.size(), 1U);
    ASSERT_EQ(plan->sample_banks.size(), 2U);
    ASSERT_EQ(plan->samples.size(), 2U);
    EXPECT_EQ(plan->samples[0].waveform_id, plan->samples[1].waveform_id);
    EXPECT_TRUE(std::ranges::any_of(plan->notices, [](const auto &notice) {
        return notice.source_parameter == "performance_detune" &&
               notice.disposition == a_series::MappingDisposition::omitted;
    }));

    setup.performances = {chorus};
    for (const auto unsupported : {6U, 9U}) {
        setup.performances.front().voices = chorus.voices;
        setup.performances.front().voices[unsupported].alternative_group = 5;
        const auto guarded = a_series::plan_import(input);
        ASSERT_TRUE(guarded);
        ASSERT_EQ(guarded->programs.front().assignments.size(), 1U);
        EXPECT_FALSE(guarded->programs.front().assignments[0].parameters.pan_offset);
    }
    setup.performances.front() = chorus;
    setup.performances.front().native_multiple_output_switch = 1U;
    const auto separate = a_series::plan_import(input);
    ASSERT_TRUE(separate);
    ASSERT_EQ(separate->programs.front().assignments.size(), 1U);
    EXPECT_FALSE(separate->programs.front().assignments[0].parameters.pan_offset);

    // Each code uses the same Wave; the assignment carries the difference.
    constexpr std::array<std::int8_t, 15> ticks{-24, -21, -19, -15, -13, -9, -6, 0, 0, 3, 6, 8, 12, 14, 18};
    for (std::size_t i = 0; i < ticks.size(); ++i) {
        setup.performances.front() = chorus;
        setup.performances.front().voices[0].detune = static_cast<std::int8_t>(static_cast<int>(i) - 7);
        const auto measured = a_series::plan_import(input);
        ASSERT_TRUE(measured);
        ASSERT_EQ(measured->programs.front().assignments.size(), 2U);
        EXPECT_EQ(measured->programs.front().assignments[0].parameters.fine_tune_offset, ticks[i]) << i;
        EXPECT_EQ(measured->wave_data.size(), 1U);
    }
}

TEST(Tx16wASeries, ReadsTheLegacyMultipleOutputSwitchFromThePerformanceRecord) {
    std::array<std::byte, 5120> bank{};
    constexpr std::array signature{std::byte{'L'}, std::byte{'M'}, std::byte{'8'},
                                   std::byte{'9'}, std::byte{'5'}, std::byte{'3'}};
    std::ranges::copy(signature, bank.begin());
    constexpr std::size_t record = 16U + 146U;
    bank[record + 120U] = std::byte{'A'};
    bank[record + 140U] = std::byte{1};
    const auto decoded = decode_performance_file(bank);
    ASSERT_TRUE(decoded) << decoded.error().message;
    ASSERT_EQ(decoded->size(), 1U);
    EXPECT_EQ(decoded->front().slot, 1U);
    EXPECT_EQ(decoded->front().native_multiple_output_switch, 1U);
}
} // namespace
