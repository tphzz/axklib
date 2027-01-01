#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/audio.hpp"
#include "axklib/conversion/file_plan.hpp"
#include "axklib/conversion/image_set_publication.hpp"
#include "axklib/conversion/tx16w_to_a_series/profile.hpp"
#include "axklib/media.hpp"
#include "axklib/object.hpp"
#include "axklib/relationship.hpp"
#include "axklib/writer.hpp"
#ifdef AXK_TEST_SHARED_SDK
#include "axklib/sdk.hpp"
#include "axklib/sdk/conversion.hpp"
#endif

namespace {
class ConversionFiles : public testing::Test {
  protected:
    std::filesystem::path root;
    axk::conversion::FileRequest request;
    void SetUp() override {
        root = std::filesystem::temp_directory_path() /
               (std::string{"axk-conversion-files-"} + testing::UnitTest::GetInstance()->current_test_info()->name());
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root / "source");
        std::vector<char> bytes(35U);
        const std::string magic = "LM8953";
        std::copy(magic.begin(), magic.end(), bytes.begin());
        bytes[22U] = static_cast<char>(0xc9);
        bytes[23U] = 2;
        bytes[24U] = 2;
        bytes[32U] = 0x7f;
        bytes[33U] = static_cast<char>(0xf0);
        bytes[34U] = static_cast<char>(0x80);
        {
            std::ofstream wave{root / "source" / "TONE.W01", std::ios::binary};
            wave.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        const axk::HdsBuildManifest manifest{"1.0", 4U * 1024U * 1024U, {{"Disk", {{"Samples", {}, {}, {}, {}}}}}};
        ASSERT_TRUE(axk::write_hds_image(manifest, root / "target.hds", false));
        request = {"yamaha.tx16w-to-a-series",
                   {root / "source"},
                   root / "target.hds",
                   {{"kind", "EXISTING_VOLUME"}, {"partitionIndex", 0}, {"volumeName", "Samples"}},
                   {{"mode", "WAVE_DATA_ONLY"}},
                   {},
                   {}};
    }
    void TearDown() override { std::filesystem::remove_all(root); }
    static std::vector<char> bytes(const std::filesystem::path &path) {
        std::ifstream file{path, std::ios::binary};
        return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    }
    static std::vector<std::string> acknowledgements(const axk::conversion::Report &report) {
        std::vector<std::string> result;
        for (const auto &issue : report.issues)
            if (!issue.decision.empty())
                result.push_back(issue.id);
        return result;
    }
};
} // namespace

TEST_F(ConversionFiles, ImageSetCancellationAndAnOccupiedDirectoryNeverPublishAPartialSet) {
    using namespace axk::conversion;
    NewImageSet set{{{"FIRST.IMG", {std::byte{1}}}, {"SECOND.IMG", {std::byte{2}}}}};
    constexpr auto checkout = []() -> axk::Result<void> { return {}; };
    const PreparedPlan plan{{"test.set", Fidelity::best, true, {}, {}, NewImageSetReview{}}, std::move(set)};
    EXPECT_GT(plan.retained_bytes(), 2U);
    struct Stop : axk::ProgressSink {
        axk::CancellationSource source;
        void report(const axk::Progress &p) noexcept override {
            if (p.phase == axk::ProgressPhase::writing && p.completed == 1)
                source.cancel();
        }
    } stop;
    const auto dest = root / "published";
    EXPECT_FALSE(publish_image_set(plan, dest, checkout, stop.source.token(), &stop));
    EXPECT_FALSE(std::filesystem::exists(dest));
    EXPECT_FALSE(publish_image_set(plan, dest, [&]() -> axk::Result<void> {
        std::filesystem::create_directory(dest);
        return {};
    }));
    EXPECT_TRUE(std::filesystem::is_empty(dest));
    for (const auto &f : std::filesystem::directory_iterator(root))
        EXPECT_FALSE(f.path().filename().string().starts_with(".axk-images-"));
}

TEST_F(ConversionFiles, ReplacedStagingDirectoryIsNeitherRemovedNorPublished) {
    using namespace axk::conversion;
    NewImageSet set{{{"DISK01.IMG", {std::byte{1}}}}};
    const PreparedPlan plan{{"test.set", Fidelity::best, true, {}, {}, NewImageSetReview{}}, std::move(set)};
    std::filesystem::path unrelated;
    const auto result = publish_image_set(plan, root / "output", [&]() -> axk::Result<void> {
        for (const auto &entry : std::filesystem::directory_iterator(root)) {
            if (entry.path().filename().string().starts_with(".axk-images-")) {
                unrelated = entry.path();
                break;
            }
        }
        if (unrelated.empty())
            return std::unexpected(
                axk::make_error(axk::ErrorCode::invalid_argument, axk::ErrorCategory::io, "Missing staging directory"));
        std::filesystem::rename(unrelated, root / "relocated");
        std::filesystem::create_directory(unrelated);
        std::ofstream(unrelated / "DISK01.IMG") << "not ours";
        return {};
    });
    EXPECT_FALSE(result);
    EXPECT_FALSE(std::filesystem::exists(root / "output"));
    EXPECT_TRUE(std::filesystem::exists(unrelated / "DISK01.IMG"));
}

