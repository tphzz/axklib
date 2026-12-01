#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include <gtest/gtest.h>

#include "axklib/conversion/tx16w_to_a_series/plan.hpp"

namespace {
using namespace axk::tx16w;

TEST(Tx16wASeries, StockPianoTouchPreservesMeasuredLevelsAndRejectsUnknownOwners) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.voices = {{0, "PIANO", {{0, 0x48, 0x50, 0, {}}}}};
    setup.timbres = {{0, "PIANO", 0, 0x4e, 99, 1}};
    setup.performances.emplace_back().name = "PIANO";
    auto &t = setup.timbres.front();
    t.velocity_curve = {25, 65, 4, 90, 99, 0};
    t.tune = -6;
    t.aeg = {50, 0, 99, 22, 28, 53};
    for (const auto &[native, target] : std::array{std::pair{99, 127}, std::pair{95, 117}}) {
        t.volume = static_cast<std::uint8_t>(native);
        const auto plan = a_series::plan_import(input);
        ASSERT_TRUE(plan);
        ASSERT_EQ(plan->samples.size(), 1U);
        const auto &p = plan->samples.front().parameters;
        EXPECT_EQ(p.level, target);
        EXPECT_EQ(p.velocity_sensitivity, 109);
        EXPECT_EQ(p.velocity_low_limit, 5);
        EXPECT_EQ(p.velocity_offset, 4);
        EXPECT_TRUE(std::ranges::any_of(plan->notices, [](const auto &n) {
            return n.source_parameter == "timbre_velocity_curve" &&
                   n.disposition == a_series::MappingDisposition::approximated;
        }));
    }
    const auto unmapped = [&] {
        const auto plan = a_series::plan_import(input);
        ASSERT_TRUE(plan);
        ASSERT_EQ(plan->samples.size(), 1U);
        EXPECT_FALSE(plan->samples.front().parameters.velocity_sensitivity);
    };
    t.volume = 98;
    unmapped();
    t.volume = 99;
    ++t.velocity_curve[2];
    unmapped();
    --t.velocity_curve[2];
    t.aeg.attack_rate = 30;
    unmapped();
    t.aeg.attack_rate = 99;
    t.native_lfo[2] = 1;
    unmapped();
    t.native_lfo[2] = 0;
    setup.filter_entries.front() = FilterEntry::non_reference;
    unmapped();
    setup.filter_entries.front() = FilterEntry::reference;
    setup.performances.front().voices.front().detune = 1;
    unmapped();
    setup.performances.front().voices.front().detune = 0;
    setup.voices.front().regions.front().fade = 1;
    unmapped();
}

TEST(Tx16wASeries, StockPianoTouchSeparatesNeutralAndDetunedProgramsWithoutDuplicatingWaveData) {
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.voices = {{0, "PIANO", {{0, 0x48, 0x50, 0, {}}, {1, 0x51, 0x56, 0, {}}}}};
    setup.timbres = {{0, "PIANO", 0, 0x4e, 95, 1}, {1, "OTHER", 0, 0x55, 98, 1}};
    for (auto &t : setup.timbres)
        t.velocity_curve = {25, 65, 4, 90, 99, 0};
    Performance dry;
    dry.bank_layout = NativeSetupLayout::legacy;
    dry.name = "GRAND";
    dry.voices.fill({16, 0, 0, 3, 99, 0, 0});
    auto unsafe = dry;
    unsafe.slot = 1;
    unsafe.name = "DETUNED";
    unsafe.voices.front().detune = 1;
    auto also_dry = dry;
    also_dry.slot = 2;
    also_dry.name = "GRAND 2";
    setup.performances = {dry, unsafe, also_dry};

    const auto plan = a_series::plan_import(input);
    ASSERT_TRUE(plan);
    ASSERT_EQ(plan->wave_data.size(), 1U);
    ASSERT_EQ(plan->sample_banks.size(), 2U);
    ASSERT_EQ(plan->samples.size(), 4U);
    ASSERT_EQ(plan->programs.size(), 3U);
    const auto bank_for = [&](std::size_t i) -> const auto & {
        const auto &bank_name = plan->programs[i].assignments.front().target_name;
        return *std::ranges::find(plan->sample_banks, bank_name, &axk::SampleBankSpec::name);
    };
    const auto sample_for = [&](const auto &bank, std::size_t i) -> const auto & {
        return *std::ranges::find(plan->samples, bank.member_samples.at(i), &axk::SampleSpec::name);
    };
    const auto &flat = bank_for(1);
    const auto &touch = bank_for(0);
    EXPECT_NE(flat.name, touch.name);
    EXPECT_EQ(touch.name, bank_for(2).name);
    EXPECT_FALSE(sample_for(flat, 0).parameters.velocity_sensitivity);
    EXPECT_EQ(sample_for(touch, 0).parameters.velocity_sensitivity, 109);
    EXPECT_EQ(sample_for(touch, 0).parameters.level, 117);
    EXPECT_EQ(sample_for(flat, 0).waveform_id, sample_for(touch, 0).waveform_id);
    EXPECT_FALSE(sample_for(touch, 1).parameters.velocity_sensitivity);
    EXPECT_NE(sample_for(flat, 1).name, sample_for(touch, 1).name);
    EXPECT_TRUE(std::ranges::any_of(plan->notices, [&](const auto &n) {
        return n.target_object == sample_for(touch, 1).name && n.source_parameter == "timbre_volume" &&
               n.disposition == a_series::MappingDisposition::omitted;
    }));

    setup.performances.front().native_multiple_output_switch = 1;
    setup.performances.back().native_controls[4] = 4;
    const auto no_owner = a_series::plan_import(input);
    ASSERT_TRUE(no_owner);
    EXPECT_EQ(no_owner->sample_banks.size(), 1U);
}

} // namespace
