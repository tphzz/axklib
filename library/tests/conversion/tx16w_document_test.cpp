#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/conversion/tx16w_to_a_series/plan.hpp"
#include "axklib/conversion/tx16w_to_a_series/profile.hpp"
#include "axklib/writer.hpp"

namespace {
TEST(Tx16wASeries, QualifiesStockPerformanceGainWithoutChangingSharedSampleLevel) {
    using namespace axk::tx16w;
    Inspection input;
    input.waves.push_back({{"TONE.W01", 32'000U, 2U, 0U, false, {}, {}, {}, {}, {}}, {0, 16}, {}});
    auto &setup = input.setups.emplace_back();
    setup.waves = {{0, "TONE"}};
    setup.timbres = {{0, "TONE", 0, 0x4e, 90}};
    setup.voices = {{0, "MAIN", {{0, 0x4e, 0x4e, 0, {}}}}, {1, "OTHER", {{0, 0x4e, 0x4e, 0, {}}}}};
    auto &p = setup.performances.emplace_back();
    p.name = "GAIN";
    p.bank_layout = setup.layout;
    p.voices.fill({16, 0, 0, 3, 99, 0, 0});
    const auto neutral = a_series::plan_import(input);
    ASSERT_TRUE(neutral);
    ASSERT_EQ(neutral->programs.front().assignments.size(), 1U);
    EXPECT_FALSE(neutral->programs.front().assignments.front().parameters.output1_level_offset);
    for (const auto [volume, offset] :
         std::array<std::array<int, 2>, 5>{{{75, -61}, {90, -20}, {92, -15}, {95, -8}, {98, 0}}}) {
        p.voices[0].volume = static_cast<std::uint8_t>(volume);
        const auto plan = a_series::plan_import(input);
        ASSERT_TRUE(plan);
        ASSERT_EQ(plan->programs.front().assignments.size(), 1U);
        const auto &row = plan->programs.front().assignments.front().parameters;
        EXPECT_EQ(row.output1_level_offset, offset) << volume;
        EXPECT_FALSE(row.level_offset);
        EXPECT_EQ(plan->samples.front().parameters.level, neutral->samples.front().parameters.level);
        EXPECT_EQ(plan->wave_data.size(), neutral->wave_data.size());
    }

    p.voices[0].volume = 95U;
    const auto linked = p.voices;
    const auto expect_omitted = [&] {
        const auto r = a_series::plan_import(input);
        ASSERT_TRUE(r);
        EXPECT_FALSE(r->programs.front().assignments.front().parameters.output1_level_offset);
    };
    p.voices[1].voice_slot = 1U;
    expect_omitted();
    p.voices = linked;
    p.voices[1].volume = 90U;
    expect_omitted();
    p.voices = linked;
    p.voices[0].volume = 89U;
    expect_omitted();
    p.voices = linked;
    p.voices[0].audio_output = 1U;
    expect_omitted();
    p.voices = linked;
    p.native_multiple_output_switch = 1U;
    expect_omitted();
    p.native_multiple_output_switch = 0U;

    p.voices.fill({16, 255, 255, 3, 99, 0, 0});
    p.voices[0] = linked[0];
    p.voices[1] = {16, 1, 1, 3, 92, 0, 0};
    const auto independent = a_series::plan_import(input);
    ASSERT_TRUE(independent);
    ASSERT_EQ(independent->programs.front().assignments.size(), 2U);
    EXPECT_EQ(independent->programs.front().assignments[0].parameters.output1_level_offset, -8);
    EXPECT_EQ(independent->programs.front().assignments[1].parameters.output1_level_offset, -15);

    p.voices.fill({16, 0, 0, 3, 99, 0, 0});
    for (auto &voice : std::span{p.voices}.subspan(8U))
        voice.alternative_group = 1U;
    p.voices[0].volume = 92U;
    p.voices[8].voice_slot = 1U;
    p.voices[8].volume = 92U;
    const auto expect_pair = [&](std::optional<int> lower, std::optional<int> upper) {
        const auto r = a_series::plan_import(input);
        ASSERT_TRUE(r);
        const auto &rows = r->programs.front().assignments;
        ASSERT_EQ(rows.size(), 2U);
        EXPECT_EQ(rows[0].parameters.output1_level_offset, lower);
        EXPECT_EQ(rows[1].parameters.output1_level_offset, upper);
    };
    expect_pair(std::nullopt, std::nullopt); // Both banks currently trigger on the same key.
    setup.voices[1].regions.front().low_key_number = 0x50U;
    setup.voices[1].regions.front().high_key_number = 0x50U;
    expect_pair(-17, -17);
    p.voices[8].volume = 85U; // No factory qualification for this linked level.
    expect_pair(-17, std::nullopt);
    p.native_multiple_output_switch = 1U;
    expect_pair(std::nullopt, std::nullopt);
}

std::vector<std::byte> file(std::size_t size) {
    std::vector<std::byte> bytes(size);
    std::size_t offset{};
    for (const auto c : std::string_view{"LM8953"})
        bytes[offset++] = static_cast<std::byte>(c);
    return bytes;
}
axk::filesystems::Entry entry(std::string name, std::vector<std::byte> bytes) {
    return {name, name, false, 0U, std::make_shared<axk::MemoryReader>(std::move(bytes))};
}
axk::native::SourceMember member(std::string id, std::vector<axk::filesystems::Entry> entries) {
    return {std::move(id),
            "Disk",
            std::make_shared<axk::MemoryReader>(std::vector<std::byte>{}),
            {{"fat", "FAT", std::move(entries)}}};
}
std::vector<std::byte> wave() {
    auto bytes = file(35U);
    bytes[22U] = std::byte{0xc9};
    bytes[23U] = std::byte{2};
    bytes[24U] = std::byte{2};
    bytes[32U] = std::byte{0x7f};
    bytes[33U] = std::byte{0xf0};
    bytes[34U] = std::byte{0x80};
    return bytes;
}

void put_name(std::vector<std::byte> &bytes, std::size_t offset, std::string_view name) {
    for (const auto c : name)
        bytes.at(offset++) = static_cast<std::byte>(c);
}

class Tx16wSourceSelection : public ::testing::Test {
  protected:
    void SetUp() override {
        path = std::filesystem::temp_directory_path() /
               (std::string{"axklib-tx16w-subset-"} + ::testing::UnitTest::GetInstance()->current_test_info()->name() +
                ".hds");
        const axk::HdsBuildManifest manifest{"1.0", 4U * 1024U * 1024U, {{"Disk", {{"Samples", {}, {}, {}, {}}}}}};
        ASSERT_TRUE(axk::write_hds_image(manifest, path, true));
        auto target = axk::FileReader::open(path);
        ASSERT_TRUE(target);
        request.destination = {"yamaha.a-series",
                               *target,
                               path,
                               {{"kind", "EXISTING_VOLUME"}, {"partitionIndex", 0}, {"volumeName", "Samples"}}};
        ASSERT_TRUE(registry.add(axk::tx16w::a_series::profile()));
    }
    void TearDown() override {
        request.destination.reader.reset();
        std::error_code error;
        std::filesystem::remove(path, error);
    }
    void open(std::vector<axk::native::SourceMember> members) {
        auto sources = axk::native::SourceSet::create(std::move(members));
        ASSERT_TRUE(sources);
        auto document = axk::tx16w::Document::open(*sources);
        ASSERT_TRUE(document) << document.error().message;
        request.source = *document;
    }
    void open_hierarchy(bool has_performances, bool named_missing_wave = true, bool shared_timbre = false,
                        bool confirmed_empty = false, std::vector<axk::filesystems::Entry> banks = {},
                        std::uint8_t filter_slot = 0U) {
        auto setup = file(1536U), voices = file(8704U), performances = file(5120U);
        put_name(setup, 0xf7U, "PIANO");
        if (named_missing_wave)
            put_name(setup, 0x107U, "ABSENT");
        else if (confirmed_empty)
            put_name(setup, 0x107U, "        ");
        for (std::size_t slot = 0; slot < 2U; ++slot) {
            const auto base = 16U + 146U * slot;
            put_name(voices, base + 0x86U, slot == 0U ? "Pno Voice" : "Str Voice");
            voices[base] = static_cast<std::byte>(slot);
            voices[base + 1U] = std::byte{36};
            voices[base + 2U] = std::byte{96};
            for (std::size_t region = 1; region < 32U; ++region)
                voices[base + region * 4U + 1U] = std::byte{0xff};
            const auto timbre = 0x1250U + 56U * slot;
            voices[timbre] = static_cast<std::byte>(slot);
            voices[timbre + 1U] = std::byte{76};
            voices[timbre + 2U] = static_cast<std::byte>(filter_slot);
            put_name(voices, timbre + 46U, slot == 0U ? "Pno Mid" : "Str Mid");
        }
        const auto orphan = 0x1250U + 56U * 2U;
        voices[orphan] = std::byte{6};
        put_name(voices, orphan + 46U, "Unused");
        if (shared_timbre) {
            constexpr auto source = 16U + 146U;
            constexpr auto target = source + 146U;
            std::copy_n(voices.begin() + source, 146U, voices.begin() + target);
            voices[target + 1U] = std::byte{97};
            voices[target + 2U] = std::byte{120};
        }
        std::vector<axk::filesystems::Entry> entries{entry("SET.S01", std::move(setup)),
                                                     entry("SET.V01", std::move(voices))};
        for (auto &bank : banks)
            entries.push_back(std::move(bank));
        if (has_performances) {
            for (std::size_t slot = 0U; slot < (shared_timbre ? 4U : 3U); ++slot) {
                const auto base = 16U + 146U * slot;
                constexpr std::string_view names[]{"Piano", "Piano 2", "Strings", "Strings Alt"};
                put_name(performances, base + 0x78U, names[slot]);
                std::fill_n(performances.begin() + static_cast<std::ptrdiff_t>(base + 18U), 16U, std::byte{0xff});
                performances[base + 18U] = slot < 2U ? std::byte{} : static_cast<std::byte>(slot - 1U);
                if (slot == 1U)
                    performances[base + 119U] = std::byte{2};
            }
            entries.push_back(entry("SET.U01", std::move(performances)));
        }
        open({member("one", std::move(entries)), member("two", {entry("PIANO.W01", wave())})});
    }
    std::string object_id(std::string_view name) const {
        const auto &objects = request.source->catalog().objects;
        const auto found = std::ranges::find(objects, name, &axk::native::ObjectSummary::name);
        return found == objects.end() ? std::string{} : found->id;
    }
    auto prepare() const { return registry.prepare("yamaha.tx16w-to-a-series", request); }
    axk::conversion::Request request;
    axk::conversion::Registry registry;
    std::filesystem::path path;
};
} // namespace

TEST_F(Tx16wSourceSelection, FilterZeroUsesOnlyItsMatchingBankInBothHierarchyRoutes) {
    const std::array<std::uint8_t, 31> reference{127, 0, 99, 9,  9, 99, 99, 99, 99, 99, 50, 50, 50, 50, 30, 0,
                                                 0,   4, 0,  60, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0};
    auto bank = file(2048U);
    std::ranges::transform(reference, bank.begin() + 16, [](auto b) { return static_cast<std::byte>(b); });
    auto different = bank;
    different[16] = std::byte{12};
    different[17] = std::byte{1};
    different[18] = std::byte{60};
    different[20] = std::byte{7};
    different[21] = std::byte{50};
    const auto check = [&](std::vector<axk::filesystems::Entry> banks, bool loss, std::uint8_t selector = 0U) {
        ASSERT_NO_FATAL_FAILURE(open_hierarchy(true, false, false, true, std::move(banks), selector));
        request.options = {{"mode", "HIERARCHY"}, {"sourceObjectIds", {object_id("Piano")}}};
        const auto prepared = prepare();
        ASSERT_TRUE(prepared);
        const auto &issues = (*prepared)->report().issues;
        EXPECT_EQ(std::ranges::count_if(issues,
                                        [&](const auto &i) {
                                            return i.code == "tx16w.timbre_filter_slot" &&
                                                   i.source_object == object_id("Pno Mid") &&
                                                   i.target_object == "Pno Mid" &&
                                                   i.impact == axk::conversion::Impact::loss;
                                        }),
                  loss ? 1 : 0);
        const auto &doc = dynamic_cast<const axk::tx16w::Document &>(*request.source);
        std::vector<axk::tx16w::SourceFile> files;
        for (const auto &f : doc.native_files()) {
            const auto bytes = doc.sources()->read(f.location);
            ASSERT_TRUE(bytes);
            files.push_back({f.location.entry_id, *bytes, f.location.member_id});
        }
        const auto inspection = axk::tx16w::inspect_files(files);
        ASSERT_TRUE(inspection) << inspection.error().message;
        const auto plan = axk::tx16w::a_series::plan_import(*inspection);
        ASSERT_TRUE(plan);
        EXPECT_EQ(std::ranges::count_if(plan->notices,
                                        [](const auto &n) {
                                            return n.source_parameter == "timbre_filter_slot" &&
                                                   n.source_object == "Pno Mid" && n.target_object == "Pno Mid" &&
                                                   n.disposition == axk::tx16w::a_series::MappingDisposition::omitted;
                                        }),
                  loss ? 1 : 0);
    };
    check({}, false);
    check({entry("OTHER.F01", different), entry("SET.F02", different)}, false);
    check({entry("set.f01", bank), entry("OTHER.F01", different)}, false);
    check({entry("set.f01", different)}, true);
    auto unfamiliar = bank;
    unfamiliar[18] = std::byte{0};
    check({entry("SET.F01", unfamiliar)}, true); // Type 127 alone does not establish the reference.
    bank.resize(1536);
    different.resize(1536);
    check({entry("set.f01", bank)}, false);
    check({entry("set.f01", different)}, true);
    check({entry("SET.F01", file(16U))}, true);
    check({entry("SET.F01", bank), entry("set.f01", different)}, true);
    std::copy_n(bank.begin() + 16, 31, different.begin() + 16 + 2 * 31);
    check({entry("SET.F01", different)}, false, 2U);
    check({entry("SET.F01", different), entry("set.f01", different)}, true, 2U);
    check({entry("SET.F02", different)}, true, 2U);
    auto altered = different;
    altered[16 + 2 * 31 + 4] = std::byte{};
    check({entry("SET.F01", altered)}, true, 2U);
    std::copy_n(bank.begin() + 16, 31, different.begin() + 16 + 4 * 31);
    check({entry("SET.F01", different)}, true, 4U); // This slot was not qualified in playback.
}

TEST_F(Tx16wSourceSelection, SelectAllUsesPlayableRootClosureAndKeepsUnreferencedTimbresBrowsable) {
    for (const bool named : {false, true}) {
        ASSERT_NO_FATAL_FAILURE(open_hierarchy(true, named));
        ASSERT_FALSE(object_id("Unused").empty());
        for (const auto fidelity : {axk::conversion::Fidelity::best, axk::conversion::Fidelity::strict}) {
            request.fidelity = fidelity;
            request.options = {{"mode", "HIERARCHY"}};
            const auto all = prepare();
            ASSERT_TRUE(all) << all.error().message;
            const auto &r = (*all)->report();
            EXPECT_FALSE(r.executable);
            EXPECT_TRUE(
                std::ranges::none_of(r.issues, [&](const auto &i) { return i.source_object == object_id("Unused"); }));
            const auto bad = std::ranges::find_if(r.issues, [&](const auto &i) {
                return i.source_object == object_id("Str Mid") && i.impact == axk::conversion::Impact::blocker;
            });
            ASSERT_NE(bad, r.issues.end());
            for (const auto token : {"Str Mid", "Wave slot 2", named ? "ABSENT.W02" : "not a confirmed empty slot",
                                     "Str Voice", "36..96", "Strings"})
                EXPECT_NE(bad->message.find(token), std::string::npos) << bad->message;
            request.options["sourceObjectIds"] = {object_id("Piano"), object_id("Piano 2"), object_id("Strings")};
            const auto explicit_all = prepare();
            ASSERT_TRUE(explicit_all);
            EXPECT_EQ((*explicit_all)->report().issues.size(), r.issues.size());
            EXPECT_EQ((*explicit_all)->report().actions.size(), r.actions.size());
        }
    }
}

TEST_F(Tx16wSourceSelection, ExactEmptySlotsOmitOnlyAffectedRootsAndNeverAuthorizeAnEmptyWrite) {
    for (bool performances : {false, true}) {
        ASSERT_NO_FATAL_FAILURE(open_hierarchy(performances, false, false, true));
        request.options = {{"mode", "HIERARCHY"}};
        request.fidelity = axk::conversion::Fidelity::best;
        const auto best = prepare();
        ASSERT_TRUE(best) << best.error().message;
        const auto &report = (*best)->report();
        EXPECT_TRUE(report.executable);
        const auto empty_root = object_id(performances ? "Strings" : "Str Voice");
        EXPECT_EQ(std::ranges::count(report.actions, empty_root, &axk::conversion::Action::source_object), 0);
        EXPECT_EQ(std::ranges::count_if(report.issues,
                                        [](const auto &i) {
                                            return i.code == "tx16w.empty_wave_region" &&
                                                   i.impact == axk::conversion::Impact::loss &&
                                                   i.message.find("36..96 (empty Wave slot 2)") != std::string::npos;
                                        }),
                  1);
        EXPECT_EQ(std::ranges::count_if(report.issues,
                                        [&](const auto &i) {
                                            return i.source_object == empty_root &&
                                                   i.code ==
                                                       (performances ? "tx16w.empty_performance" : "tx16w.empty_voice");
                                        }),
                  1);
        EXPECT_TRUE(std::ranges::any_of(report.issues, [](const auto &i) {
            return i.code == "tx16w.key_number" && i.impact == axk::conversion::Impact::representation;
        }));
        request.fidelity = axk::conversion::Fidelity::strict;
        auto strict = prepare();
        ASSERT_TRUE(strict);
        EXPECT_FALSE((*strict)->report().executable);
        EXPECT_TRUE(std::get<axk::conversion::ExistingImagePatches>((*strict)->output()).patches.empty());
        request.fidelity = axk::conversion::Fidelity::best;
        request.options["sourceObjectIds"] = {empty_root};
        auto empty = prepare();
        ASSERT_TRUE(empty);
        EXPECT_FALSE((*empty)->report().executable);
        EXPECT_TRUE((*empty)->report().actions.empty());
        EXPECT_TRUE(std::get<axk::conversion::ExistingImagePatches>((*empty)->output()).patches.empty());
    }
}

TEST_F(Tx16wSourceSelection, BlankLegacyVoiceOnlyResolvesToAConfirmedEmptyWave) {
    const auto run = [&](bool exact_empty, bool printable_name, bool duplicate) {
        auto setup = file(1536U), voices = file(8704U), performances = file(5120U);
        put_name(setup, 0xf7U, "PIANO");
        put_name(setup, 0x107U, exact_empty ? "        " : "TONE    ");
        constexpr std::size_t voice0 = 16U, voice5 = voice0 + 5U * 0x92U;
        put_name(voices, voice0 + 0x86U, "Audible");
        put_name(voices, voice5 + 0x86U, "          ");
        if (!printable_name)
            voices[voice5 + 0x86U] = std::byte{0x9c};
        for (const auto base : {voice0, voice5}) {
            voices[base] = base == voice0 ? std::byte{} : std::byte{39};
            voices[base + 1U] = std::byte{0x10};
            voices[base + 2U] = std::byte{0x8e};
            for (std::size_t region = 1U; region < 32U; ++region)
                voices[base + region * 4U + 1U] = std::byte{0xff};
        }
        voices[0x1250U + 1U] = std::byte{76};
        voices[0x1250U + 39U * 56U] = std::byte{1};
        put_name(voices, 0x1250U + 39U * 56U + 46U, "          ");
        put_name(performances, 16U + 0x78U, "Playable");
        std::fill_n(performances.begin() + 16U + 18U, 16U, std::byte{0xff});
        performances[16U + 18U] = std::byte{};
        performances[16U + 19U] = std::byte{5U};
        performances[16U + 2U] = std::byte{16U};
        std::vector members{member("one", {entry("SET.S01", std::move(setup)), entry("SET.V01", voices),
                                           entry("SET.U01", std::move(performances)), entry("PIANO.W01", wave()),
                                           entry("TONE.W02", wave())})};
        if (duplicate)
            members.push_back(member("two", {entry("SET.V01", voices)}));
        ASSERT_NO_FATAL_FAILURE(open(std::move(members)));
        request.fidelity = axk::conversion::Fidelity::best;
        request.options = {{"mode", "HIERARCHY"}, {"sourceObjectIds", {object_id("Playable")}}};
        const auto prepared = prepare();
        ASSERT_TRUE(prepared) << prepared.error().message;
        const auto &report = (*prepared)->report();
        const bool qualifies = exact_empty && printable_name && !duplicate;
        EXPECT_EQ(report.executable, qualifies);
        if (qualifies) {
            EXPECT_EQ(std::ranges::count_if(report.actions, [](const auto &a) { return a.kind == "sample"; }), 1);
            EXPECT_EQ(std::ranges::count_if(report.actions, [](const auto &a) { return a.kind == "sample-bank"; }), 1);
            EXPECT_EQ(std::ranges::count_if(report.issues,
                                            [](const auto &i) {
                                                return i.code == "tx16w.empty_wave_region" &&
                                                       i.impact == axk::conversion::Impact::loss;
                                            }),
                      1);
        }
    };
    run(true, true, false);
    run(false, true, false);
    run(true, false, false);
    run(true, true, true);
}

TEST_F(Tx16wSourceSelection, SelectedPerformancesShareDependenciesAndExcludeAnUnrelatedMissingWave) {
    ASSERT_NO_FATAL_FAILURE(open_hierarchy(true));
    const auto piano = object_id("Piano"), layered = object_id("Piano 2"), strings = object_id("Strings");
    ASSERT_FALSE(piano.empty());
    ASSERT_FALSE(layered.empty());
    ASSERT_FALSE(strings.empty());
    request.options = {{"mode", "HIERARCHY"}};
    const auto whole = prepare();
    ASSERT_TRUE(whole) << whole.error().message;
    EXPECT_FALSE((*whole)->report().executable);
    request.options["sourceObjectIds"] = {piano, layered};
    const auto subset = prepare();
    ASSERT_TRUE(subset) << subset.error().message;
    const auto &report = (*subset)->report();
    ASSERT_TRUE(report.executable);
    ASSERT_EQ(report.actions.size(), 5U);
    EXPECT_EQ(std::ranges::count(report.source_objects, true, &axk::conversion::SourceObject::selectable), 3);
    for (const auto &id : {piano, layered}) {
        const auto root = std::ranges::find(report.source_objects, id, &axk::conversion::SourceObject::id);
        ASSERT_NE(root, report.source_objects.end());
        EXPECT_TRUE(root->selectable);
        EXPECT_EQ(root->dependencies, (std::vector<std::string>{object_id("Pno Voice")}));
    }
    const auto dependency =
        std::ranges::find(report.source_objects, object_id("Pno Voice"), &axk::conversion::SourceObject::id);
    ASSERT_NE(dependency, report.source_objects.end());
    EXPECT_FALSE(dependency->selectable);
    EXPECT_EQ(dependency->dependencies, (std::vector<std::string>{object_id("Pno Mid")}));
    for (const auto &id : {piano, layered, object_id("Pno Voice"), object_id("Pno Mid"), object_id("PIANO.W01")})
        EXPECT_EQ(std::ranges::count(report.actions, id, &axk::conversion::Action::source_object), 1);
    request.options["sourceObjectIds"] = {strings};
    const auto blocked = prepare();
    ASSERT_TRUE(blocked) << blocked.error().message;
    EXPECT_FALSE((*blocked)->report().executable);
    const auto &issues = (*blocked)->report().issues;
    EXPECT_EQ(std::ranges::count_if(issues,
                                    [&](const auto &issue) {
                                        return issue.source_object == object_id("Str Mid") &&
                                               issue.impact == axk::conversion::Impact::blocker;
                                    }),
              1);
    const auto owned = std::ranges::find(issues, object_id("Str Mid"), &axk::conversion::Issue::source_object);
    ASSERT_NE(owned, issues.end());
    EXPECT_NE(owned->message.find("required by Strings, Disk 1:"), std::string::npos);
    EXPECT_TRUE(std::get<axk::conversion::ExistingImagePatches>((*blocked)->output()).patches.empty());
}

TEST_F(Tx16wSourceSelection, TrailingUnusedLegacyAssignmentsCannotBlockAnAudibleProgram) {
    const auto run = [&](std::byte tail, bool active_after_first_unused, bool invalid_prefix, bool qualifies) {
        auto setup = file(1536U), voices = file(8704U), performances = file(5120U);
        put_name(setup, 0xf7U, "PIANO");
        put_name(voices, 16U + 0x86U, "Audible Voice");
        voices[17U] = std::byte{16};
        voices[18U] = std::byte{142};
        for (std::size_t region = 1U; region < 32U; ++region)
            voices[16U + region * 4U + 1U] = std::byte{0xff};
        voices[0x1251U] = std::byte{76};
        put_name(performances, 16U + 0x78U, "Layered");
        performances[16U] = std::byte{0x0f};
        performances[17U] = std::byte{0xfe};
        performances[16U + 18U + 13U] = std::byte{5};
        performances[16U + 34U] = invalid_prefix ? std::byte{254} : std::byte{};
        std::fill_n(performances.begin() + 16U + 34U + 12U, 4U, tail);
        if (active_after_first_unused)
            performances[16U + 34U + 13U] = std::byte{1};
        ASSERT_NO_FATAL_FAILURE(
            open({member("one", {entry("SET.S01", std::move(setup)), entry("SET.V01", std::move(voices)),
                                 entry("SET.U01", std::move(performances)), entry("PIANO.W01", wave())})}));
        request.fidelity = axk::conversion::Fidelity::best;
        request.options = {{"mode", "HIERARCHY"}, {"sourceObjectIds", {object_id("Layered")}}};
        const auto prepared = prepare();
        ASSERT_TRUE(prepared) << prepared.error().message;
        const auto &report = (*prepared)->report();
        EXPECT_EQ(report.executable, qualifies);
        if (qualifies) {
            EXPECT_EQ(std::ranges::count_if(report.actions, [](const auto &a) { return a.kind == "program"; }), 1);
            EXPECT_EQ(std::ranges::count_if(report.actions, [](const auto &a) { return a.kind == "sample-bank"; }), 1);
        }
    };
    run(std::byte{255}, false, false, true);
    run(std::byte{255}, true, false, false);
    run(std::byte{255}, false, true, false);
    run(std::byte{254}, false, false, false);
}

TEST_F(Tx16wSourceSelection, LinkedCenteredPairsUseOnlyTheTwoNativeLeaderSlots) {
    const auto run = [&](std::size_t altered, std::byte byte, bool qualified) {
        auto setup = file(1536U), voices = file(8704U), performances = file(5120U);
        put_name(setup, 0xf7U, "PIANO");
        put_name(performances, 16U + 120U, "Split");
        for (std::size_t i = 0; i < 16U; ++i) {
            performances[16U + 2U + i] = std::byte{16};
            performances[16U + 18U + i] = std::byte{5}; // Unloaded follower.
            performances[16U + 34U + i] = static_cast<std::byte>(i / 8U);
            performances[16U + 50U + i] = std::byte{3};
            performances[16U + 66U + i] = std::byte{99};
        }
        performances[16U + 18U] = std::byte{0};
        performances[16U + 26U] = std::byte{1};
        performances[16U + 66U] = std::byte{92};
        performances[16U + altered] = byte;
        for (std::size_t slot = 0; slot < 2U; ++slot) {
            const auto base = 16U + 146U * slot;
            put_name(voices, base + 0x86U, slot == 0U ? "Lower" : "Upper");
            voices[base + 1U] = slot == 0U ? std::byte{16} : std::byte{78};
            voices[base + 2U] = slot == 0U ? std::byte{77} : std::byte{142};
            for (std::size_t region = 1; region < 32U; ++region)
                voices[base + region * 4U + 1U] = std::byte{0xff};
        }
        put_name(voices, 0x1250U + 46U, "Carrier");
        voices[0x1251U] = std::byte{76};
        ASSERT_NO_FATAL_FAILURE(
            open({member("one", {entry("SET.S01", std::move(setup)), entry("SET.V01", std::move(voices)),
                                 entry("SET.U01", std::move(performances)), entry("PIANO.W01", wave())})}));
        std::vector<std::string> refs;
        for (const auto &r : request.source->catalog().relationships)
            if (r.type == "performance-voice")
                refs.push_back(r.native_reference);
        request.options = {{"mode", "HIERARCHY"}, {"sourceObjectIds", {object_id("Split")}}};
        const auto prepared = prepare();
        ASSERT_TRUE(prepared) << prepared.error().message;
        EXPECT_EQ((*prepared)->report().executable, qualified);
        if (qualified)
            EXPECT_EQ(refs, (std::vector<std::string>{"0", "8"}));
    };
    run(0U, std::byte{}, true);
    run(19U, std::byte{6}, false);
    run(50U, std::byte{1}, false);
    run(119U, std::byte{1}, false);
}

TEST_F(Tx16wSourceSelection, SharedBrokenTimbreNamesOneActualSelectedVoiceOccurrenceAndRegion) {
    ASSERT_NO_FATAL_FAILURE(open_hierarchy(true, false, true));
    for (bool both : {true, false}) {
        request.options = {{"mode", "HIERARCHY"}, {"sourceObjectIds", {object_id("Strings Alt")}}};
        if (both)
            request.options["sourceObjectIds"].push_back(object_id("Strings"));
        const auto prepared = prepare();
        ASSERT_TRUE(prepared);
        const auto &issues = (*prepared)->report().issues;
        const auto bad = [&](const auto &issue) {
            return issue.source_object == object_id("Str Mid") && issue.impact == axk::conversion::Impact::blocker;
        };
        ASSERT_EQ(std::ranges::count_if(issues, bad), 1);
        const auto &message = std::ranges::find_if(issues, bad)->message;
        EXPECT_NE(message.find(both ? "example: required by Strings," : "example: required by Strings Alt,"),
                  std::string::npos);
        EXPECT_NE(message.find(both ? "/ voice 2, native keys 36..96" : "/ voice 3, native keys 97..120"),
                  std::string::npos)
            << message;
        EXPECT_EQ(message.find(both ? "97..120" : "36..96"), std::string::npos);
    }
}

TEST_F(Tx16wSourceSelection, ReportsOmittedPitchModulationOnlyForItsSelectedPerformance) {
    ASSERT_NO_FATAL_FAILURE(open_hierarchy(true));
    for (const bool active : {false, true}) {
        const auto selected = object_id(active ? "Piano 2" : "Piano");
        request.options = {{"mode", "HIERARCHY"}, {"sourceObjectIds", {selected}}};
        const auto plan = prepare();
        ASSERT_TRUE(plan);
        const auto &report = (*plan)->report();
        EXPECT_TRUE(report.executable);
        const auto is_pmd = [](const auto &i) { return i.code == "tx16w.performance_pitch_modulation"; };
        EXPECT_EQ(std::ranges::count_if(report.issues, is_pmd), active ? 1 : 0);
        if (active) {
            const auto issue = std::ranges::find_if(report.issues, is_pmd);
            ASSERT_NE(issue, report.issues.end());
            EXPECT_EQ(issue->source_object, selected);
            EXPECT_EQ(issue->impact, axk::conversion::Impact::loss);
            EXPECT_NE(issue->message.find("PMD 2"), std::string::npos);
        }
    }
}

TEST_F(Tx16wSourceSelection, SelectsVoiceRootsOnlyWhenPerformanceFileIsAbsent) {
    ASSERT_NO_FATAL_FAILURE(open_hierarchy(true));
    request.options = {{"mode", "HIERARCHY"}, {"sourceObjectIds", {object_id("Pno Voice")}}};
    EXPECT_FALSE(prepare());
    ASSERT_NO_FATAL_FAILURE(open_hierarchy(false));
    const auto voice = object_id("Pno Voice");
    ASSERT_FALSE(voice.empty());
    request.options["sourceObjectIds"] = {voice};
    const auto subset = prepare();
    ASSERT_TRUE(subset) << subset.error().message;
    const auto &report = (*subset)->report();
    ASSERT_TRUE(report.executable);
    ASSERT_EQ(report.actions.size(), 4U);
    const auto program = std::ranges::find(report.actions, "program", &axk::conversion::Action::kind);
    ASSERT_NE(program, report.actions.end());
    EXPECT_EQ(program->source_object, voice);
}

TEST_F(Tx16wSourceSelection, SelectsWavesByOccurrenceAndRejectsInvalidExplicitSelections) {
    ASSERT_NO_FATAL_FAILURE(
        open({member("one", {entry("TONE.W01", wave())}), member("two", {entry("TONE.W01", wave())})}));
    const auto &objects = request.source->catalog().objects;
    ASSERT_EQ(objects.size(), 2U);
    ASSERT_NE(objects[0].id, objects[1].id);
    request.options = {{"mode", "WAVE_DATA_ONLY"}, {"sourceObjectIds", {objects[1].id}}};
    const auto subset = prepare();
    ASSERT_TRUE(subset) << subset.error().message;
    ASSERT_TRUE((*subset)->report().executable);
    ASSERT_EQ((*subset)->report().actions.size(), 1U);
    EXPECT_EQ((*subset)->report().actions.front().source_object, objects[1].id);
    const auto &selectable = (*subset)->report().source_objects;
    ASSERT_EQ(selectable.size(), 2U);
    EXPECT_TRUE(selectable[0].selectable);
    EXPECT_TRUE(selectable[1].selectable);
    EXPECT_EQ(selectable[0].name, selectable[1].name);
    EXPECT_NE(selectable[0].location, selectable[1].location);
    for (const auto &ids : std::vector<std::vector<std::string>>{{}, {"unknown"}, {objects[0].id, objects[0].id}}) {
        request.options["sourceObjectIds"] = ids;
        EXPECT_FALSE(prepare());
    }
    ASSERT_NO_FATAL_FAILURE(open_hierarchy(true));
    request.options["sourceObjectIds"] = {object_id("Piano")};
    EXPECT_FALSE(prepare());
}

TEST(Tx16wConversionDocument, KeepsOccurrencesAndDefersPcmMaterialization) {
    const auto sources = axk::native::SourceSet::create(
        {member("one", {entry("/TONE.W01", wave())}), member("two", {entry("/Folder/TONE.W01", wave())})});
    ASSERT_TRUE(sources);
    const auto document = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(document);
    const auto inspection = axk::tx16w::inspect_document(**document, axk::tx16w::ImportMode::wave_data_only);
    ASSERT_TRUE(inspection);
    ASSERT_EQ(inspection->waves.size(), 2U);
    EXPECT_TRUE(inspection->waves.front().pcm.empty());
    EXPECT_EQ(inspection->waves.front().name, "TONE.W01");
    EXPECT_EQ(inspection->waves.back().name, "TONE.W01");
    EXPECT_NE(inspection->wave_object_ids.front(), inspection->wave_object_ids.back());
    const auto plan = axk::tx16w::a_series::plan_import(*inspection, {}, axk::tx16w::ImportMode::wave_data_only);
    ASSERT_TRUE(plan);
    ASSERT_EQ(plan->wave_data.size(), 2U);
    EXPECT_EQ(plan->wave_data.front().name, "TONE");
    EXPECT_NE(plan->wave_data.front().name, plan->wave_data.back().name);
}

TEST(Tx16wConversionDocument, BlocksMissingCompanionsButAllowsWaveOnly) {
    const auto sources =
        axk::native::SourceSet::create({member("one", {entry("SET.S01", file(1536U)), entry("TONE.W01", wave())})});
    ASSERT_TRUE(sources);
    const auto document = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(document);
    for (const auto mode : {axk::tx16w::ImportMode::hierarchy, axk::tx16w::ImportMode::wave_data_only}) {
        const auto inspection = axk::tx16w::inspect_document(**document, mode);
        ASSERT_TRUE(inspection);
        const auto plan = axk::tx16w::a_series::plan_import(*inspection, {}, mode);
        ASSERT_TRUE(plan);
        EXPECT_EQ(std::ranges::any_of(plan->notices,
                                      [](const auto &notice) {
                                          return notice.disposition ==
                                                 axk::tx16w::a_series::MappingDisposition::blocked;
                                      }),
                  mode == axk::tx16w::ImportMode::hierarchy);
    }
}

TEST(Tx16wConversionDocument, PreparesReviewedPatchesWithoutChangingTheDestination) {
    const auto path = std::filesystem::temp_directory_path() / "axklib-native-conversion-destination.hds";
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } cleanup{path};
    const axk::HdsBuildManifest manifest{"1.0", 4U * 1024U * 1024U, {{"Disk", {{"Samples", {}, {}, {}, {}}}}}};
    ASSERT_TRUE(axk::write_hds_image(manifest, path, true));
    const auto target = axk::FileReader::open(path);
    ASSERT_TRUE(target);
    const auto sources = axk::native::SourceSet::create({member("one", {entry("/Folder/TONE.W01", wave())})});
    ASSERT_TRUE(sources);
    const auto document = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(document);
    axk::conversion::Registry registry;
    ASSERT_TRUE(registry.add(axk::tx16w::a_series::profile()));
    axk::conversion::Request request;
    request.source = *document;
    request.destination = {"yamaha.a-series",
                           *target,
                           path,
                           {{"kind", "EXISTING_VOLUME"}, {"partitionIndex", 0}, {"volumeName", "Samples"}}};
    request.options = {{"mode", "WAVE_DATA_ONLY"}};
    auto plan = registry.prepare("yamaha.tx16w-to-a-series", request);
    ASSERT_TRUE(plan) << plan.error().message;
    ASSERT_TRUE((*plan)->report().executable);
    ASSERT_EQ((*plan)->report().actions.size(), 1U);
    EXPECT_EQ((*plan)->report().actions.front().name, "TONE");
    EXPECT_EQ((*plan)->report().actions.front().source_object, (*document)->native_objects().front().id);
    const auto &patches = std::get<axk::conversion::ExistingImagePatches>((*plan)->output()).patches;
    EXPECT_FALSE(patches.empty());
    EXPECT_TRUE((*plan)->acknowledge({}));
    for (const auto &patch : patches) {
        std::vector<std::byte> actual(patch.original.size());
        ASSERT_TRUE((*target)->read_exact_at(patch.offset, actual));
        EXPECT_EQ(actual, patch.original);
    }
    request.fidelity = axk::conversion::Fidelity::strict;
    const auto strict = registry.prepare("yamaha.tx16w-to-a-series", request);
    ASSERT_TRUE(strict) << strict.error().message;
    EXPECT_FALSE((*strict)->report().executable);
    EXPECT_TRUE(std::get<axk::conversion::ExistingImagePatches>((*strict)->output()).patches.empty());
    request.options["extra"] = true;
    EXPECT_FALSE(registry.prepare("yamaha.tx16w-to-a-series", request));
}