TEST(ConversionImageSet, RejectsUnsafeMembersNameCollisionsAndRetentionOverflow) {
    using namespace axk::conversion;
    for (const auto *name : {"../disk.img", "dir/disk.img", "CON.img", "manifest.json", "DISK01.img", "bad."}) {
        NewImageSet set{{{"disk01.IMG", {std::byte{1}}}, {name, {std::byte{2}}}}};
        EXPECT_FALSE(set.validate(1000)) << name;
    }
    NewImageSet sized{{{"disk01.img", std::vector<std::byte>(17)}, {"disk02.img", std::vector<std::byte>(17)}}};
    const auto actual = sized.members[0].bytes.capacity() + sized.members[1].bytes.capacity();
    EXPECT_FALSE(sized.validate(actual - 1));
    EXPECT_TRUE(sized.validate(actual));
}

TEST_F(ConversionFiles, CreatesVolumeInSecondPartitionOnlyWhenApplyingAndNeverMergesANameCollision) {
    const axk::HdsBuildManifest manifest{
        "1.0", 8U * 1024U * 1024U, {{"First", {{"Imported", {}, {}, {}, {}}}}, {"Second", {}}}};
    ASSERT_TRUE(axk::write_hds_image(manifest, request.destination, true));
    const auto before = bytes(request.destination);
    const auto plan = [&] { return axk::conversion::FilePlan::prepare(request); };
    request.selection = {{"kind", "CREATE_VOLUME"}, {"partitionIndex", 0}, {"volumeName", "Imported"}};
    EXPECT_FALSE(plan());
    request.selection["partitionIndex"] = 1;
    for (const auto name : {"", " padding", "PRF3", "12345678901234567"}) {
        request.selection["volumeName"] = name;
        EXPECT_FALSE(plan()) << name;
    }
    request.selection["volumeName"] = "Imported";
    request.selection.erase("kind");
    EXPECT_FALSE(plan());
    request.selection["kind"] = "CREATE_VOLUME";
    auto prepared = plan();
    ASSERT_TRUE(prepared) << prepared.error().message;
    ASSERT_TRUE(prepared->report().executable);
    EXPECT_EQ(bytes(request.destination), before);
    const auto output = root / "created.hds";
    const auto written = prepared->apply(output, acknowledgements(prepared->report()));
    ASSERT_TRUE(written) << written.error().message;
    EXPECT_EQ(bytes(request.destination), before);
    const auto opened = axk::open_image(output);
    ASSERT_TRUE(opened);
    const auto catalog = axk::build_object_catalog(*opened);
    ASSERT_TRUE(catalog);
    ASSERT_EQ(catalog->objects.size(), 1U);
    ASSERT_TRUE(catalog->objects.front().placement);
    EXPECT_EQ(catalog->objects.front().placement->volume_name, "Imported");
    EXPECT_EQ(catalog->objects.front().partition.value, 1U);
}

TEST_F(ConversionFiles, OmittingReverseProfileLeavesNativeWaveReadingAndForwardConversionIntact) {
    axk::conversion::Registry forward_only;
    ASSERT_TRUE(forward_only.add(axk::tx16w::a_series::profile()));
    const auto before = bytes(root / "source" / "TONE.W01");
    auto plan = axk::conversion::FilePlan::prepare(request, {}, nullptr, forward_only);
    ASSERT_TRUE(plan) << plan.error().message;
    ASSERT_TRUE(plan->report().executable);
    ASSERT_TRUE(plan->apply(root / "forward.hds", acknowledgements(plan->report())));
    const auto reopened = axk::open_image(root / "forward.hds");
    ASSERT_TRUE(reopened) << reopened.error().message;
    const auto catalog = axk::build_object_catalog(*reopened);
    ASSERT_TRUE(catalog);
    ASSERT_EQ(catalog->objects.size(), 1U);
    EXPECT_EQ(catalog->objects.front().object.header.type, axk::ObjectType::smpl);
    EXPECT_EQ(bytes(root / "source" / "TONE.W01"), before);
    request.profile_id = "yamaha.a-series-to-tx16w.wave-disk";
    request.sources = {root / "forward.hds"};
    request.destination.clear();
    request.selection = nullptr;
    const auto rejected = axk::conversion::FilePlan::prepare(request, {}, nullptr, forward_only);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().message, "Unknown conversion profile");
}

