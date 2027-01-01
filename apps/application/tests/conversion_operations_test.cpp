#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/application/alteration_journal.hpp"
#include "axklib/application/conversions.hpp"
#include "axklib/application/download_archives.hpp"
#include "axklib/application/image_sessions.hpp"
#include "axklib/application/uploads.hpp"
#include "axklib/media.hpp"
#include "axklib/writer.hpp"
#include "axklib/writer_internal.hpp"

namespace {
using Json = nlohmann::json;
using namespace axk::app;

std::filesystem::path unique_temp_path(std::string_view prefix) {
    static std::atomic<std::uint64_t> counter{0U};
    std::random_device random;
    return std::filesystem::temp_directory_path() /
           (std::string{prefix} + "-" + std::to_string(random()) + "-" + std::to_string(random()) + "-" +
            std::to_string(counter.fetch_add(1U, std::memory_order_relaxed)));
}

class ConversionOperations : public testing::Test {
  protected:
    std::filesystem::path root = unique_temp_path("axklib-conversion-operations-test");
    std::optional<Sandbox> sandbox;
    OperationRegistry registry = make_operation_registry();
    PathReservationCoordinator reservations;
    std::unique_ptr<UploadStore> uploads;
    std::unique_ptr<ImageSessionManager> images;
    std::unique_ptr<AlterationJournalStore> journals;
    std::unique_ptr<JobManager> jobs;
    std::unique_ptr<DownloadArchiveStore> downloads;
    std::unique_ptr<ConversionService> service;
    OperationContext context{};
    ImageSessionSummary workspace;

    virtual bool writable() const { return true; }

