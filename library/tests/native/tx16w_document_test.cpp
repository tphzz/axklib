#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/formats/tx16w/codec.hpp"
#include "axklib/formats/tx16w/dependencies.hpp"
#include "axklib/formats/tx16w/document.hpp"

namespace {

void text(std::vector<std::byte> &bytes, std::size_t offset, std::string_view value) {
    for (std::size_t index = 0U; index < value.size(); ++index)
        bytes.at(offset + index) = static_cast<std::byte>(value[index]);
}

std::vector<std::byte> file(std::size_t size) {
    std::vector<std::byte> bytes(size);
    text(bytes, 0U, "LM8953");
    return bytes;
}

std::vector<std::byte> wave() {
    auto bytes = file(100000U);
    bytes[22U] = std::byte{0xc9};
    bytes[23U] = std::byte{2U};
    bytes[24U] = std::byte{2U};
    bytes[32U] = std::byte{0x7f};
    bytes[33U] = std::byte{0xf0};
    bytes[34U] = std::byte{0x80};
    return bytes;
}

class CountingReader final : public axk::RandomAccessReader {
  public:
    explicit CountingReader(std::vector<std::byte> bytes) : reader_(std::move(bytes)) {}
    void replace(std::vector<std::byte> bytes) { reader_ = axk::MemoryReader{std::move(bytes)}; }
    std::uint64_t size() const noexcept override { return reader_.size(); }
    axk::Result<void> read_exact_at(std::uint64_t offset, std::span<std::byte> bytes) const override {
        bytes_read += bytes.size();
        return reader_.read_exact_at(offset, bytes);
    }
    mutable std::size_t bytes_read{};

  private:
    axk::MemoryReader reader_;
};

axk::native::SourceMember member(std::string id, std::vector<axk::filesystems::Entry> entries) {
    return {std::move(id),
            "Disk",
            std::make_shared<axk::MemoryReader>(std::vector<std::byte>{}),
            {{"fat", "FAT", std::move(entries)}}};
}

axk::filesystems::Entry entry(std::string name, std::vector<std::byte> bytes) {
    return {name, name, false, 0U, std::make_shared<axk::MemoryReader>(std::move(bytes))};
}

} // namespace

TEST(Tx16wDocument, OnlyAShiftedLegacyLeaderOwnsTheLinkedVoiceWhenFollowersAreNeutral) {
    using Layout = axk::tx16w::NativeSetupLayout;
    axk::tx16w::Performance p;
    p.bank_layout = Layout::legacy;
    p.native_controls = {35, 0, 0, 1, 0, 0};
    p.voices.fill({16, 0, 0, 3, 99, 0, 0});
    p.voices.front().voice_slot = 2;
    for (const auto transpose : {std::int8_t{-12}, std::int8_t{12}}) {
        p.voices.front().transpose = transpose;
        const auto assignments = p.assignment_candidates(Layout::legacy);
        ASSERT_EQ(assignments.size(), 1U);
        EXPECT_EQ(assignments[0].voice_slot, 2U);
        EXPECT_EQ(assignments[0].transpose, transpose);
    }

    const auto count = [](const auto &r) { return r.assignment_candidates(Layout::legacy).size(); };
    auto cycling = p;
    cycling.voices[1].transpose = -12;
    EXPECT_EQ(count(cycling), 16U);
    auto independent = p;
    independent.voices[1].alternative_group = 1;
    EXPECT_EQ(count(independent), 16U);
    auto routed = p;
    routed.native_multiple_output_switch = 1;
    EXPECT_EQ(count(routed), 16U);
    auto unmeasured = p;
    unmeasured.voices.front().transpose = 5;
    EXPECT_EQ(count(unmeasured), 16U);
    auto other_controls = p;
    other_controls.native_controls[3] = 0;
    EXPECT_EQ(count(other_controls), 16U);
    EXPECT_EQ(p.assignment_candidates(Layout::version_0200).size(), 16U);
}