TEST_F(ConversionFiles, FreshASeriesTargetsReopenAsTheirOwnFormatWithTheSameConvertedPcm) {
    request.destination.clear();
    request.selection = nullptr;
    std::vector<std::byte> expected_pcm;
    for (auto [suffix, kind] : {std::pair{"floppy", axk::MediaKind::fat12_floppy},
                                {"iso", axk::MediaKind::iso9660},
                                {"sfs", axk::MediaKind::sfs}}) {
        request.profile_id = std::string("yamaha.tx16w-to-a-series.") + suffix;
        request.options = {{"mode", "WAVE_DATA_ONLY"}, {"volumeName", "Imported"}};
        if (kind == axk::MediaKind::sfs) {
            request.options.update({{"sizeBytes", 8388608}, {"partitionCount", 2}, {"partitionIndex", 1}});
        }
        auto plan = axk::conversion::FilePlan::prepare(request);
        ASSERT_TRUE(plan) << suffix << ": " << plan.error().message;
        ASSERT_TRUE(plan->report().executable) << suffix;
        const auto path = root / (std::string("output.") + suffix);
        ASSERT_FALSE(std::filesystem::exists(path));
        const auto saved = plan->apply(path, {});
        ASSERT_TRUE(saved) << saved.error().message;
        auto media = axk::open_media(path);
        ASSERT_TRUE(media) << media.error().message;
        EXPECT_EQ(media->kind(), kind);
        auto inventory = axk::build_media_inventory(*media);
        ASSERT_TRUE(inventory) << inventory.error().message;
        ASSERT_EQ(inventory->objects.size(), 1U);
        auto object = axk::load_media_object(*media, inventory->objects.front());
        ASSERT_TRUE(object) << object.error().message;
        auto audio = axk::decode_waveform(*object);
        ASSERT_TRUE(audio) << audio.error().message;
        ASSERT_FALSE(audio->pcm.empty());
        if (expected_pcm.empty())
            expected_pcm = audio->pcm;
        EXPECT_EQ(audio->pcm, expected_pcm) << suffix;
        if (kind == axk::MediaKind::sfs) {
            const auto &placement = inventory->catalog.objects.front().placement;
            ASSERT_TRUE(placement);
            EXPECT_EQ(placement->volume_name, "Imported");
            EXPECT_EQ(inventory->catalog.objects.front().partition.value, 1U);
        }
    }
    request.options["sizeBytes"] = 8ULL * 1024U * 1024U * 1024U;
    auto oversized = axk::conversion::FilePlan::prepare(request);
    ASSERT_TRUE(oversized) << oversized.error().message;
    EXPECT_FALSE(oversized->report().executable);
    EXPECT_FALSE(oversized->apply(root / "oversized.hds", {}));
    EXPECT_FALSE(std::filesystem::exists(root / "oversized.hds"));
    request.options["partitionIndex"] = 2;
    EXPECT_FALSE(axk::conversion::FilePlan::prepare(request));
}

TEST_F(ConversionFiles, PublishesOnlyTheRetainedNewImageWithoutATemplate) {
    using namespace axk::conversion;
    const auto expected = bytes(root / "target.hds");
    const auto source = root / "source" / "TONE.W01";
    const auto before = bytes(source);
    std::filesystem::remove(root / "target.hds");
    unsigned calls{};
    Registry registry;
    Profile producer{"test.new-image",
                     "Test image",
                     "yamaha.tx16w",
                     "test.image",
                     {},
                     [&](const Request &input, const axk::CancellationToken &,
                         axk::ProgressSink *) -> axk::Result<std::shared_ptr<const PreparedPlan>> {
                         ++calls;
                         Report report{"test.new-image", input.fidelity, true, {}, {}, {}};
                         report.issues.push_back({"L", "fixture.loss", Impact::loss, {}, {}, {}, {}, "Fixture loss"});
                         const auto data = std::as_bytes(std::span{expected});
                         return std::make_shared<const PreparedPlan>(
                             std::move(report), NewImage{{data.begin(), data.end()}}, data.size() + 4096U);
                     },
                     OutputKind::new_image};
    ASSERT_TRUE(registry.add(std::move(producer)));
    request.profile_id = "test.new-image";
    request.destination.clear();
    request.selection = nullptr;
    const auto output = root / "published.img";
    auto prepare = [&] { return FilePlan::prepare(request, {}, nullptr, registry); };
    auto plan = prepare();
    ASSERT_TRUE(plan) << plan.error().message;
    const auto review = plan->report_json();
    EXPECT_FALSE(review.contains("capacity"));
    EXPECT_EQ(review.at("newImage").at("sizeBytes"), expected.size());
    EXPECT_FALSE(std::filesystem::exists(output));
    EXPECT_FALSE(plan->apply(output, std::vector<std::string>{"L"}));
    EXPECT_FALSE(std::filesystem::exists(output));
    const auto ids = acknowledgements(plan->report());
    EXPECT_TRUE(ids.empty());
    ASSERT_TRUE(plan->apply(output, ids));
    EXPECT_EQ(calls, 1U);
    EXPECT_EQ(bytes(output), expected);
    EXPECT_EQ(bytes(source), before);
    EXPECT_FALSE(plan->apply(root / "again.img", ids));

    auto collision = prepare();
    ASSERT_TRUE(collision);
    EXPECT_FALSE(collision->apply(source, ids));
    EXPECT_EQ(bytes(source), before);
    auto stale = prepare();
    ASSERT_TRUE(stale);
    {
        std::ofstream changed{source, std::ios::app | std::ios::binary};
        changed.put('x');
    }
    EXPECT_FALSE(stale->apply(root / "stale.img", ids));
    EXPECT_FALSE(std::filesystem::exists(root / "stale.img"));
    request.destination = output;
    EXPECT_FALSE(prepare());
    EXPECT_EQ(calls, 3U);
}