    void SetUp() override {
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        const axk::HdsBuildManifest manifest{"1.0", 4U * 1024U * 1024U, {{"Disk", {{"Samples", {}, {}, {}, {}}}}}};
        ASSERT_TRUE(axk::write_hds_image(manifest, root / "target.hds", false));
        std::vector<char> bytes(35U);
        std::ranges::copy(std::string_view{"LM8953"}, bytes.begin());
        bytes[22] = static_cast<char>(0xc9);
        bytes[23] = bytes[24] = 2;
        bytes[32] = 0x7f;
        bytes[33] = static_cast<char>(0xf0);
        bytes[34] = static_cast<char>(0x80);
        {
            std::ofstream output{root / "TONE.W01", std::ios::binary};
            output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        auto created = Sandbox::create({{"root", "Root", root, writable()}});
        ASSERT_TRUE(created);
        sandbox.emplace(std::move(*created));
        uploads = std::make_unique<UploadStore>(root / "uploads", 16U * 1024U * 1024U, 8U * 1024U * 1024U, 8U,
                                                1024U * 1024U, std::chrono::minutes{15});
        images = std::make_unique<ImageSessionManager>(*sandbox, 8U, 200U, std::chrono::minutes{15},
                                                       std::chrono::steady_clock::now, &reservations);
        journals = std::make_unique<AlterationJournalStore>(root / "journals");
        jobs = std::make_unique<JobManager>(registry, 1U, 1U, 8U, 16U);
        downloads = std::make_unique<DownloadArchiveStore>(root / "downloads", 16U * 1024U * 1024U, 8U * 1024U * 1024U,
                                                           16U, std::chrono::minutes{15});
        service = std::make_unique<ConversionService>(*sandbox, *uploads, *images, *journals, *jobs, *downloads);
        ASSERT_TRUE(service->bind(registry));
        context.owner_id = "owner";
        auto opened = images->open({{{"root", "target.hds"}, {"root", "TONE.W01"}}, {}}, "owner");
        ASSERT_TRUE(opened) << opened.error().message;
        workspace = *opened;
    }
    void TearDown() override {
        jobs->shutdown();
        service.reset();
        downloads.reset();
        jobs.reset();
        images.reset();
        uploads.reset();
        journals.reset();
        std::filesystem::remove_all(root);
    }
    Json request(bool native = true) const {
        Json source = {{"kind", "DOCUMENT"},
                       {"imageId", workspace.image_id},
                       {"documentId", "document-tx16w-source-2"},
                       {"expectedRevision", 1}};
        if (!native)
            source = {{"kind", "SOURCES"},
                      {"sources", Json::array({{{"kind", "FILE"},
                                                {"file", {{"rootId", "root"}, {"relativePath", "TONE.W01"}}}}})}};
        return {{"profileId", "yamaha.tx16w-to-a-series"},
                {"source", source},
                {"destination",
                 {{"imageId", workspace.image_id},
                  {"documentId", "document-a-series-source-1"},
                  {"expectedRevision", 1},
                  {"selection", {{"kind", "EXISTING_VOLUME"}, {"partitionIndex", 0}, {"volumeName", "Samples"}}}}},
                {"options", {{"mode", "WAVE_DATA_ONLY"}}},
                {"fidelity", "BEST"}};
    }
    void native_file(std::string_view name, std::size_t size, bool setup = false) {
        std::vector<char> bytes(size);
        std::ranges::copy(std::string_view{"LM8953"}, bytes.begin());
        if (setup)
            std::ranges::copy(std::string_view{"TONE"}, bytes.begin() + 0xf7);
        std::filesystem::create_directories((root / name).parent_path());
        std::ofstream out{root / name, std::ios::binary};
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(out);
    }
    static Json source(std::string_view path) {
        return {{"kind", "FILE"}, {"file", {{"rootId", "root"}, {"relativePath", path}}}};
    }
    JobSnapshot wait(const std::string &id) {
        for (std::size_t count = 0U; count < 5000U; ++count) {
            auto current = jobs->status(id, "owner");
            if (!current) {
                ADD_FAILURE() << current.error().message;
                return {};
            }
            if (is_terminal(current->state))
                return *current;
            std::this_thread::sleep_for(std::chrono::milliseconds{1});
        }
        ADD_FAILURE() << "conversion job timed out";
        return {};
    }
    Json acknowledge(const Json &plan) const {
        Json ids = Json::array();
        for (const auto &issue : plan.at("report").at("issues"))
            if (issue.contains("decision"))
                ids.push_back(issue.at("id"));
        return {{"acknowledgedIssueIds", ids}};
    }
};

TEST_F(ConversionOperations, NativeSourceAndDestinationInOneWorkspacePrepareAndCommitWithoutDeadlock) {
    auto job = jobs->submit("conversions.prepare", request(), context);
    ASSERT_TRUE(job);
    auto prepared = wait(job->job_id);
    ASSERT_EQ(prepared.state, JobState::completed) << (prepared.error ? prepared.error->message : "");
    ASSERT_TRUE(prepared.result);
    const auto &plan = *prepared.result;
    EXPECT_TRUE(plan.at("jobId").is_null());
    EXPECT_TRUE(plan.at("report").at("executable").get<bool>());
    EXPECT_EQ(images->inspect(workspace.image_id, "owner")->revision, 1U);
    const auto id = plan.at("planId").get<std::string>();
    ASSERT_EQ(acknowledge(plan).at("acknowledgedIssueIds"), Json::array());
    EXPECT_FALSE(service->execute(id, {{"acknowledgedIssueIds", Json::array({"unknown"})}}, context));
    auto execution = service->execute(id, acknowledge(plan), context);
    ASSERT_TRUE(execution) << execution.error().message;
    auto repeated = service->execute(id, acknowledge(plan), context);
    ASSERT_TRUE(repeated);
    EXPECT_EQ(repeated->job_id, execution->job_id);
    auto completed = wait(execution->job_id);
    ASSERT_EQ(completed.state, JobState::completed) << (completed.error ? completed.error->message : "");
    EXPECT_EQ(completed.result->at("revision"), 2U);
    EXPECT_EQ(images->inspect(workspace.image_id, "owner")->documents.size(), 2U);
    EXPECT_EQ(service->execute(id, acknowledge(plan), context)->job_id, execution->job_id);
    EXPECT_EQ(service->plan(id, "owner")->at("jobId"), execution->job_id);
}

TEST_F(ConversionOperations, ExplicitSourcePreparationIsReadOnlyAndRejectsChangedSources) {
    auto prepared = registry.invoke("conversions.prepare", request(false), context);
    ASSERT_TRUE(prepared) << prepared.error().message;
    const auto id = prepared->at("planId").get<std::string>();
    EXPECT_FALSE(service->plan(id, "other"));
    EXPECT_TRUE(images->inspect(workspace.image_id, "owner"));
    {
        std::ofstream changed{root / "TONE.W01", std::ios::binary | std::ios::app};
        changed << 'x';
    }
    auto execution = service->execute(id, acknowledge(*prepared), context);
    ASSERT_TRUE(execution);
    auto completed = wait(execution->job_id);
    EXPECT_EQ(completed.state, JobState::failed);
    EXPECT_EQ(service->execute(id, acknowledge(*prepared), context)->job_id, execution->job_id);
}

TEST_F(ConversionOperations, NewVolumePlanCannotPublishAfterAnotherConversionChangesThePartition) {
    auto input = request(false);
    auto &selection = input["destination"]["selection"];
    selection["kind"] = "CREATE_VOLUME";
    selection["volumeName"] = "First";
    const auto first = registry.invoke("conversions.prepare", input, context);
    ASSERT_TRUE(first) << first.error().message;
    selection["volumeName"] = "Stale";
    const auto stale = registry.invoke("conversions.prepare", input, context);
    ASSERT_TRUE(stale) << stale.error().message;
    ASSERT_EQ(images->inspect(workspace.image_id, "owner")->revision, 1U);

    const auto run = [&](const Json &plan) {
        return service->execute(plan.at("planId").get<std::string>(), acknowledge(plan), context);
    };
    const auto commit = run(*first);
    ASSERT_TRUE(commit) << commit.error().message;
    ASSERT_EQ(wait(commit->job_id).state, JobState::completed);
    const ImageDocumentRef destination{workspace.image_id, "document-a-series-source-1"};
    const auto fingerprint = [&]() {
        auto image = images->begin_read(destination, "owner", 2U);
        return image.value().content_fingerprint({});
    };
    const auto before = fingerprint();
    ASSERT_TRUE(before);
    const auto retry = run(*stale);
    ASSERT_TRUE(retry) << retry.error().message;
    EXPECT_EQ(wait(retry->job_id).state, JobState::failed);
    EXPECT_EQ(images->inspect(workspace.image_id, "owner")->revision, 2U);
    EXPECT_EQ(fingerprint().value(), *before);
}

TEST_F(ConversionOperations, NativeSnapshotDoesNotRetainAnAccessLockAndClosedWorkspaceCannotExecute) {
    auto snapshot = images->native_snapshot({workspace.image_id, "document-tx16w-source-2"}, "owner", 1U);
    ASSERT_TRUE(snapshot);
    EXPECT_TRUE(images->inspect(workspace.image_id, "owner"));
    auto prepared = registry.invoke("conversions.prepare", request(), context);
    ASSERT_TRUE(prepared) << prepared.error().message;
    ASSERT_TRUE(images->close(workspace.image_id, "owner"));
    EXPECT_FALSE(snapshot->verify_current({}));
    auto execution = service->execute(prepared->at("planId").get<std::string>(), acknowledge(*prepared), context);
    ASSERT_TRUE(execution);
    EXPECT_EQ(wait(execution->job_id).state, JobState::failed);
}

TEST_F(ConversionOperations, RejectsObsoleteFieldsAndStrictLossAndPagesReviewDetails) {
    auto input = request();
    input["legacy"] = true;
    EXPECT_FALSE(registry.invoke("conversions.prepare", input, context));
    input.erase("legacy");
    input["fidelity"] = "STRICT";
    auto strict = registry.invoke("conversions.prepare", input, context);
    ASSERT_TRUE(strict) << strict.error().message;
    EXPECT_FALSE(strict->at("report").at("executable").get<bool>());
    EXPECT_FALSE(service->execute(strict->at("planId").get<std::string>(), acknowledge(*strict), context));
    ASSERT_TRUE(service->release(strict->at("planId").get<std::string>(), "owner"));
    auto prepared = registry.invoke("conversions.prepare", request(), context);
    ASSERT_TRUE(prepared) << prepared.error().message;
    auto page = service->plan(prepared->at("planId").get<std::string>(), "owner", 0U, 1U);
    ASSERT_TRUE(page);
    EXPECT_EQ(page->at("report").at("issues").size(), 1U);
    EXPECT_FALSE(page->at("report").at("actions").front().at("details").empty());
    EXPECT_EQ(images->inspect(workspace.image_id, "owner")->revision, 1U);
}

TEST_F(ConversionOperations, RejectsUnknownUploadSourceFieldsBeforeResourceLookup) {
    for (const bool nested : {false, true}) {
        auto input = request();
        Json source = {{"kind", "UPLOAD"}, {"upload", {{"uploadId", "missing"}}}};
        (nested ? source["upload"] : source)["obsolete"] = true;
        input["source"] = {{"kind", "SOURCES"}, {"sources", Json::array({source})}};
        const auto prepared = registry.invoke("conversions.prepare", input, context);
        ASSERT_FALSE(prepared);
        EXPECT_EQ(prepared.error().code, "invalid_request");
    }
}

class ReadOnlyConversionOperations : public ConversionOperations {
    bool writable() const override { return false; }
};

TEST_F(ReadOnlyConversionOperations, RejectsReadOnlyDestinationBeforeOfferingAnExecutablePlan) {
    const auto prepared = registry.invoke("conversions.prepare", request(), context);
    ASSERT_FALSE(prepared);
    EXPECT_EQ(prepared.error().code, "image_mutation_unsupported");
    EXPECT_EQ(images->inspect(workspace.image_id, "owner")->revision, 1U);
}

} // namespace

TEST_F(ConversionOperations, ResolvesOnlyUniqueCompanionsBesideTheFirstWorkspaceFile) {
    native_file("SET.S01", 1536U, true);
    native_file("SET.V01", 8704U);
    const auto resolved =
        registry.invoke("images.companionSources.resolve", {{"sources", Json::array({source("SET.S01")})}}, context);
    ASSERT_TRUE(resolved) << resolved.error().message;
    ASSERT_EQ(resolved->at("members").size(), 3U);
    EXPECT_EQ(resolved->at("members").front().at("origin"), "SELECTED");
    EXPECT_EQ(resolved->at("members").at(1).at("origin"), "AUTO_ADDED");
    EXPECT_TRUE(resolved->at("requirements").empty());
    EXPECT_EQ(images->inspect(workspace.image_id, "owner")->revision, workspace.revision);
}

TEST_F(ConversionOperations, ResolvingCompanionsPreservesExplicitOrderAndExclusions) {
    native_file("SET.S01", 1536U, true);
    native_file("SET.V01", 8704U);
    const auto resolved =
        registry.invoke("images.companionSources.resolve",
                        {{"sources", Json::array({source("TONE.W01"), source("SET.S01"), source("SET.V01")})},
                         {"exclusions", Json::array({source("TONE.W01")})}},
                        context);
    ASSERT_TRUE(resolved) << resolved.error().message;
    ASSERT_EQ(resolved->at("members").size(), 3U);
    EXPECT_EQ(resolved->at("members").front().at("source"), source("TONE.W01"));
    const auto removed = registry.invoke(
        "images.companionSources.resolve",
        {{"sources", Json::array({source("SET.S01")})}, {"exclusions", Json::array({source("TONE.W01")})}}, context);
    ASSERT_TRUE(removed) << removed.error().message;
    EXPECT_EQ(removed->at("members").size(), 2U);
    EXPECT_FALSE(removed->at("requirements").empty());
}

TEST_F(ConversionOperations, DoesNotChooseAmongAmbiguousCompanionsOrSearchOtherFolders) {
    native_file("SET.S01", 1536U, true);
    native_file("SET.V01", 8704U);
    std::filesystem::create_directory(root / "duplicate");
    std::filesystem::copy_file(root / "TONE.W01", root / "duplicate/TONE.W01");
    const auto resolved = registry.invoke(
        "images.companionSources.resolve",
        {{"sources", Json::array({source("SET.S01")})},
         {"searchNearby", false},
         {"candidates", Json::array({source("SET.V01"), source("TONE.W01"), source("duplicate/TONE.W01")})}},
        context);
    ASSERT_TRUE(resolved) << resolved.error().message;
    EXPECT_EQ(resolved->at("members").size(), 2U);
    EXPECT_TRUE(std::ranges::any_of(resolved->at("requirements"),
                                    [](const auto &item) { return item.at("state") == "AMBIGUOUS"; }));
    const auto outside = registry.invoke("images.companionSources.resolve",
                                         {{"sources", Json::array({source("../outside.img")})}}, context);
    EXPECT_FALSE(outside);
}

TEST_F(ConversionOperations, CompanionResolutionDeduplicatesFilesystemIdentitiesNotBasenames) {
    native_file("SET.S01", 1536U, true);
    native_file("SET.V01", 8704U);
    std::filesystem::create_hard_link(root / "TONE.W01", root / "ALIAS.W01");
    const auto resolved = registry.invoke(
        "images.companionSources.resolve",
        {{"sources", Json::array({source("TONE.W01"), source("ALIAS.W01"), source("SET.S01"), source("SET.V01")})},
         {"searchNearby", false}},
        context);
    ASSERT_TRUE(resolved) << resolved.error().message;
    EXPECT_EQ(resolved->at("members").size(), 3U);
}

TEST_F(ConversionOperations, CompleteExplicitSetsDoNotRediscoverAmbiguousSiblingSuppliers) {
    native_file("SET.S01", 1536U, true);
    native_file("SET.V01", 8704U);
    std::filesystem::create_directories(root / "duplicate");
    std::filesystem::copy_file(root / "TONE.W01", root / "duplicate/TONE.W01");
    const auto resolved =
        registry.invoke("images.companionSources.resolve",
                        {{"sources", Json::array({source("SET.S01"), source("SET.V01"), source("TONE.W01")})},
                         {"candidates", Json::array({source("duplicate/TONE.W01")})}},
                        context);
    ASSERT_TRUE(resolved) << resolved.error().message;
    EXPECT_EQ(resolved->at("members").size(), 3U);
    EXPECT_TRUE(resolved->at("requirements").empty());
}

TEST_F(ConversionOperations, CompanionResolutionRejectsCancellationForeignUploadsAndUnboundedDiscovery) {
    const auto upload =
        uploads->create({"other-owner", "disk.img", UploadKind::disk_image, "application/octet-stream", 1U, {}});
    ASSERT_TRUE(upload) << upload.error().message;
    const Json request{
        {"sources", Json::array({{{"kind", "UPLOAD"}, {"upload", {{"uploadId", upload->reference.upload_id}}}}})}};
    EXPECT_FALSE(registry.invoke("images.companionSources.resolve", request, context));
    axk::CancellationSource cancellation;
    cancellation.cancel();
    auto cancelled_context = context;
    cancelled_context.cancellation = cancellation.token();
    const auto cancelled = registry.invoke("images.companionSources.resolve", request, cancelled_context);
    ASSERT_FALSE(cancelled);
    EXPECT_EQ(cancelled.error().code, "operation_cancelled");
    native_file("SET.S01", 1536U, true);
    for (std::size_t index = 0U; index < 17U; ++index) {
        const auto path = root / ("candidate-" + std::to_string(index) + ".img");
        std::ofstream(path).close();
        std::filesystem::resize_file(path, 4U * 1024U * 1024U);
    }
    const auto limited =
        registry.invoke("images.companionSources.resolve", {{"sources", Json::array({source("SET.S01")})}}, context);
    ASSERT_FALSE(limited);
    EXPECT_EQ(limited.error().code, "companion_discovery_limit");
}

namespace {

void write_be16_at(std::vector<std::byte> &bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::byte>(value >> 8U);
    bytes[offset + 1U] = static_cast<std::byte>(value & 0xffU);
}

void write_be32_at(std::vector<std::byte> &bytes, std::size_t offset, std::uint32_t value) {
    write_be16_at(bytes, offset, static_cast<std::uint16_t>(value >> 16U));
    write_be16_at(bytes, offset + 2U, static_cast<std::uint16_t>(value));
}

void write_ascii_at(std::vector<std::byte> &bytes, std::size_t offset, std::string_view value) {
    for (std::size_t i = 0U; i < value.size(); ++i)
        bytes[offset + i] = static_cast<std::byte>(value[i]);
}

std::vector<std::byte> make_a_series_continued_fat(std::uint16_t index, bool final_disk, std::string set_name,
                                                   std::string_view wave_name, std::uint8_t seed = 0x10U) {
    std::vector<std::byte> segment(0xaeU);
    write_ascii_at(segment, 0U, "FSFSDEV3SPLX");
    write_ascii_at(segment, 0x0cU, "SMPL");
    write_be32_at(segment, 0x10U, 0xacU);
    write_be32_at(segment, 0x14U, 3U);
    write_be32_at(segment, 0x18U, 0x7cU);
    write_be32_at(segment, 0x1cU, 4U);
    write_be32_at(segment, 0x20U, 2U);
    write_be32_at(segment, 0x24U, static_cast<std::uint32_t>((index - 1U) * 2U));
    write_be16_at(segment, 0x28U, 32000U);
    write_be16_at(segment, 0x2aU, 2U);
    std::fill(segment.begin() + 0x32, segment.begin() + 0x42, std::byte{' '});
    write_ascii_at(segment, 0x32U, wave_name);
    segment[0x84U] = std::byte{0x30};
    write_be16_at(segment, 0x8cU, 32000U);
    write_be32_at(segment, 0x96U, 2U);
    write_be32_at(segment, 0x9eU, 2U);
    segment[0xacU] = static_cast<std::byte>(seed + index);
    segment[0xadU] = static_cast<std::byte>(seed + index + 1U);

    axk::detail::PreparedMediaImage image;
    image.objects.emplace_back(axk::ObjectType::smpl, std::string{wave_name}, std::move(segment));
    image.objects.back().fat_filename = std::format("{:_<8}.004", wave_name.substr(0U, 8U));
    const std::string marker = final_disk ? "A3000E.SYM" : "A3000F.SYM";
    image.retained_files.push_back({final_disk ? "A3000E_S.005" : "A3000F_S.005", {}});
    image.floppy_catalog = axk::YamahaFloppyCatalog{
        set_name + std::format("{:02}", index),
        {{5U, "\\" + marker}, {4U, std::format(R"(\SMPL\{:<16}{:02})", wave_name.substr(0U, 16U), index)}},
        {"\\OTHERS", "\\SMPL"}};
    auto built = axk::detail::build_fat12_image(image, {});
    EXPECT_TRUE(built) << built.error().message;
    return built ? std::move(*built) : std::vector<std::byte>{};
}

void write_bytes_file(const std::filesystem::path &path, const std::vector<std::byte> &bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out{path, std::ios::binary};
    ASSERT_TRUE(out);
    out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    ASSERT_TRUE(out);
}

void unpack_fat_to_directory(const std::vector<std::byte> &fat_bytes, const std::filesystem::path &dir) {
    std::filesystem::create_directories(dir);
    auto fat = axk::FatImage::open(std::make_shared<axk::MemoryReader>(fat_bytes), "member.ima");
    ASSERT_TRUE(fat) << fat.error().message;
    for (const auto &file : fat->files()) {
        auto data = fat->read_file(file);
        ASSERT_TRUE(data) << data.error().message;
        write_bytes_file(dir / file.path, *data);
    }
}

} // namespace

TEST_F(ConversionOperations, ResolvesASeriesContinuedFloppyFilesAndDisambiguatesBlankLabels) {
    const std::string blank(14U, ' ');
    write_bytes_file(root / "a-series/setA_1.ima", make_a_series_continued_fat(1U, false, blank, "KIT_A", 0x10U));
    write_bytes_file(root / "a-series/setA_2.ima", make_a_series_continued_fat(2U, true, blank, "KIT_A", 0x10U));
    write_bytes_file(root / "a-series/setB_1.ima", make_a_series_continued_fat(1U, false, blank, "PAD_B", 0x50U));
    write_bytes_file(root / "a-series/setB_2.ima", make_a_series_continued_fat(2U, true, blank, "PAD_B", 0x50U));

    const auto resolved = registry.invoke(
        "images.companionSources.resolve",
        {{"formatId", "yamaha.a-series"}, {"sources", Json::array({source("a-series/setA_1.ima")})}}, context);
    ASSERT_TRUE(resolved) << resolved.error().message;
    ASSERT_EQ(resolved->at("members").size(), 2U);
    EXPECT_EQ(resolved->at("members").at(0).at("origin"), "SELECTED");
    EXPECT_EQ(resolved->at("members").at(1).at("origin"), "AUTO_ADDED");
    EXPECT_EQ(resolved->at("members").at(1).at("source"), source("a-series/setA_2.ima"));
    EXPECT_TRUE(resolved->at("requirements").empty());

    // Respect exclusions when user removed the auto-added companion.
    const auto excluded = registry.invoke("images.companionSources.resolve",
                                          {{"formatId", "yamaha.a-series"},
                                           {"sources", Json::array({source("a-series/setA_1.ima")})},
                                           {"exclusions", Json::array({source("a-series/setA_2.ima")})}},
                                          context);
    ASSERT_TRUE(excluded) << excluded.error().message;
    ASSERT_EQ(excluded->at("members").size(), 1U);
    ASSERT_EQ(excluded->at("requirements").size(), 1U);
    EXPECT_EQ(excluded->at("requirements").at(0).at("state"), "MISSING");
}

TEST_F(ConversionOperations, ResolvesASeriesLeafDirectoriesAndShortCircuitsCompleteParentFolders) {
    const auto d1 = make_a_series_continued_fat(1U, false, "DIR FLOPPY    ", "LEAD", 0x20U);
    const auto d2 = make_a_series_continued_fat(2U, true, "DIR FLOPPY    ", "LEAD", 0x20U);
    unpack_fat_to_directory(d1, root / "a-dirs/DISK_1");
    unpack_fat_to_directory(d2, root / "a-dirs/DISK_2");

    auto dir_ref = [](std::string_view rel) {
        return Json{{"kind", "DIRECTORY"}, {"directory", {{"rootId", "root"}, {"relativePath", rel}}}};
    };

    // Selecting incomplete leaf DISK_2 auto-adds sibling leaf DISK_1.
    const auto resolved = registry.invoke(
        "images.companionSources.resolve",
        {{"formatId", "yamaha.a-series"}, {"sources", Json::array({dir_ref("a-dirs/DISK_2")})}}, context);
    ASSERT_TRUE(resolved) << resolved.error().message;
    ASSERT_EQ(resolved->at("members").size(), 2U);
    EXPECT_EQ(resolved->at("members").at(0).at("origin"), "SELECTED");
    EXPECT_EQ(resolved->at("members").at(1).at("origin"), "AUTO_ADDED");
    EXPECT_EQ(resolved->at("members").at(1).at("source"), dir_ref("a-dirs/DISK_1"));
    EXPECT_TRUE(resolved->at("requirements").empty());

    // Selecting the complete parent folder short-circuits cleanly without sibling discovery.
    const auto parent =
        registry.invoke("images.companionSources.resolve",
                        {{"formatId", "yamaha.a-series"}, {"sources", Json::array({dir_ref("a-dirs")})}}, context);
    ASSERT_TRUE(parent) << parent.error().message;
    ASSERT_EQ(parent->at("members").size(), 1U);
    EXPECT_EQ(parent->at("members").at(0).at("origin"), "SELECTED");
    EXPECT_TRUE(parent->at("requirements").empty());

    // Reject mixed DIRECTORY and FILE sources.
    const auto mixed = registry.invoke(
        "images.companionSources.resolve",
        {{"formatId", "yamaha.a-series"}, {"sources", Json::array({dir_ref("a-dirs/DISK_1"), source("TONE.W01")})}},
        context);
    ASSERT_FALSE(mixed);
    EXPECT_EQ(mixed.error().code, "invalid_request");
}
