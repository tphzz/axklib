#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/formats/a_series/floppy_companions.hpp"
#include "axklib/media.hpp"
#include "axklib/writer_internal.hpp"
#include "media_test_fixtures.hpp"

namespace {

axk::FatImage make_continued_disk(std::uint16_t index, bool final_disk, std::string set_name,
                                  std::string_view wave_name = "TEST", std::uint16_t split_count = 2U,
                                  std::uint8_t payload_seed = 0x10U) {
    axk::detail::PreparedMediaImage image;
    if (index <= split_count) {
        auto wave = smpl_object(wave_name);
        // Distinct PCM payload per wave/set so SMPL header + body differ when needed.
        const std::size_t total_pcm_bytes = static_cast<std::size_t>(split_count) * 2U;
        wave.resize(0xacU + total_pcm_bytes);
        be32(wave, 0x1cU, static_cast<std::uint32_t>(total_pcm_bytes));
        be32(wave, 0x20U, static_cast<std::uint32_t>(total_pcm_bytes));
        be32(wave, 0x96U, static_cast<std::uint32_t>(split_count));
        be32(wave, 0x9eU, static_cast<std::uint32_t>(split_count));
        for (std::size_t i = 0U; i < total_pcm_bytes; ++i)
            wave[0xacU + i] = static_cast<std::byte>((payload_seed + i) & 0xffU);

        // Slice the 2-byte segment for this disk index (1..split_count).
        std::vector<std::byte> segment(wave.begin(), wave.begin() + 0xac);
        const std::size_t slice_offset = static_cast<std::size_t>(index - 1U) * 2U;
        segment.insert(segment.end(), wave.begin() + static_cast<std::ptrdiff_t>(0xacU + slice_offset),
                       wave.begin() + static_cast<std::ptrdiff_t>(0xacU + slice_offset + 2U));
        be32(segment, 0x20U, 2U);
        be32(segment, 0x24U, static_cast<std::uint32_t>(slice_offset));
        const auto physical = axk::detail::yamaha_floppy_physical_filename(wave_name, 4U);
        EXPECT_TRUE(physical) << physical.error().message;
        image.objects.emplace_back(axk::ObjectType::smpl, std::string{wave_name}, std::move(segment));
        image.objects.back().fat_filename = *physical;
    } else {
        auto prog = smpl_object("PROG");
        ascii(prog, 0x0cU, "PROG");
        image.objects.emplace_back(axk::ObjectType::prog, "PROG", std::move(prog));
        image.objects.back().fat_filename = "PROG____.006";
    }
    const std::string marker = final_disk ? "A3000E.SYM" : "A3000F.SYM";
    image.retained_files.push_back({final_disk ? "A3000E_S.005" : "A3000F_S.005", {}});
    image.floppy_catalog = axk::YamahaFloppyCatalog{
        set_name + std::format("{:02}", index), {{5U, "\\" + marker}}, {"\\OTHERS", "\\SMPL", "\\PROG"}};
    if (index <= split_count)
        image.floppy_catalog->files.push_back(
            {4U, std::format(R"(\SMPL\{:<16}{:02})", wave_name.substr(0U, 16U), index)});
    else
        image.floppy_catalog->files.push_back({6U, R"(\PROG\PROG            )"});
    const auto bytes = axk::detail::build_fat12_image(image, {});
    EXPECT_TRUE(bytes) << bytes.error().message;
    auto fat =
        axk::FatImage::open(std::make_shared<axk::MemoryReader>(bytes.value()), std::format("disk-{}.ima", index));
    EXPECT_TRUE(fat) << fat.error().message;
    return std::move(fat.value());
}

axk::FatImage make_ordinary_disk(std::string set_name = "SINGLE DISK   ") {
    axk::detail::PreparedMediaImage image;
    image.objects.emplace_back(axk::ObjectType::smpl, "SOLO", smpl_object("SOLO"));
    image.objects.back().fat_filename = "SOLO____.004";
    image.retained_files.push_back({"A3000_SY.005", {}});
    image.floppy_catalog = axk::YamahaFloppyCatalog{
        set_name + "01", {{5U, R"(\A3000.SYM)"}, {4U, R"(\SMPL\SOLO            )"}}, {"\\OTHERS", "\\SMPL"}};
    const auto bytes = axk::detail::build_fat12_image(image, {});
    EXPECT_TRUE(bytes) << bytes.error().message;
    auto fat = axk::FatImage::open(std::make_shared<axk::MemoryReader>(bytes.value()), "solo.ima");
    EXPECT_TRUE(fat) << fat.error().message;
    return std::move(fat.value());
}

std::vector<axk::AxkObjectDirectoryEntry> unpack_fat(const axk::FatImage &fat) {
    std::vector<axk::AxkObjectDirectoryEntry> entries;
    for (const auto &file : fat.files()) {
        auto bytes = fat.read_file(file);
        EXPECT_TRUE(bytes) << bytes.error().message;
        entries.push_back({file.path, std::make_shared<axk::MemoryReader>(std::move(bytes.value()))});
    }
    return entries;
}

axk::AxkObjectDirectory to_directory(const axk::FatImage &fat, std::string name = "folder") {
    auto opened = axk::AxkObjectDirectory::open(unpack_fat(fat), std::move(name));
    EXPECT_TRUE(opened) << opened.error().message;
    return std::move(opened.value());
}

} // namespace