TEST_F(ConversionFiles, PreparesWithoutWritesAndPublishesOnceToANewOutput) {
    const auto before = bytes(request.destination);
    auto plan = axk::conversion::FilePlan::prepare(request);
    ASSERT_TRUE(plan) << plan.error().message;
    EXPECT_EQ(bytes(request.destination), before);
    EXPECT_FALSE(std::filesystem::exists(root / "output.hds"));
    ASSERT_TRUE(std::ranges::any_of(plan->report().issues,
                                    [](const auto &issue) { return issue.impact == axk::conversion::Impact::loss; }));
    const auto applied = plan->apply(root / "output.hds", {});
    ASSERT_TRUE(applied) << applied.error().message;
    EXPECT_EQ(bytes(request.destination), before);
    EXPECT_NE(bytes(root / "output.hds"), before);
    EXPECT_FALSE(plan->apply(root / "second.hds", acknowledgements(plan->report())));
    EXPECT_FALSE(std::filesystem::exists(root / "second.hds"));
}

TEST_F(ConversionFiles, ConvertsNativeHierarchyWithOccurrenceIdsAndReadableAudio) {
    const auto native_file = [](std::size_t size) {
        std::vector<char> data(size);
        const std::string magic = "LM8953";
        std::copy(magic.begin(), magic.end(), data.begin());
        return data;
    };
    auto setup = native_file(1536U), voices = native_file(8704U), performances = native_file(5120U);
    const auto name = [](auto &data, std::size_t offset, const std::string &value) {
        std::copy(value.begin(), value.end(), data.begin() + static_cast<std::ptrdiff_t>(offset));
    };
    name(setup, 0xf0U + 7U, "TONE");
    name(voices, 0x10U + 0x86U, "Voice");
    voices[0x11U] = 36;
    voices[0x12U] = 96;
    for (std::size_t region = 1U; region < 32U; ++region) {
        voices[0x11U + region * 4U] = static_cast<char>(0xff);
        voices[0x12U + region * 4U] = static_cast<char>(0xff);
    }
    voices[0x1251U] = 76;
    name(voices, 0x1250U + 46U, "Timbre");
    name(performances, 0x10U + 0x78U, "Performance");
    for (const auto &[filename, data] : std::vector<std::pair<std::string, std::vector<char>>>{
             {"SET.S01", setup}, {"SET.V01", voices}, {"SET.U01", performances}}) {
        std::ofstream file{root / "source" / filename, std::ios::binary};
        file.write(data.data(), static_cast<std::streamsize>(data.size()));
    }
    request.options["mode"] = "HIERARCHY";
    auto plan = axk::conversion::FilePlan::prepare(request);
    ASSERT_TRUE(plan) << plan.error().message;
    ASSERT_TRUE(plan->report().executable) << plan->report_json().dump();
    ASSERT_EQ(plan->report().actions.size(), 4U);
    for (const auto &action : plan->report().actions) {
        EXPECT_FALSE(action.source_object.empty());
        EXPECT_FALSE(action.details.empty());
    }
    ASSERT_TRUE(plan->apply(root / "output.hds", acknowledgements(plan->report())));
    const auto image = axk::open_image(root / "output.hds");
    ASSERT_TRUE(image);
    const auto catalog = axk::build_object_catalog(*image);
    ASSERT_TRUE(catalog);
    EXPECT_EQ(catalog->objects.size(), 4U);
    const auto wave = std::ranges::find_if(
        catalog->objects, [](const auto &item) { return item.object.header.type == axk::ObjectType::smpl; });
    ASSERT_NE(wave, catalog->objects.end());
    const auto audio = axk::decode_waveform(*image, *wave);
    ASSERT_TRUE(audio) << audio.error().message;
    EXPECT_EQ(audio->format.sample_rate, 48000U);
    EXPECT_GT(audio->frame_count, 0U);
    EXPECT_FALSE(audio->pcm.empty());

    for (const auto suffix : {"floppy", "iso", "sfs"}) {
        auto fresh = request;
        fresh.profile_id += std::string(".") + suffix;
        fresh.destination.clear();
        fresh.selection = nullptr;
        fresh.options["volumeName"] = "Stage";
        if (std::string_view(suffix) == "sfs")
            fresh.options.update({{"sizeBytes", 4194304}, {"partitionCount", 1}, {"partitionIndex", 0}});
        auto hierarchy = axk::conversion::FilePlan::prepare(fresh);
        ASSERT_TRUE(hierarchy) << suffix << ": " << hierarchy.error().message;
        ASSERT_TRUE(hierarchy->report().executable) << hierarchy->report_json().dump();
        const auto path = root / (std::string("playable.") + suffix);
        ASSERT_TRUE(hierarchy->apply(path, acknowledgements(hierarchy->report())));
        const auto media = axk::open_media(path);
        ASSERT_TRUE(media) << media.error().message;
        const auto inventory = axk::build_media_inventory(*media);
        ASSERT_TRUE(inventory) << inventory.error().message;
        ASSERT_EQ(inventory->objects.size(), 4U);
        const auto graph = axk::build_relationship_graph(inventory->catalog);
        for (const auto type : {"SBNK_LEFT_MEMBER_TO_SMPL", "SBAC_SLOT_TO_SBNK"}) {
            EXPECT_TRUE(std::ranges::any_of(graph.relationships,
                                            [type](const auto &edge) {
                                                return edge.type == type && edge.target_key.has_value() &&
                                                       edge.quality == axk::RelationshipQuality::known;
                                            }))
                << suffix << ": " << type;
        }
        EXPECT_TRUE(std::ranges::any_of(graph.relationships, [](const auto &edge) {
            return axk::is_effective_program_assignment(edge) && edge.target_key.has_value();
        })) << suffix;
    }

    std::filesystem::remove(root / "source" / "SET.U01");
    auto voice_only = axk::conversion::FilePlan::prepare(request);
    ASSERT_TRUE(voice_only) << voice_only.error().message;
    ASSERT_TRUE(voice_only->report().executable);
    const auto &issues = voice_only->report().issues;
    const auto choice = std::ranges::find(issues, "tx16w.missing_performance", &axk::conversion::Issue::code);
    ASSERT_NE(choice, issues.end());
    EXPECT_FALSE(choice->decision.empty());
    const auto voice_out = root / "voice.hds";
    EXPECT_FALSE(voice_only->apply(voice_out, {}));
    EXPECT_FALSE(std::filesystem::exists(voice_out));
    const auto applied = voice_only->apply(voice_out, std::vector<std::string>{choice->id});
    ASSERT_TRUE(applied) << applied.error().message;
}