TEST(Tx16wDocument, NearbyFollowsOnlyTheSelectedRequirementsUntilComplete) {
    auto setup = file(1536U);
    text(setup, 0xf7U, "TONE");
    text(setup, 0x107U, "PAD");
    text(setup, 0x117U, "HELD");
    auto other = file(1536U);
    text(other, 0xf7U, "TONE");
    std::vector candidates{
        member("wrong", {entry("TONE.W01", wave()), entry("HELD.W03", wave())}),
        member("wave", {entry("TONE.W01", wave()), entry("PAD.W02", wave())}),
        member("damaged", {entry("TONE.W01", wave()), entry("PAD.W02", wave()), entry("BAD.W09", file(8U))}),
        member("setup", {entry("SET.S01", std::move(setup))}),
        member("elsewhere", {entry("OTHER.S01", std::move(other)), entry("OTHER.V01", file(8704U))})};
    std::vector selected{member("seed", {entry("SET.V01", file(8704U)), entry("HELD.W03", wave())})};
    const auto seed = axk::tx16w::Document::open(*axk::native::SourceSet::create(selected));
    ASSERT_TRUE(seed);
    for (unsigned order = 0U; order < 2U; ++order) {
        std::reverse(candidates.begin(), candidates.end());
        std::vector<std::shared_ptr<const axk::tx16w::Document>> documents;
        for (const auto &candidate : candidates) {
            const auto document = axk::tx16w::Document::open(*axk::native::SourceSet::create({candidate}));
            ASSERT_TRUE(document);
            documents.push_back(*document);
        }
        const auto group = axk::tx16w::detail::resolve_companions(**seed, selected, candidates, documents);
        ASSERT_TRUE(group) << group.error().message;
        EXPECT_EQ(group->member_ids, (std::vector<std::string>{"setup", "wave"}));
        EXPECT_TRUE(group->ambiguous_requirements.empty());
    }
}

TEST(Tx16wDocument, NearbyOrdersNumericRunsAroundSeedButNeverBreaksASupplierTie) {
    const std::vector<std::string> labels{"dir/Disk19.img", "Disk11.img", "Disk2.img", "Disk9.img"};
    EXPECT_EQ(axk::tx16w::detail::nearby_order("dir/Disk10.img", labels), (std::vector<std::size_t>{3U, 1U, 2U, 0U}));
    auto setup = file(1536U);
    text(setup, 0xf7U, "TONE");
    std::vector selected{member("seed", {entry("SET.S01", std::move(setup)), entry("SET.V01", file(8704U))})};
    selected.front().label = "Disk10.img";
    const auto seed = axk::tx16w::Document::open(*axk::native::SourceSet::create(selected));
    ASSERT_TRUE(seed);
    std::vector candidates{member("near", {entry("TONE.W01", wave())}), member("far", {entry("TONE.W01", wave())})};
    candidates.front().label = "Disk11.img";
    candidates.back().label = "Disk19.img";
    std::vector<std::shared_ptr<const axk::tx16w::Document>> documents;
    for (const auto &candidate : candidates) {
        const auto document = axk::tx16w::Document::open(*axk::native::SourceSet::create({candidate}));
        ASSERT_TRUE(document);
        documents.push_back(*document);
    }
    const auto result = axk::tx16w::detail::resolve_companions(**seed, selected, candidates, documents);
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_TRUE(result->member_ids.empty());
    EXPECT_EQ(result->ambiguous_requirements, (std::vector<std::string>{"TONE.W01"}));
}