TEST(ASeriesFloppyCompanions, ResolvesThreeDiskSetFromAnyStartingDisk) {
    const auto d1 = make_continued_disk(1U, false, "GRAND PIANO   ", "PIANO", 3U);
    const auto d2 = make_continued_disk(2U, false, "GRAND PIANO   ", "PIANO", 3U);
    const auto d3 = make_continued_disk(3U, true, "GRAND PIANO   ", "PIANO", 3U);
    const auto other = make_continued_disk(2U, true, "OTHER SET     ", "OTHER", 2U);

    // Start from Disk 1
    {
        const std::vector<axk::FatImage> selected{d1};
        const std::vector<axk::FatImage> candidates{other, d3, d2};
        const auto res = axk::formats::a_series::resolve_floppy_companions(selected, candidates);
        ASSERT_TRUE(res) << res.error().message;
        EXPECT_TRUE(res->needs_companions);
        EXPECT_EQ(res->adopted_candidates, (std::vector<std::size_t>{2U, 1U}));
        EXPECT_TRUE(res->requirements.empty());
        EXPECT_TRUE(res->ambiguous_requirements.empty());
    }
    // Start from middle Disk 2
    {
        const std::vector<axk::FatImage> selected{d2};
        const std::vector<axk::FatImage> candidates{d3, other, d1};
        const auto res = axk::formats::a_series::resolve_floppy_companions(selected, candidates);
        ASSERT_TRUE(res) << res.error().message;
        EXPECT_TRUE(res->needs_companions);
        EXPECT_EQ(res->adopted_candidates, (std::vector<std::size_t>{2U, 0U}));
        EXPECT_TRUE(res->requirements.empty());
    }
    // Start from final Disk 3
    {
        const std::vector<axk::FatImage> selected{d3};
        const std::vector<axk::FatImage> candidates{d2, d1, other};
        const auto res = axk::formats::a_series::resolve_floppy_companions(selected, candidates);
        ASSERT_TRUE(res) << res.error().message;
        EXPECT_TRUE(res->needs_companions);
        EXPECT_EQ(res->adopted_candidates, (std::vector<std::size_t>{1U, 0U}));
        EXPECT_TRUE(res->requirements.empty());
    }
}

TEST(ASeriesFloppyCompanions, DisambiguatesBlankSetNamesViaSmplContinuationMetadata) {
    const std::string blank(14U, ' ');
    const auto a1 = make_continued_disk(1U, false, blank, "DRUM KIT A", 2U, 0x11U);
    const auto a2 = make_continued_disk(2U, true, blank, "DRUM KIT A", 2U, 0x11U);
    const auto b1 = make_continued_disk(1U, false, blank, "STRINGS B", 2U, 0x77U);
    const auto b2 = make_continued_disk(2U, true, blank, "STRINGS B", 2U, 0x77U);

    // Starting from Set A Disk 1 with both Set A Disk 2 and Set B Disk 2 in the same folder
    // must adopt ONLY Set A Disk 2 with zero false ambiguity.
    const std::vector<axk::FatImage> selected{a1};
    const std::vector<axk::FatImage> candidates{b1, b2, a2};
    const auto res = axk::formats::a_series::resolve_floppy_companions(selected, candidates);
    ASSERT_TRUE(res) << res.error().message;
    EXPECT_TRUE(res->needs_companions);
    EXPECT_EQ(res->adopted_candidates, (std::vector<std::size_t>{2U}));
    EXPECT_TRUE(res->requirements.empty());
    EXPECT_TRUE(res->ambiguous_requirements.empty());

    // Starting from Set B Disk 2 adopts ONLY Set B Disk 1.
    const std::vector<axk::FatImage> selected_b{b2};
    const std::vector<axk::FatImage> candidates_b{a1, a2, b1};
    const auto res_b = axk::formats::a_series::resolve_floppy_companions(selected_b, candidates_b);
    ASSERT_TRUE(res_b) << res_b.error().message;
    EXPECT_EQ(res_b->adopted_candidates, (std::vector<std::size_t>{2U}));
    EXPECT_TRUE(res_b->requirements.empty());
}