TEST_F(ConversionFiles, NeverOverwritesAnExistingDestinationAndConsumesFailedAttempts) {
    const auto before = bytes(request.destination);
    auto plan = axk::conversion::FilePlan::prepare(request);
    ASSERT_TRUE(plan) << plan.error().message;
    EXPECT_FALSE(plan->apply(request.destination, acknowledgements(plan->report())));
    EXPECT_EQ(bytes(request.destination), before);
    EXPECT_FALSE(plan->apply(root / "retry.hds", acknowledgements(plan->report())));
    EXPECT_FALSE(std::filesystem::exists(root / "retry.hds"));
}

TEST_F(ConversionFiles, RejectsSourceChangesAndFolderMembershipChanges) {
    for (const bool add_member : {false, true}) {
        auto plan = axk::conversion::FilePlan::prepare(request);
        ASSERT_TRUE(plan) << plan.error().message;
        const auto changed = root / "source" / (add_member ? "NEW.W02" : "TONE.W01");
        {
            std::ofstream file{changed, std::ios::app | std::ios::binary};
            file.put('X');
        }
        EXPECT_FALSE(plan->apply(root / "output.hds", acknowledgements(plan->report())));
        EXPECT_FALSE(std::filesystem::exists(root / "output.hds"));
        if (!add_member)
            std::filesystem::resize_file(changed, 35U);
    }
}

TEST_F(ConversionFiles, RejectsDestinationChangesAndCancelledExecution) {
    auto plan = axk::conversion::FilePlan::prepare(request);
    ASSERT_TRUE(plan) << plan.error().message;
    {
        std::fstream target{request.destination, std::ios::binary | std::ios::in | std::ios::out};
        target.seekp(-1, std::ios::end);
        target.put('X');
    }
    EXPECT_FALSE(plan->apply(root / "output.hds", acknowledgements(plan->report())));
    EXPECT_FALSE(std::filesystem::exists(root / "output.hds"));
    auto another = axk::conversion::FilePlan::prepare(request);
    ASSERT_TRUE(another) << another.error().message;
    axk::CancellationSource cancel;
    cancel.cancel();
    EXPECT_FALSE(another->apply(root / "output.hds", acknowledgements(another->report()), cancel.token()));
    EXPECT_FALSE(another->apply(root / "retry.hds", acknowledgements(another->report())));
}

#ifdef AXK_TEST_SHARED_SDK
TEST_F(ConversionFiles, InstalledFacadeRetainsReportAndExecutesTheReviewedPlan) {
    axk::operation_context context;
    axk::conversion_request input{request.profile_id,       {(root / "source").string()}, request.destination.string(),
                                  request.selection.dump(), request.options.dump(),       false};
    auto plan = axk::conversion_plan::prepare(input, context);
    ASSERT_TRUE(plan) << plan.error().message;
    auto report = plan->report_json();
    ASSERT_TRUE(report);
    const auto document = nlohmann::json::parse(*report);
    EXPECT_TRUE(document.at("executable"));
    ASSERT_EQ(document.at("sourceCount"), 1U);
    ASSERT_EQ(document.at("sourceObjects").size(), 1U);
    const auto &wave = document.at("sourceObjects").front();
    EXPECT_EQ(wave.at("kind"), "wave");
    EXPECT_TRUE(wave.at("selectable"));
    EXPECT_FALSE(wave.at("id").get<std::string>().empty());
    EXPECT_FALSE(wave.at("location").get<std::string>().empty());
    EXPECT_EQ(wave.at("dependencies"), nlohmann::json::array());
    EXPECT_TRUE(
        std::ranges::none_of(document.at("issues"), [](const auto &issue) { return issue.contains("decision"); }));
    const auto applied = plan->apply((root / "output.hds").string(), {}, context);
    ASSERT_TRUE(applied) << applied.error().message;
    EXPECT_TRUE(nlohmann::json::parse(*applied).at("applied"));
    EXPECT_FALSE(plan->apply((root / "retry.hds").string(), {}, context));
}
#endif