TEST(Tx16wDocument, BrowsesWaveHeadersWithoutReadingPcmAndKeepsDuplicateOccurrences) {
    auto counted = std::make_shared<CountingReader>(wave());
    const auto sources = axk::native::SourceSet::create(
        {member("one", {{"wave", "TONE.W01", false, 0U, counted}}), member("two", {entry("TONE.W01", wave())})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_EQ((*opened)->native_objects().size(), 2U);
    EXPECT_EQ(counted->bytes_read, 32U);
    EXPECT_NE((*opened)->native_objects()[0U].id, (*opened)->native_objects()[1U].id);
    const auto decoded = (*opened)->read_wave((*opened)->native_objects().front().id);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded->pcm, (std::vector<std::int16_t>{32752, -32768}));
    EXPECT_EQ(counted->bytes_read, 67U);
    EXPECT_FALSE((*opened)->read_wave("missing"));
}

TEST(Tx16wDocument, SingleMemberDiscoveryDoesNotRepeatNativeHeaderReads) {
    auto counted = std::make_shared<CountingReader>(wave());
    const auto sources = axk::native::SourceSet::create({member("one", {{"wave", "TONE.W01", false, 0U, counted}})});
    ASSERT_TRUE(sources);
    axk::native::FormatRegistry registry;
    ASSERT_TRUE(registry.add(axk::tx16w::provider()));
    const auto opened = registry.open(*sources);
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_EQ(opened->documents.size(), 1U);
    EXPECT_EQ(counted->bytes_read, 38U);
}

TEST(Tx16wDocument, WaveDisplayNamesExcludePathsWithoutChangingSourceLocationsOrLazyReads) {
    for (const auto *path : {"Tone.W01", "/Tone.W01", "/Folder/Tone.W01", "Folder\\Tone.W01"}) {
        SCOPED_TRACE(path);
        auto counted = std::make_shared<CountingReader>(wave());
        const auto sources = axk::native::SourceSet::create({member("one", {{"wave", path, false, 0U, counted}})});
        ASSERT_TRUE(sources);
        const auto opened = axk::tx16w::Document::open(*sources);
        ASSERT_TRUE(opened) << opened.error().message;
        ASSERT_EQ((*opened)->native_objects().size(), 1U);
        const auto &object = (*opened)->native_objects().front();
        const auto *header = std::get_if<axk::tx16w::WaveHeader>(&object.value);
        ASSERT_NE(header, nullptr);
        EXPECT_EQ(header->name, "Tone.W01");
        EXPECT_EQ(header->native_slot, std::optional<std::uint8_t>{std::uint8_t{0U}});
        EXPECT_EQ((*opened)->catalog().objects.front().name, "Tone.W01");
        EXPECT_EQ((*opened)->catalog().nodes.back().name, "Tone.W01");
        EXPECT_EQ(object.id, "tx16w:3:one:3:fat:4:wave:0");
        EXPECT_EQ(object.location.member_id, "one");
        EXPECT_EQ(object.location.root_id, "fat");
        EXPECT_EQ(object.location.entry_id, "wave");
        EXPECT_EQ(object.location.offset, 0U);
        EXPECT_EQ(object.location.length, 100000U);
        EXPECT_EQ((*sources)->members().front().roots.front().entries.front().path, path);
        EXPECT_EQ(counted->bytes_read, 32U);
        const auto frames = (*opened)->read_wave_frames(object.id, 0U, 2U);
        ASSERT_TRUE(frames) << frames.error().message;
        EXPECT_EQ(*frames, (std::vector<std::int16_t>{32752, -32768}));
        const auto decoded = (*opened)->read_wave(object.id);
        ASSERT_TRUE(decoded) << decoded.error().message;
        EXPECT_EQ(decoded->name, header->name);
        EXPECT_EQ(decoded->source_member, "one");
        EXPECT_EQ(decoded->pcm, *frames);
    }
}

TEST(Tx16wDocument, PreservesEveryInitializedPerformanceSlotRegardlessOfNameOrContent) {
    auto performances = file(5120U);
    for (std::size_t slot = 0U; slot < 32U; ++slot)
        text(performances, 16U + slot * 146U + 0x78U, "init performance");
    performances[16U + 12U * 146U + 66U] = std::byte{99U};
    const auto sources = axk::native::SourceSet::create({member("one", {entry("/SET.U01", std::move(performances))})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_EQ((*opened)->native_objects().size(), 32U);
    ASSERT_EQ((*opened)->catalog().objects.size(), 32U);
    std::set<std::string> ids;
    for (std::size_t slot = 0U; slot < 32U; ++slot) {
        const auto &summary = (*opened)->catalog().objects[slot];
        EXPECT_EQ(summary.name, "init performance");
        EXPECT_TRUE(ids.insert(summary.id).second);
        const auto object = (*opened)->object(summary.id);
        ASSERT_TRUE(object);
        const auto *performance = std::get_if<axk::tx16w::Performance>(&(*object)->value);
        ASSERT_NE(performance, nullptr);
        EXPECT_EQ(performance->slot, static_cast<std::uint8_t>(slot));
        EXPECT_EQ(performance->name, summary.name);
        EXPECT_EQ(performance->voices.front().volume, static_cast<std::uint8_t>(slot == 12U ? 99U : 0U));
        EXPECT_EQ((*object)->location.entry_id, "/SET.U01");
        EXPECT_EQ((*object)->location.offset, 16U + slot * 146U);
        EXPECT_EQ((*object)->location.length, 146U);
    }
}

TEST(Tx16wDocument, KeepsAnUnmatchedSetupAndItsMissingNativeReferencesBrowseable) {
    auto setup = file(1536U);
    text(setup, 0xf0U + 7U, "MISSING");
    const auto sources = axk::native::SourceSet::create({member("one", {entry("SET.S01", std::move(setup))})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    EXPECT_EQ((*opened)->summary().completeness, axk::native::Completeness::incomplete);
    ASSERT_EQ((*opened)->native_objects().size(), 1U);
    EXPECT_TRUE(std::holds_alternative<axk::tx16w::NativeSetup>((*opened)->native_objects().front().value));
    EXPECT_TRUE(std::ranges::any_of((*opened)->catalog().relationships, [](const auto &relationship) {
        return relationship.type == "wave-reference" && relationship.resolution == axk::native::Resolution::missing;
    }));
    EXPECT_TRUE(std::ranges::none_of((*opened)->catalog().objects,
                                     [](const auto &object) { return object.type == "program"; }));
}

TEST(Tx16wDocument, DoesNotResolveIdenticalWaveFilesByContentOrMemberOrder) {
    auto setup = file(1536U);
    text(setup, 0xf0U + 7U, "TONE");
    const auto sources =
        axk::native::SourceSet::create({member("one", {entry("SET.S01", std::move(setup)), entry("/TONE.W01", wave())}),
                                        member("two", {entry("/Folder/TONE.W01", wave())})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    const auto &relationships = (*opened)->catalog().relationships;
    const auto reference = std::ranges::find(relationships, "wave-reference", &axk::native::Relationship::type);
    ASSERT_NE(reference, relationships.end());
    EXPECT_EQ(reference->resolution, axk::native::Resolution::ambiguous);
    EXPECT_FALSE(reference->target_id);
    ASSERT_EQ(reference->candidates.size(), 2U);
    EXPECT_NE(reference->candidates.front(), reference->candidates.back());
    for (const auto &id : reference->candidates) {
        const auto summary = std::ranges::find((*opened)->catalog().objects, id, &axk::native::ObjectSummary::id);
        ASSERT_NE(summary, (*opened)->catalog().objects.end());
        EXPECT_EQ(summary->name, "TONE.W01");
    }
}

TEST(Tx16wDocument, IgnoresExtensionOnlyMatchesAndReportsMalformedNativeFiles) {
    const auto false_sources =
        axk::native::SourceSet::create({member("one", {entry("TEXT.W01", std::vector<std::byte>(32U))})});
    ASSERT_TRUE(false_sources);
    axk::native::FormatRegistry registry;
    ASSERT_TRUE(registry.add(axk::tx16w::provider()));
    const auto unrecognized = registry.open(*false_sources);
    ASSERT_TRUE(unrecognized);
    EXPECT_TRUE(unrecognized->documents.empty());
    const auto malformed_sources = axk::native::SourceSet::create({member("one", {entry("BAD.W01", file(32U))})});
    ASSERT_TRUE(malformed_sources);
    const auto malformed = registry.open(*malformed_sources);
    ASSERT_TRUE(malformed);
    ASSERT_EQ(malformed->documents.size(), 1U);
    EXPECT_EQ(malformed->documents.front()->summary().completeness, axk::native::Completeness::invalid);
    EXPECT_FALSE(malformed->documents.front()->catalog().diagnostics.empty());
}

TEST(Tx16wDocument, DoesNotTreatAnEmptyVoiceCompanionAsAMissingFile) {
    const auto sources =
        axk::native::SourceSet::create({member("one", {entry("SET.S01", file(1536U)), entry("SET.V01", file(8704U))})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    EXPECT_EQ((*opened)->summary().completeness, axk::native::Completeness::complete);
}

TEST(Tx16wDocument, UnnamedReferencedTimbresKeepTheirRawNamesLocationsAndFileLocalIdentity) {
    auto voices = file(8704U);
    text(voices, 16U + 0x86U, "Voice");
    for (std::size_t region = 0U; region < 32U; ++region)
        voices[16U + region * 4U + 1U] = std::byte{0xff};
    voices[16U] = std::byte{61U};
    voices[17U] = std::byte{12U};
    voices[18U] = std::byte{142U};
    auto empty_timbre = voices;
    constexpr auto offset = 0x1250U + 61U * 56U;
    voices[offset + 1U] = std::byte{62U};
    text(voices, offset + 46U, "          ");
    const auto sources = axk::native::SourceSet::create(
        {member("one", {entry("FIRST.V01", std::move(voices)), entry("SECOND.V01", std::move(empty_timbre))})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened) << opened.error().message;
    const auto objects = (*opened)->native_objects();
    const auto timbre = std::ranges::find_if(
        objects, [](const auto &object) { return std::holds_alternative<axk::tx16w::Timbre>(object.value); });
    ASSERT_NE(timbre, objects.end());
    EXPECT_TRUE(std::get<axk::tx16w::Timbre>(timbre->value).name.empty());
    EXPECT_EQ(std::get<axk::tx16w::Timbre>(timbre->value).slot, 61U);
    EXPECT_EQ(timbre->location.entry_id, "FIRST.V01");
    EXPECT_EQ(timbre->location.offset, offset);
    EXPECT_EQ(timbre->location.length, 56U);
    const auto &catalog = (*opened)->catalog();
    const auto summary = std::ranges::find(catalog.objects, timbre->id, &axk::native::ObjectSummary::id);
    ASSERT_NE(summary, catalog.objects.end());
    EXPECT_EQ(summary->name, "Timbre 62");
    EXPECT_EQ(std::ranges::count_if(catalog.relationships,
                                    [](const auto &link) {
                                        return link.type == "region-timbre" &&
                                               link.resolution == axk::native::Resolution::resolved;
                                    }),
              1);
    EXPECT_EQ(std::ranges::count_if(catalog.relationships,
                                    [](const auto &link) {
                                        return link.type == "region-timbre" &&
                                               link.resolution == axk::native::Resolution::missing;
                                    }),
              1);
}

TEST(Tx16wDocument, ResolvesAnExtendedUnnamedVoiceOnlyAsAnExactSilentCopy) {
    constexpr std::size_t first = 16U, second = first + 0x92U, root = 0x2e50U;
    auto setup = file(1536U);
    auto voices = file(15360U);
    auto performances = file(5120U);
    for (auto *bytes : {&setup, &voices, &performances})
        text(*bytes, 7U, "0200");
    text(setup, 0xf9U, "        ");
    voices[first + 1U] = std::byte{0x2e};
    voices[first + 2U] = std::byte{0x8e};
    for (std::size_t i = 1U; i < 32U; ++i)
        voices[first + 4U * i + 1U] = std::byte{0xff};
    std::copy_n(voices.begin() + first, 0x92U, voices.begin() + second);
    text(voices, first + 0x86U, "Timp.     ");
    text(voices, second + 0x86U, "          ");
    for (const auto off : {root, root + 64U}) {
        voices[off] = std::byte{0x13};
        voices[off + 1U] = std::byte{0xaa};
    }
    text(voices, 0x1250U + 46U, "Timbre");
    voices[0x1251U] = std::byte{0x36};
    text(performances, first + 0x78U, "Performance");
    std::fill_n(performances.begin() + first + 18U, 16U, std::byte{1U});

    for (const auto *case_name :
         {"exact", "named-wave", "damaged-empty", "other-root", "other-region", "legacy-performance", "not-selected",
          "ambiguous-setup", "multi-exact", "multi-named-wave", "multi-damaged-empty", "multi-faded", "multi-overlap",
          "multi-other-root", "multi-unpopulated"}) {
        SCOPED_TRACE(case_name);
        const std::string_view scenario{case_name};
        auto s = setup;
        auto v = voices;
        auto u = performances;
        const bool multi = scenario.starts_with("multi-");
        if (multi) {
            v[first + 2U] = v[second + 2U] = std::byte{0x3e};
            for (std::size_t i = 1U; i <= 6U; ++i) {
                const auto low = 0x40U + (i - 1U) * 4U;
                for (const auto voice : {first, second}) {
                    v[voice + 4U * i] = static_cast<std::byte>(i);
                    v[voice + 4U * i + 1U] = static_cast<std::byte>(low);
                    v[voice + 4U * i + 2U] = static_cast<std::byte>(low + 2U);
                    v[root + (voice == second ? 64U : 0U) + 2U * i + 1U] = static_cast<std::byte>(i);
                }
                v[0x1250U + 56U * i] = static_cast<std::byte>(i);
                text(s, 0xf9U + 16U * i, "        ");
            }
        }
        if (scenario == "multi-named-wave")
            text(s, 0xf9U + 16U * 6U, "TONE");
        if (scenario == "multi-damaged-empty")
            s[0xf9U + 16U * 6U + 8U] = std::byte{1U};
        if (scenario == "multi-faded")
            v[first + 27U] = v[second + 27U] = std::byte{1U};
        if (scenario == "multi-overlap")
            v[first + 25U] = v[second + 25U] = std::byte{0x50};
        if (scenario == "multi-other-root")
            v[root + 64U + 13U] = std::byte{0xf0};
        if (scenario == "multi-unpopulated")
            v[0x1250U + 56U * 6U] = std::byte{};
        if (scenario == "named-wave")
            text(s, 0xf9U, "TONE");
        if (scenario == "damaged-empty")
            s[0xf9U + 8U] = std::byte{1U};
        if (scenario == "other-root")
            v[root + 65U] = std::byte{0xa9};
        if (scenario == "other-region")
            v[second + 1U] = std::byte{0x30};
        if (scenario == "legacy-performance")
            std::fill_n(u.begin() + 7U, 4U, std::byte{});
        if (scenario == "not-selected")
            std::fill_n(u.begin() + first + 18U, 16U, std::byte{});
        std::vector<axk::native::SourceMember> disks{
            member("one", {entry("SET.S01", std::move(s)), entry("SET.V01", std::move(v)),
                           entry("SET.U01", std::move(u)), entry("TONE.W01", wave())})};
        if (scenario == "ambiguous-setup")
            disks.push_back(member("two", {entry("SET.S01", setup)}));
        const auto sources = axk::native::SourceSet::create(std::move(disks));
        ASSERT_TRUE(sources);
        const auto opened = axk::tx16w::Document::open(*sources);
        ASSERT_TRUE(opened);
        const auto &doc = **opened;
        const auto blank = std::ranges::find_if(doc.native_objects(), [](const auto &object) {
            const auto *voice = std::get_if<axk::tx16w::Voice>(&object.value);
            return voice && voice->slot == 1U;
        });
        const auto expected = scenario == "exact" || scenario == "multi-exact";
        EXPECT_EQ(blank != doc.native_objects().end(), expected);
        if (expected && blank != doc.native_objects().end()) {
            const auto &regions = std::get<axk::tx16w::Voice>(blank->value).regions;
            ASSERT_EQ(regions.size(), multi ? 7U : 1U);
            if (multi) {
                EXPECT_EQ(regions.back().timbre_slot, 6U);
                EXPECT_EQ(regions.back().original_pitch, std::optional<std::uint16_t>{std::uint16_t{6U}});
            }
            const auto &region = std::get<axk::tx16w::Voice>(blank->value).regions.front();
            EXPECT_EQ(region.original_pitch, std::optional<std::uint16_t>{std::uint16_t{0x13aaU}});
            EXPECT_EQ(blank->location.offset, second);
            EXPECT_EQ(std::ranges::count_if(
                          doc.catalog().relationships,
                          [&](const auto &r) { return r.type == "performance-voice" && r.target_id == blank->id; }),
                      16);
        }
    }
}

TEST(Tx16wDocument, WarningsAndInternalReferencesDoNotImplyMissingMedia) {
    auto voices = file(8704U);
    text(voices, 0x1250U + 46U, "Timbre");
    voices[0x1250U] = std::byte{63U};
    const auto sources = axk::native::SourceSet::create(
        {member("one", {entry("SET.S01", file(1536U)), entry("SET.V01", std::move(voices)), entry("SET.F01", file(32U)),
                        entry("TONE.W01", wave())})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    EXPECT_EQ((*opened)->summary().completeness, axk::native::Completeness::complete);
    EXPECT_FALSE((*opened)->catalog().diagnostics.empty());
    EXPECT_TRUE((*opened)->summary().source_requirements.empty());
    EXPECT_TRUE(std::ranges::any_of((*opened)->catalog().relationships, [](const auto &relationship) {
        return relationship.type == "timbre-wave" && relationship.resolution == axk::native::Resolution::missing;
    }));
}

TEST(Tx16wDocument, ReportsPresentUnsupportedWaveSeparatelyFromMissingCompanions) {
    auto setup = file(1536U);
    text(setup, 0xf0U + 7U, "TONE");
    auto compressed = std::vector<std::byte>(32U);
    text(compressed, 0U, "FORM");
    text(compressed, 8U, "AIFC");
    const auto sources = axk::native::SourceSet::create(
        {member("one", {entry("SET.S01", std::move(setup)), entry("SET.V01", file(8704U)),
                        entry("TONE.C01", std::move(compressed))})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    EXPECT_EQ((*opened)->summary().completeness, axk::native::Completeness::incomplete);
    ASSERT_EQ((*opened)->summary().source_requirements.size(), 1U);
    EXPECT_EQ((*opened)->summary().source_requirements.front().state, axk::native::DependencyState::unsupported);
    EXPECT_EQ((*opened)->summary().source_requirements.front().name, "TONE.W01");
    EXPECT_TRUE(std::ranges::any_of((*opened)->catalog().objects, [](const auto &object) {
        return object.name == "TONE.C01" && object.type == "native-file";
    }));
}

TEST(Tx16wDocument, DiscoveryGroupsOnlyUniqueCompanionsAndKeepsIndependentSetupsSeparate) {
    auto first = file(1536U);
    text(first, 0xf0U + 7U, "TONE");
    const auto sources = axk::native::SourceSet::create(
        {member("one", {entry("TONE.W01", wave()), entry("NOTES.S01", std::vector<std::byte>(32U))}),
         member("two", {entry("SET.S01", std::move(first)), entry("SET.V01", file(8704U))}),
         member("three", {entry("SET.S01", file(1536U)), entry("SET.V01", file(8704U))})});
    ASSERT_TRUE(sources);
    axk::native::FormatRegistry registry;
    ASSERT_TRUE(registry.add(axk::tx16w::provider()));
    const auto opened = registry.open(*sources);
    ASSERT_TRUE(opened);
    ASSERT_EQ(opened->documents.size(), 2U);
    const auto &joined = opened->documents.front();
    EXPECT_EQ(joined->summary().id, "tx16w-one");
    EXPECT_EQ(joined->sources(), *sources);
    EXPECT_EQ(joined->catalog().objects.size(), 2U);
    EXPECT_EQ(joined->summary().completeness, axk::native::Completeness::complete);
    EXPECT_EQ(opened->documents.back()->summary().id, "tx16w-three");
}

TEST(Tx16wDocument, UnsupportedAudioDoesNotResolveNativeReferencesOrCompeteWithNativeWaves) {
    auto setup = file(1536U);
    text(setup, 0xf0U + 16U + 7U, "TONE");
    auto compressed = std::vector<std::byte>(32U);
    text(compressed, 0U, "FORM");
    text(compressed, 8U, "AIFC");
    auto entries = std::vector{entry("SET.S01", std::move(setup)), entry("SET.V01", file(8704U)),
                               entry("TONE.C01", std::move(compressed))};
    auto sources = axk::native::SourceSet::create({member("one", entries)});
    ASSERT_TRUE(sources);
    auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    ASSERT_EQ((*opened)->summary().source_requirements.size(), 1U);
    EXPECT_EQ((*opened)->summary().source_requirements.front().state, axk::native::DependencyState::unsupported);
    EXPECT_EQ((*opened)->summary().source_requirements.front().name, "TONE.W02");
    EXPECT_EQ((*opened)->catalog().relationships.front().resolution, axk::native::Resolution::missing);

    entries.push_back(entry("TONE.W02", wave()));
    sources = axk::native::SourceSet::create({member("one", std::move(entries))});
    ASSERT_TRUE(sources);
    opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    EXPECT_TRUE((*opened)->summary().source_requirements.empty());
}

TEST(Tx16wDocument, DoesNotSilentlyReadWavePcmUnderChangedMetadata) {
    auto reader = std::make_shared<CountingReader>(wave());
    const auto sources = axk::native::SourceSet::create({member("one", {{"wave", "TONE.W01", false, 0U, reader}})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    auto changed = wave();
    changed[23U] = std::byte{3U};
    reader->replace(std::move(changed));
    const auto read = (*opened)->read_wave((*opened)->native_objects().front().id);
    ASSERT_FALSE(read);
    EXPECT_EQ(read.error().code, axk::ErrorCode::transaction_stale);
}

TEST(Tx16wDocument, DiscoveryPreservesAmbiguousSuppliersWithoutMergingThem) {
    auto setup = file(1536U);
    text(setup, 0xf7U, "TONE");
    const auto sources = axk::native::SourceSet::create(
        {member("one", {entry("SET.S01", std::move(setup)), entry("SET.V01", file(8704U))}),
         member("two", {entry("TONE.W01", wave())}), member("three", {entry("TONE.W01", wave())})});
    ASSERT_TRUE(sources);
    axk::native::FormatRegistry registry;
    ASSERT_TRUE(registry.add(axk::tx16w::provider()));
    const auto opened = registry.open(*sources);
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_EQ(opened->documents.size(), 3U);
    const auto &target = opened->documents.front();
    ASSERT_EQ(target->summary().source_requirements.size(), 1U);
    EXPECT_EQ(target->summary().source_requirements.front().state, axk::native::DependencyState::ambiguous);
    EXPECT_EQ(target->catalog().objects.size(), 1U);
}

TEST(Tx16wDocument, ExistingReferencedFileWithDamagedMagicIsInvalidNotMissing) {
    auto setup = file(1536U);
    text(setup, 0xf7U, "TONE");
    const auto sources = axk::native::SourceSet::create(
        {member("one", {entry("SET.S01", std::move(setup)), entry("SET.V01", file(8704U))}),
         member("two", {entry("TONE.W01", std::vector<std::byte>(35U))})});
    ASSERT_TRUE(sources);
    axk::native::FormatRegistry registry;
    ASSERT_TRUE(registry.add(axk::tx16w::provider()));
    const auto opened = registry.open(*sources);
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_EQ(opened->documents.size(), 1U);
    const auto &document = opened->documents.front();
    ASSERT_EQ(document->summary().source_requirements.size(), 1U);
    EXPECT_EQ(document->summary().source_requirements.front().state, axk::native::DependencyState::invalid);
    EXPECT_EQ(document->summary().completeness, axk::native::Completeness::invalid);
}

TEST(Tx16wDocument, KeepsOrphanedEmptyNativeFilesExplicitlyIncomplete) {
    const auto sources =
        axk::native::SourceSet::create({member("one", {entry("SET.V01", file(8704U)), entry("SET.U01", file(5120U))})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    EXPECT_EQ((*opened)->summary().completeness, axk::native::Completeness::incomplete);
    EXPECT_FALSE((*opened)->catalog().diagnostics.empty());
}

TEST(Tx16wDocument, DoesNotDiscardAnUnresolvedAlternativeSetupWhenResolvingATimbre) {
    auto first = file(1536U);
    text(first, 0xf0U + 7U, "TONE");
    auto second = file(1536U);
    text(second, 0xf0U + 7U, "ABSENT");
    auto voices = file(8704U);
    text(voices, 0x1250U + 46U, "Timbre");
    const auto sources =
        axk::native::SourceSet::create({member("one", {entry("SET.S01", std::move(first)),
                                                       entry("SET.V01", std::move(voices)), entry("TONE.W01", wave())}),
                                        member("two", {entry("SET.S01", std::move(second))})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    const auto &relationships = (*opened)->catalog().relationships;
    const auto owner = std::ranges::find(relationships, "companion-setup", &axk::native::Relationship::type);
    ASSERT_NE(owner, relationships.end());
    EXPECT_EQ(owner->resolution, axk::native::Resolution::ambiguous);
    EXPECT_EQ(owner->candidates.size(), 2U);
    const auto target = std::ranges::find(relationships, "timbre-wave", &axk::native::Relationship::type);
    ASSERT_NE(target, relationships.end());
    EXPECT_NE(target->resolution, axk::native::Resolution::resolved);
    EXPECT_FALSE(target->target_id);
}

TEST(Tx16wDocument, DoesNotDiscardAnEmptyAlternativeVoiceFileWhenResolvingAPerformance) {
    auto voices = file(8704U);
    text(voices, 0x10U + 0x86U, "Voice");
    auto performances = file(5120U);
    text(performances, 0x10U + 0x78U, "Performance");
    const auto sources = axk::native::SourceSet::create(
        {member("one", {entry("SET.S01", file(1536U)), entry("SET.V01", std::move(voices)),
                        entry("SET.U01", std::move(performances))}),
         member("two", {entry("SET.V01", file(8704U))})});
    ASSERT_TRUE(sources);
    const auto opened = axk::tx16w::Document::open(*sources);
    ASSERT_TRUE(opened);
    const auto &relationships = (*opened)->catalog().relationships;
    const auto target = std::ranges::find(relationships, "performance-voice", &axk::native::Relationship::type);
    ASSERT_NE(target, relationships.end());
    EXPECT_EQ(target->resolution, axk::native::Resolution::ambiguous);
    EXPECT_FALSE(target->target_id);
    EXPECT_EQ(target->candidates.size(), 1U);
}

TEST(Tx16wDocument, IgnoresRetainedVoiceSelectorsOnlyForQualifiedLinkedPolyphony) {
    auto p = file(5120U);
    constexpr std::size_t base = 16U;
    text(p, base + 120U, "Viola");
    for (std::size_t i = 0; i < 16; ++i) {
        p[base + 2 + i] = std::byte{16};
        p[base + 50 + i] = std::byte{3};
        p[base + 66 + i] = std::byte{99};
    }
    p[base + 18] = std::byte{1};
    const auto check = [&](const auto &bytes, std::size_t expected) {
        auto voices = file(8704U);
        text(voices, 0x10U + 0x86U, "Stored follower");
        text(voices, 0x10U + 0x92U + 0x86U, "Leader");
        auto sources = axk::native::SourceSet::create({member(
            "one", {entry("SET.S01", file(1536U)), entry("SET.V01", std::move(voices)), entry("SET.U01", bytes)})});
        ASSERT_TRUE(sources);
        const auto opened = axk::tx16w::Document::open(*sources);
        ASSERT_TRUE(opened);
        const auto &edges = (*opened)->catalog().relationships;
        EXPECT_EQ(
            static_cast<std::size_t>(std::ranges::count(edges, "performance-voice", &axk::native::Relationship::type)),
            expected);
    };
    check(p, 1U);
    for (const std::size_t offset : {0U, 42U, 20U, 6U, 56U, 70U, 83U, 102U}) {
        auto changed = p;
        changed[base + offset] ^= std::byte{1};
        check(changed, 16U);
    }
    text(p, 7U, "0200");
    check(p, 16U);
}