TEST(ASeriesFloppyCompanions, ReportsAmbiguityWhenTwoCandidatesSatisfySameMissingSlot) {
    const auto d1 = make_continued_disk(1U, false, "DUPLICATE SET ", "BASS", 2U);
    const auto d2_a = make_continued_disk(2U, true, "DUPLICATE SET ", "BASS", 2U);
    const auto d2_b = make_continued_disk(2U, true, "DUPLICATE SET ", "BASS", 2U);

    const std::vector<axk::FatImage> selected{d1};
    const std::vector<axk::FatImage> candidates{d2_a, d2_b};
    const auto res = axk::formats::a_series::resolve_floppy_companions(selected, candidates);
    ASSERT_TRUE(res) << res.error().message;
    EXPECT_TRUE(res->needs_companions);
    EXPECT_TRUE(res->adopted_candidates.empty());
    ASSERT_EQ(res->requirements.size(), 1U);
    EXPECT_EQ(res->requirements[0].disk_index, 2U);
    EXPECT_EQ(res->requirements[0].state, axk::formats::a_series::FloppyCompanionRequirementState::ambiguous);
    ASSERT_EQ(res->ambiguous_requirements.size(), 1U);
    EXPECT_EQ(res->ambiguous_requirements[0], "Disk 2");
}

TEST(ASeriesFloppyCompanions, NeverAutoPairsOrdinaryOrUntrustedStandaloneFloppies) {
    const auto solo = make_ordinary_disk();
    const auto other_solo = make_ordinary_disk("SINGLE DISK   ");
    const auto continued_d2 = make_continued_disk(2U, true, "SINGLE DISK   ", "SOLO", 2U);

    const std::vector<axk::FatImage> selected{solo};
    const std::vector<axk::FatImage> candidates{other_solo, continued_d2};
    const auto res = axk::formats::a_series::resolve_floppy_companions(selected, candidates);
    ASSERT_TRUE(res) << res.error().message;
    EXPECT_FALSE(res->needs_companions);
    EXPECT_TRUE(res->adopted_candidates.empty());
    EXPECT_TRUE(res->requirements.empty());

    // Missing catalog floppy (fat_fixture has no YAMAHA.SYM) also never auto-pairs.
    auto untrusted = axk::FatImage::open(std::make_shared<axk::MemoryReader>(fat_fixture()), "raw.ima");
    ASSERT_TRUE(untrusted) << untrusted.error().message;
    const std::vector<axk::FatImage> untrusted_selected{std::move(*untrusted)};
    const auto res_untrusted = axk::formats::a_series::resolve_floppy_companions(untrusted_selected, candidates);
    ASSERT_TRUE(res_untrusted) << res_untrusted.error().message;
    EXPECT_FALSE(res_untrusted->needs_companions);
    EXPECT_TRUE(res_untrusted->adopted_candidates.empty());
}

TEST(ASeriesFloppyCompanions, ResolvesUnpackedDirectoriesAndReportsMissingLeadingDisk) {
    const auto d1 = to_directory(make_continued_disk(1U, false, "DIR SET       ", "PAD", 3U), "DISK1");
    const auto d2 = to_directory(make_continued_disk(2U, false, "DIR SET       ", "PAD", 3U), "DISK2");
    const auto d3 = to_directory(make_continued_disk(3U, true, "DIR SET       ", "PAD", 3U), "DISK3");
    const auto unrelated = to_directory(make_continued_disk(2U, true, "UNRELATED     ", "LEAD", 2U), "OTHER");

    // All three present when starting from DISK3.
    {
        const std::vector<axk::AxkObjectDirectory> selected{d3};
        const std::vector<axk::AxkObjectDirectory> candidates{unrelated, d2, d1};
        const auto res = axk::formats::a_series::resolve_floppy_directory_companions(selected, candidates);
        ASSERT_TRUE(res) << res.error().message;
        EXPECT_TRUE(res->needs_companions);
        EXPECT_EQ(res->adopted_candidates, (std::vector<std::size_t>{2U, 1U}));
        EXPECT_TRUE(res->requirements.empty());
    }

    // Starting from DISK3 when DISK1 is absent adopts DISK2 and reports Disk 1 MISSING.
    {
        const std::vector<axk::AxkObjectDirectory> selected{d3};
        const std::vector<axk::AxkObjectDirectory> candidates{unrelated, d2};
        const auto res = axk::formats::a_series::resolve_floppy_directory_companions(selected, candidates);
        ASSERT_TRUE(res) << res.error().message;
        EXPECT_TRUE(res->needs_companions);
        EXPECT_EQ(res->adopted_candidates, (std::vector<std::size_t>{1U}));
        ASSERT_EQ(res->requirements.size(), 1U);
        EXPECT_EQ(res->requirements[0].disk_index, 1U);
        EXPECT_EQ(res->requirements[0].state, axk::formats::a_series::FloppyCompanionRequirementState::missing);
    }
}