namespace {
std::vector<std::byte> pack_tx16w_wave(std::uint32_t attack, std::uint32_t repeat, bool clipping_square) {
    std::vector<std::byte> out(32U, std::byte{0});
    const std::string_view magic = "LM8953";
    for (std::size_t i = 0U; i < magic.size(); ++i)
        out[i] = static_cast<std::byte>(magic[i]);
    out[22U] = std::byte{0x49}; // looped forward
    out[23U] = std::byte{0x01}; // 33,333 Hz
    out[24U] = static_cast<std::byte>(attack & 0xffU);
    out[25U] = static_cast<std::byte>((attack >> 8U) & 0xffU);
    out[26U] = static_cast<std::byte>((attack >> 16U) & 0x01U);
    out[27U] = static_cast<std::byte>(repeat & 0xffU);
    out[28U] = static_cast<std::byte>((repeat >> 8U) & 0xffU);
    out[29U] = static_cast<std::byte>((repeat >> 16U) & 0x01U);
    const std::size_t total = attack + repeat;
    const auto sample_at = [&](std::size_t idx) -> std::int16_t {
        if (idx < attack)
            return static_cast<std::int16_t>(
                std::lround(4000.0 * std::sin(2.0 * std::numbers::pi * static_cast<double>(idx) / repeat)));
        const std::size_t p = idx - attack;
        if (clipping_square)
            return p < repeat / 2U ? 32752 : -32768;
        return static_cast<std::int16_t>(
            std::lround(12000.0 * std::sin(2.0 * std::numbers::pi * static_cast<double>(p) / repeat)));
    };
    for (std::size_t i = 0U; i < total; i += 2U) {
        const auto s0 = static_cast<unsigned>(static_cast<std::uint16_t>(sample_at(i))) >> 4U;
        const auto s1 = static_cast<unsigned>(static_cast<std::uint16_t>(i + 1U < total ? sample_at(i + 1U) : 0)) >> 4U;
        out.push_back(static_cast<std::byte>(s0 >> 4U));
        out.push_back(static_cast<std::byte>(((s0 & 0x0fU) << 4U) | (s1 & 0x0fU)));
        out.push_back(static_cast<std::byte>(s1 >> 4U));
    }
    return out;
}

std::vector<std::byte> iff_chunk(std::string_view tag, std::span<const std::byte> body) {
    std::vector<std::byte> out;
    for (char c : tag)
        out.push_back(static_cast<std::byte>(c));
    const auto sz = static_cast<std::uint32_t>(body.size());
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(static_cast<std::byte>((sz >> shift) & 0xffU));
    out.insert(out.end(), body.begin(), body.end());
    if (body.size() % 2U != 0U)
        out.push_back(std::byte{0});
    return out;
}

std::vector<std::byte> pack_typhoon_wave(std::uint32_t attack, std::uint32_t repeat, bool clipping_square) {
    const std::uint32_t total = attack + repeat;
    auto push_be16 = [](std::vector<std::byte> &v, std::uint16_t x) {
        v.push_back(static_cast<std::byte>(x >> 8U));
        v.push_back(static_cast<std::byte>(x & 0xffU));
    };
    auto push_be32 = [](std::vector<std::byte> &v, std::uint32_t x) {
        for (int s = 24; s >= 0; s -= 8)
            v.push_back(static_cast<std::byte>((x >> s) & 0xffU));
    };
    // COMM: 1 ch, total frames, 16-bit, 80-bit IEEE 754 float for 33333.0 Hz (exp=16398, mant=33333<<48)
    std::vector<std::byte> comm;
    push_be16(comm, 1U);
    push_be32(comm, total);
    push_be16(comm, 16U);
    push_be16(comm, 0x400eU);
    const std::uint64_t mantissa = std::uint64_t{33333U} << 48U;
    for (int s = 56; s >= 0; s -= 8)
        comm.push_back(static_cast<std::byte>((mantissa >> s) & 0xffU));
    // APPL: Typhoon VInf version 1
    std::vector<std::byte> vinf(16U, std::byte{0});
    vinf[15U] = std::byte{1};
    const std::string_view appl_hdr{"stoc\x07Typhoon", 12U};
    std::vector<std::byte> appl;
    for (char c : appl_hdr)
        appl.push_back(static_cast<std::byte>(c));
    const auto vinf_chunk = iff_chunk("VInf", vinf);
    appl.insert(appl.end(), vinf_chunk.begin(), vinf_chunk.end());
    // MARK: marker 1 = attack, marker 2 = total (AIFF exclusive end); empty Pascal string + even pad = 2 zero bytes
    std::vector<std::byte> mark;
    push_be16(mark, 2U);
    push_be16(mark, 1U);
    push_be32(mark, attack);
    push_be16(mark, 0U);
    push_be16(mark, 2U);
    push_be32(mark, total);
    push_be16(mark, 0U);
    // INST: root=60, detune=0, low=0, high=127, vel=1..127, gain=0, sustainLoop=(1, 1, 2), releaseLoop=(0, 0, 0)
    std::vector<std::byte> inst(20U, std::byte{0});
    inst[0] = std::byte{60};
    inst[3] = std::byte{127};
    inst[4] = std::byte{1};
    inst[5] = std::byte{127};
    inst[9] = std::byte{1};
    inst[11] = std::byte{1};
    inst[13] = std::byte{2};
    // SSND: 8 bytes offset/block + big-endian PCM16
    std::vector<std::byte> ssnd(8U, std::byte{0});
    for (std::size_t i = 0U; i < total; ++i) {
        std::int16_t s = 0;
        if (i < attack)
            s = static_cast<std::int16_t>(
                std::lround(4000.0 * std::sin(2.0 * std::numbers::pi * static_cast<double>(i) / repeat)));
        else if (clipping_square)
            s = (i - attack) < repeat / 2U ? 32767 : -32768;
        else
            s = static_cast<std::int16_t>(
                std::lround(12000.0 * std::sin(2.0 * std::numbers::pi * static_cast<double>(i - attack) / repeat)));
        push_be16(ssnd, static_cast<std::uint16_t>(s));
    }
    std::vector<std::byte> form{std::byte{'A'}, std::byte{'I'}, std::byte{'F'}, std::byte{'F'}};
    for (const auto &c : {iff_chunk("APPL", appl), iff_chunk("COMM", comm), iff_chunk("MARK", mark),
                          iff_chunk("INST", inst), iff_chunk("SSND", ssnd)})
        form.insert(form.end(), c.begin(), c.end());
    return iff_chunk("FORM", form);
}

std::vector<std::byte> pack_typhoon_voice(std::string_view wave_name) {
    std::vector<std::byte> vinf(16U, std::byte{0});
    vinf[15U] = std::byte{1};
    std::vector<std::byte> parm(64U, std::byte{0});
    parm[1U] = std::byte{108};
    parm[3U] = std::byte{127};
    parm[14U] = std::byte{254}; // Normal trigger
    parm[24U] = parm[25U] = parm[26U] = parm[27U] = std::byte{127};
    std::vector<std::byte> wref(20U, std::byte{0});
    for (std::size_t i = 0U; i < std::min<std::size_t>(wave_name.size(), 8U); ++i)
        wref[i] = static_cast<std::byte>(wave_name[i]);
    wref[11U] = std::byte{1};
    const auto splt = iff_chunk("Splt", iff_chunk("Wave", wref));
    auto grop_body = iff_chunk("Parm", parm);
    grop_body.insert(grop_body.end(), splt.begin(), splt.end());
    std::vector<std::byte> body{std::byte{'T'}, std::byte{'Y'}, std::byte{'P'}, std::byte{'V'}};
    const auto vinf_chunk = iff_chunk("VInf", vinf);
    const auto grop_chunk = iff_chunk("Grop", grop_body);
    body.insert(body.end(), vinf_chunk.begin(), vinf_chunk.end());
    body.insert(body.end(), grop_chunk.begin(), grop_chunk.end());
    return iff_chunk("FORM", body);
}

void write_bytes(const std::filesystem::path &path, std::span<const std::byte> data) {
    std::ofstream file{path, std::ios::binary | std::ios::trunc};
    file.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    ASSERT_TRUE(file.good());
}
} // namespace

TEST_F(ConversionFiles, ShortTerminalLoopSynchronizesWaveAndSampleAndReportsClippingFallback) {
    constexpr std::uint32_t attack = 1013U, period = 71U;
    for (const bool clipping : {false, true}) {
        const std::uint32_t expected_start = clipping ? 972U : 1313U;
        const std::uint32_t expected_len = clipping ? 69U : 341U;
        const std::string tag = clipping ? "clip" : "clean";

        // 1. Stock Yamaha OS TX16W HIERARCHY conversion
        const auto stock_dir = root / ("stock-" + tag);
        std::filesystem::create_directories(stock_dir);
        write_bytes(stock_dir / "OBOE.W01", pack_tx16w_wave(attack, period, clipping));
        std::vector<std::byte> setup(1536U, std::byte{0}), voices(8704U, std::byte{0}), perf(5120U, std::byte{0});
        for (auto *buf : {&setup, &voices, &perf})
            for (std::size_t i = 0U; i < 6U; ++i)
                (*buf)[i] = static_cast<std::byte>("LM8953"[i]);
        for (std::size_t i = 0U; i < 4U; ++i)
            setup[0xF7U + i] = static_cast<std::byte>("OBOE"[i]);
        for (std::size_t i = 0U; i < 5U; ++i)
            voices[0x96U + i] = static_cast<std::byte>("Voice"[i]);
        voices[0x11U] = std::byte{36};
        voices[0x12U] = std::byte{96};
        for (std::size_t i = 1U; i < 32U; ++i)
            voices[0x11U + 4U * i] = voices[0x12U + 4U * i] = std::byte{0xff};
        voices[0x1251U] = std::byte{76};
        for (std::size_t i = 0U; i < 6U; ++i)
            voices[0x127EU + i] = static_cast<std::byte>("Timbre"[i]);
        for (std::size_t i = 0U; i < 4U; ++i)
            perf[0x88U + i] = static_cast<std::byte>("Perf"[i]);
        write_bytes(stock_dir / "SET.S01", setup);
        write_bytes(stock_dir / "SET.V01", voices);
        write_bytes(stock_dir / "SET.U01", perf);

        axk::conversion::FileRequest stock_req = request;
        stock_req.sources = {stock_dir};
        stock_req.options = {{"mode", "HIERARCHY"}};
        auto stock_plan = axk::conversion::FilePlan::prepare(stock_req);
        ASSERT_TRUE(stock_plan) << stock_plan.error().message;
        ASSERT_TRUE(stock_plan->report().executable);
        const bool has_stock_clip = std::ranges::any_of(stock_plan->report().issues, [](const auto &i) {
            return i.code == "tx16w.loop_period_clipping" && i.impact == axk::conversion::Impact::loss;
        });
        EXPECT_EQ(has_stock_clip, clipping);
        const auto wave_action =
            std::ranges::find_if(stock_plan->report().actions, [](const auto &a) { return a.kind == "wave-data"; });
        ASSERT_NE(wave_action, stock_plan->report().actions.end());
        auto detail_value = [&](std::string_view label) -> std::string {
            const auto it = std::ranges::find_if(wave_action->details, [&](const auto &d) { return d.label == label; });
            return it == wave_action->details.end() ? std::string{} : it->value;
        };
        EXPECT_EQ(detail_value("Loop start"), std::to_string(expected_start)) << tag;
        EXPECT_EQ(detail_value("Loop frames"), std::to_string(expected_len)) << tag;
        const auto stock_out = root / ("stock-" + tag + ".hds");
        ASSERT_TRUE(stock_plan->apply(stock_out, acknowledgements(stock_plan->report())));

        auto stock_media = axk::open_media(stock_out);
        ASSERT_TRUE(stock_media);
        auto stock_inv = axk::build_media_inventory(*stock_media);
        ASSERT_TRUE(stock_inv);
        bool saw_smpl = false, saw_sbnk = false;
        for (const auto &entry : stock_inv->objects) {
            auto obj = axk::load_media_object(*stock_media, entry);
            ASSERT_TRUE(obj);
            if (const auto *smpl = std::get_if<axk::CurrentSmpl>(&obj->decoded.payload)) {
                saw_smpl = true;
                EXPECT_EQ(smpl->loop_start_frame.value, expected_start) << tag;
                EXPECT_EQ(smpl->loop_length_frames.value, expected_len) << tag;
            } else if (const auto *sbnk = std::get_if<axk::CurrentSbnk>(&obj->decoded.payload)) {
                saw_sbnk = true;
                EXPECT_EQ(sbnk->left.loop_start_frame, expected_start) << tag;
                EXPECT_EQ(sbnk->left.loop_length_frames, expected_len) << tag;
            }
        }
        EXPECT_TRUE(saw_smpl && saw_sbnk);

        // 2. Typhoon HIERARCHY conversion
        const auto typ_dir = root / ("typhoon-" + tag);
        std::filesystem::create_directories(typ_dir);
        write_bytes(typ_dir / "OBOE.A01", pack_typhoon_wave(attack, period, clipping));
        write_bytes(typ_dir / "OBOE.O01", pack_typhoon_voice("OBOE"));

        axk::conversion::FileRequest typ_req = request;
        typ_req.profile_id = "nuedge.typhoon-to-a-series";
        typ_req.sources = {typ_dir};
        typ_req.options = {{"mode", "HIERARCHY"}};
        auto typ_plan = axk::conversion::FilePlan::prepare(typ_req);
        ASSERT_TRUE(typ_plan) << typ_plan.error().message;
        ASSERT_TRUE(typ_plan->report().executable);
        const bool has_typ_clip = std::ranges::any_of(typ_plan->report().issues, [](const auto &i) {
            return i.code == "typhoon.loop-period-clipping" && i.impact == axk::conversion::Impact::loss;
        });
        EXPECT_EQ(has_typ_clip, clipping);
        const auto typ_out = root / ("typhoon-" + tag + ".hds");
        ASSERT_TRUE(typ_plan->apply(typ_out, acknowledgements(typ_plan->report())));

        auto typ_media = axk::open_media(typ_out);
        ASSERT_TRUE(typ_media);
        auto typ_inv = axk::build_media_inventory(*typ_media);
        ASSERT_TRUE(typ_inv);
        saw_smpl = saw_sbnk = false;
        for (const auto &entry : typ_inv->objects) {
            auto obj = axk::load_media_object(*typ_media, entry);
            ASSERT_TRUE(obj);
            if (const auto *smpl = std::get_if<axk::CurrentSmpl>(&obj->decoded.payload)) {
                saw_smpl = true;
                EXPECT_EQ(smpl->loop_start_frame.value, expected_start) << tag;
                EXPECT_EQ(smpl->loop_length_frames.value, expected_len) << tag;
            } else if (const auto *sbnk = std::get_if<axk::CurrentSbnk>(&obj->decoded.payload)) {
                saw_sbnk = true;
                EXPECT_EQ(sbnk->left.loop_start_frame, expected_start) << tag;
                EXPECT_EQ(sbnk->left.loop_length_frames, expected_len) << tag;
            }
        }
        EXPECT_TRUE(saw_smpl && saw_sbnk);
    }
}
