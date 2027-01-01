#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "axklib/application/alteration_journal.hpp"
#include "axklib/application/application_operations.hpp"
#include "axklib/application/convert_with_moss_service.hpp"
#include "axklib/application/download_archives.hpp"
#include "axklib/application/image_sessions.hpp"
#include "axklib/application/path_reservations.hpp"
#include "axklib/application/uploads.hpp"
#include "axklib/utf8.hpp"
#include "axklib/writer.hpp"
#include "convert_with_moss_operations_internal.hpp"

namespace {

using Json = nlohmann::json;

struct ScopedEnv {
    std::string key;
    std::optional<std::string> previous;

    ScopedEnv(std::string k, const std::string &value) : key(std::move(k)) {
#if defined(_WIN32)
        char *buf = nullptr;
        std::size_t len = 0;
        if (_dupenv_s(&buf, &len, key.c_str()) == 0 && buf != nullptr) {
            previous = std::string{buf};
            std::free(buf);
        }
        _putenv_s(key.c_str(), value.c_str());
#else
        if (const char *raw = std::getenv(key.c_str()))
            previous = std::string{raw};
        ::setenv(key.c_str(), value.c_str(), 1);
#endif
    }

    ~ScopedEnv() {
#if defined(_WIN32)
        _putenv_s(key.c_str(), previous ? previous->c_str() : "");
#else
        if (previous)
            ::setenv(key.c_str(), previous->c_str(), 1);
        else
            ::unsetenv(key.c_str());
#endif
    }
};

struct TempWorkspace {
    std::filesystem::path root;

    explicit TempWorkspace(const std::string &tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = std::filesystem::temp_directory_path() / ("axk_cwm_ops_" + tag + "_" + std::to_string(stamp));
        std::filesystem::create_directories(root / "workspace");
        std::filesystem::create_directories(root / "state");
        std::filesystem::create_directories(root / "staging");
    }

    ~TempWorkspace() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
};

std::filesystem::path fixture_hds_path() {
    return std::filesystem::path{AXK_SOURCE_ROOT} / "tests" / "fixtures" / "images" / "sampler-authored" /
           "HD00_512_single_sbnk_authored.hds";
}

std::filesystem::path helper_executable() { return std::filesystem::path{AXK_EXTERNAL_PROCESS_TEST_HELPER}; }

struct RecordingProgressSink final : axk::ProgressSink {
    std::vector<axk::Progress> updates;
    void report(const axk::Progress &update) noexcept override {
        try {
            updates.push_back(update);
        } catch (...) {
        }
    }
};

class ConvertWithMossTestHarness {
  public:
    explicit ConvertWithMossTestHarness(const std::string &tag, bool allow_local_paths = true)
        : temp_(tag), workspace_dir_(temp_.root / "workspace"), state_dir_(temp_.root / "state"),
          staging_dir_(temp_.root / "staging"), allow_local_paths_(allow_local_paths),
          sandbox_(*axk::app::Sandbox::create({{"ws1", "Workspace", workspace_dir_, true}})),
          uploads_(state_dir_ / "uploads", 64ULL * 1024ULL * 1024ULL, 16ULL * 1024ULL * 1024ULL, 64U, 1024U * 1024U,
                   std::chrono::seconds{600}),
          downloads_(state_dir_ / "downloads", 64ULL * 1024ULL * 1024ULL, 32ULL * 1024ULL * 1024ULL, 1000U,
                     std::chrono::seconds{600}),
          journals_(state_dir_ / "journals", 64ULL * 1024ULL * 1024ULL),
          images_(sandbox_, 8U, 500U, std::chrono::seconds{600}, std::chrono::steady_clock::now, &reservations_,
                  16ULL * 1024ULL * 1024ULL, 32U, nullptr),
          registry_(*axk::app::make_application_registry(sandbox_, uploads_)) {
        EXPECT_TRUE(axk::app::bind_session_application_operations(registry_, sandbox_, uploads_, images_, journals_,
                                                                  downloads_, {}, &staging_store_)
                        .has_value());
        EXPECT_TRUE(axk::app::bind_convert_with_moss_operations(
                        registry_, sandbox_, uploads_, images_, downloads_, staging_store_,
                        [this](const axk::CancellationToken &cancellation)
                            -> axk::app::Result<axk::app::ConvertWithMossRuntimeConfig> {
                            axk::app::ConvertWithMossResolutionInput in;
                            in.mode = axk::app::ConvertWithMossMode::custom;
                            in.configured_executable = helper_executable();
                            in.inspection_scratch_root = staging_dir_;
                            auto inspection = axk::app::inspect_convert_with_moss(in, cancellation);
                            return axk::app::ConvertWithMossRuntimeConfig{
                                .inspection = std::move(inspection),
                                .staging_directory = staging_dir_,
                                .allow_local_host_paths = allow_local_paths_,
                            };
                        })
                        .has_value());
    }

    TempWorkspace temp_;
    std::filesystem::path workspace_dir_;
    std::filesystem::path state_dir_;
    std::filesystem::path staging_dir_;
    bool allow_local_paths_;
    axk::app::Sandbox sandbox_;
    axk::app::UploadStore uploads_;
    axk::app::DownloadArchiveStore downloads_;
    axk::app::AlterationJournalStore journals_;
    axk::app::PathReservationCoordinator reservations_;
    axk::app::ImageSessionManager images_;
    axk::app::ConvertWithMossStagingStore staging_store_;
    axk::app::OperationRegistry registry_;
};

TEST(ConvertWithMossOperationsTest, ImportStagesVerifiedPackagesAndCommitsThroughPackageImportPipeline) {
    const ScopedEnv mode_env{"AXK_FAKE_CWM_MODE", "1"};
    const ScopedEnv require_lib_env{"AXK_FAKE_CWM_REQUIRE_LIBRARY", "1"};
    const ScopedEnv fixture_env{"AXK_FAKE_CWM_IMPORT_HDS", axk::text::path_to_utf8(fixture_hds_path())};

    ConvertWithMossTestHarness harness{"import_commit"};

    // Create a dummy source file in the workspace.
    const auto sfz_path = harness.workspace_dir_ / "Lead.sfz";
    {
        std::ofstream out{sfz_path};
        out << "<region> sample=lead.wav\n";
    }

    // Create a blank writable SFS target image in the workspace.
    axk::HdsBuildManifest manifest;
    manifest.schema_version = std::string{axk::build_manifest_schema_version};
    manifest.size_bytes = 8ULL * 1024ULL * 1024ULL;
    manifest.partitions.push_back({"PART 1", {}});
    const auto target_hds = harness.workspace_dir_ / "target.hds";
    ASSERT_TRUE(axk::write_hds_image(manifest, target_hds, true).has_value());

    axk::app::OperationContext ctx;
    ctx.owner_id = "loopback";
    ctx.request_id = "req-1";
    RecordingProgressSink progress;
    ctx.progress = &progress;
    std::vector<std::pair<axk::app::JobOutputStream, std::string>> console_lines;
    ctx.output = [&](axk::app::JobOutputStream stream, std::string_view line) {
        console_lines.emplace_back(stream, std::string{line});
    };

    // 1. Run convert_with_moss.import (omitting libraryName verifies automatic derivation & -l invocation)
    const Json import_req{
        {"sourceFormat", "sfz"},
        {"source", {{"kind", "WORKSPACE_FILE"}, {"fileRef", {{"rootId", "ws1"}, {"relativePath", "Lead.sfz"}}}}},
        {"sampleOutput", "STEREO"},
    };
    const auto import_res = harness.registry_.invoke("convert_with_moss.import", import_req, ctx);
    ASSERT_TRUE(import_res.has_value()) << import_res.error().code << ": " << import_res.error().message;
    ASSERT_FALSE(progress.updates.empty());
    EXPECT_EQ(progress.updates.back().completed, 100U);
    EXPECT_EQ(progress.updates.back().total, 100U);

    // Live stdout streaming must have captured ConvertWithMoss lines including derived library name.
    EXPECT_TRUE(std::ranges::any_of(console_lines, [](const auto &entry) {
        return entry.first == axk::app::JobOutputStream::stdout_stream &&
               entry.second.find("Writing library: Lead") != std::string::npos;
    }));

    const std::string staged_import_id = import_res->at("stagedImportId").get<std::string>();
    ASSERT_FALSE(staged_import_id.empty());
    EXPECT_EQ(import_res->at("libraryName").get<std::string>(), "Lead");
    ASSERT_TRUE(import_res->at("volumes").is_array());
    ASSERT_GE(import_res->at("volumes").size(), 1U);
    ASSERT_TRUE(import_res->at("items").is_array());
    ASSERT_GE(import_res->at("items").size(), 1U);
    EXPECT_FALSE(import_res->contains("packages"));
    const auto &first_vol = import_res->at("volumes").front();
    const std::string staged_vol_id = first_vol.at("stagedItemId").get<std::string>();
    EXPECT_TRUE(first_vol.at("valid").get<bool>());
    EXPECT_EQ(first_vol.at("rootKind").get<std::string>(), "VOLUME");
    EXPECT_FALSE(first_vol.contains("objects"));
    EXPECT_FALSE(first_vol.contains("relationships"));

    // Disk-backed staging run directory remains owned by ConvertWithMossStagingStore until release.
    const auto count_run_dirs = [&] {
        std::size_t count = 0U;
        for (const auto &entry : std::filesystem::directory_iterator(harness.staging_dir_)) {
            if (axk::text::path_to_utf8(entry.path().filename()).starts_with("cwm-import-"))
                ++count;
        }
        return count;
    };
    EXPECT_EQ(count_run_dirs(), 1U);

    // Owner isolation check: another owner cannot read or release the staged import.
    const std::vector<std::string> requested_ids{staged_vol_id};
    const auto wrong_owner =
        harness.staging_store_.build_selection_package(staged_import_id, requested_ids, "other-user");
    ASSERT_FALSE(wrong_owner.has_value());
    EXPECT_EQ(wrong_owner.error().code, "staged_import_not_found");

    // 2. Open the blank target image session.
    const auto opened = harness.registry_.invoke(
        "images.open",
        {{"sources", Json::array({{{"kind", "FILE"}, {"file", {{"rootId", "ws1"}, {"relativePath", "target.hds"}}}}})},
         {"accessMode", "READ_WRITE"}},
        ctx);
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    const std::string image_id = opened->at("imageId").get<std::string>();
    const std::string document_id = opened->at("documents").at(0).at("id").get<std::string>();
    const std::uint64_t revision = opened->at("revision").get<std::uint64_t>();

    // 3. Plan import using the existing images.package_import.plan with stagedItemIds!
    const Json plan_req{
        {"imageId", image_id},
        {"documentId", document_id},
        {"expectedRevision", revision},
        {"packages",
         Json::array({{{"stagedConvertWithMossPackage",
                        {{"stagedImportId", staged_import_id}, {"stagedItemIds", Json::array({staged_vol_id})}}}}})},
        {"destination",
         {{"kind", "CREATE_VOLUMES_FROM_HINTS"}, {"partitionIndex", 0U}, {"volumeNameOverrides", Json::array()}}},
    };
    const auto planned = harness.registry_.invoke("images.package_import.plan", plan_req, ctx);
    ASSERT_TRUE(planned.has_value()) << planned.error().code << ": " << planned.error().message;
    EXPECT_TRUE(planned->at("valid").get<bool>());
    const std::string plan_token = planned->at("planToken").get<std::string>();

    // 4. Commit atomically using the existing images.package_import!
    const auto committed = harness.registry_.invoke("images.package_import", {{"planToken", plan_token}}, ctx);
    ASSERT_TRUE(committed.has_value()) << committed.error().code << ": " << committed.error().message;
    EXPECT_TRUE(committed->at("applied").get<bool>());
    EXPECT_GT(committed->at("objectCount").get<std::size_t>(), 0U);

    // 5. Release staged import explicitly and verify staging run directory is deleted on disk.
    ASSERT_TRUE(harness.staging_store_.release(staged_import_id, "loopback").has_value());
    EXPECT_EQ(count_run_dirs(), 0U);
    EXPECT_FALSE(harness.staging_store_.release(staged_import_id, "loopback").has_value());
}

TEST(ConvertWithMossOperationsTest, RejectsExitZeroFailureAndRestrictedLocalPaths) {
    const ScopedEnv mode_env{"AXK_FAKE_CWM_MODE", "1"};
    ConvertWithMossTestHarness harness{"errors", false};

    const auto sfz_path = harness.workspace_dir_ / "Broken.sfz";
    {
        std::ofstream out{sfz_path};
        out << "<region> sample=missing.wav\n";
    }

    axk::app::OperationContext ctx;
    ctx.owner_id = "remote-user";
    ctx.request_id = "req-2";

    // Local host paths must be rejected when allow_local_host_paths is false.
    const Json local_req{
        {"sourceFormat", "sfz"},
        {"source", {{"kind", "LOCAL_HOST_PATHS"}, {"localPaths", {axk::text::path_to_utf8(sfz_path)}}}},
    };
    const auto local_res = harness.registry_.invoke("convert_with_moss.import", local_req, ctx);
    ASSERT_FALSE(local_res.has_value());
    EXPECT_EQ(local_res.error().code, "external_tool_configuration_restricted");

    // Exit-code-0 error without CWM_PROGRESS phase=done must fail explicitly.
    const ScopedEnv fail_env{"AXK_FAKE_CWM_FAIL_SILENT_EXIT0", "1"};
    const Json broken_req{
        {"sourceFormat", "sfz"},
        {"source", {{"kind", "WORKSPACE_FILE"}, {"fileRef", {{"rootId", "ws1"}, {"relativePath", "Broken.sfz"}}}}},
    };
    const auto broken_res = harness.registry_.invoke("convert_with_moss.import", broken_req, ctx);
    ASSERT_FALSE(broken_res.has_value());
    EXPECT_EQ(broken_res.error().code, "external_tool_execution_failed");
}

TEST(ConvertWithMossOperationsTest, ExportsVolumeToWorkspaceAndDownloadArchiveViaSynthesizedHds) {
    const ScopedEnv mode_env{"AXK_FAKE_CWM_MODE", "1"};
    ConvertWithMossTestHarness harness{"export"};

    const auto source_hds = harness.workspace_dir_ / "source.hds";
    std::filesystem::copy_file(fixture_hds_path(), source_hds);

    axk::app::OperationContext ctx;
    ctx.owner_id = "loopback";
    ctx.request_id = "req-3";
    RecordingProgressSink progress;
    ctx.progress = &progress;

    const auto opened = harness.registry_.invoke(
        "images.open",
        {{"sources", Json::array({{{"kind", "FILE"}, {"file", {{"rootId", "ws1"}, {"relativePath", "source.hds"}}}}})},
         {"accessMode", "READ_ONLY"}},
        ctx);
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    const std::string image_id = opened->at("imageId").get<std::string>();
    const std::string document_id = opened->at("documents").at(0).at("id").get<std::string>();
    const std::uint64_t revision = opened->at("revision").get<std::uint64_t>();

    // Discover the first partition and first volume contentId.
    const auto root_page = harness.images_.content({image_id, document_id}, "loopback", 50U);
    ASSERT_TRUE(root_page.has_value());
    ASSERT_FALSE(root_page->items.empty());
    const std::string partition_id = root_page->items.front().id;
    const auto part_page =
        harness.images_.content({image_id, document_id}, "loopback", 50U, std::nullopt, partition_id);
    ASSERT_TRUE(part_page.has_value());
    ASSERT_FALSE(part_page->items.empty());
    const std::string volume_id = part_page->items.front().id;

    // 1. Export volume to WORKSPACE
    const Json ws_export_req{
        {"imageId", image_id},
        {"documentId", document_id},
        {"expectedRevision", revision},
        {"destinationFormat", "sfz"},
        {"roots", Json::array({{{"kind", "VOLUME"}, {"contentId", volume_id}}})},
        {"destination",
         {{"kind", "WORKSPACE"},
          {"output", {{"rootId", "ws1"}, {"relativePath", "ExportedSFZ"}}},
          {"overwrite", false}}},
    };
    const auto ws_res = harness.registry_.invoke("images.convert_with_moss_export", ws_export_req, ctx);
    ASSERT_TRUE(ws_res.has_value()) << ws_res.error().code << ": " << ws_res.error().message;
    EXPECT_EQ(ws_res->at("destination"), "WORKSPACE");
    EXPECT_EQ(ws_res->at("destinationFormat"), "sfz");
    EXPECT_GE(ws_res->at("fileCount").get<std::size_t>(), 1U);
    EXPECT_TRUE(std::filesystem::exists(harness.workspace_dir_ / "ExportedSFZ" / "exported.sfz"));
    EXPECT_FALSE(progress.updates.empty());
    EXPECT_EQ(progress.updates.back().completed, 100U);

    // 2. Export partition to DOWNLOAD archive
    const Json dl_export_req{
        {"imageId", image_id},
        {"documentId", document_id},
        {"expectedRevision", revision},
        {"destinationFormat", "decentsampler"},
        {"roots", Json::array({{{"kind", "PARTITION"}, {"contentId", partition_id}}})},
        {"destination", {{"kind", "DOWNLOAD"}, {"directoryName", "PartitionExport"}}},
    };
    const auto dl_res = harness.registry_.invoke("images.convert_with_moss_export", dl_export_req, ctx);
    ASSERT_TRUE(dl_res.has_value()) << dl_res.error().code << ": " << dl_res.error().message;
    EXPECT_EQ(dl_res->at("destination"), "DOWNLOAD");
    EXPECT_TRUE(dl_res->at("download").is_object());
    EXPECT_FALSE(dl_res->at("download").at("archiveId").get<std::string>().empty());

    // Staging run directories must have been cleaned up.
    std::size_t remaining_run_dirs = 0U;
    for (const auto &entry : std::filesystem::directory_iterator(harness.staging_dir_)) {
        if (axk::text::path_to_utf8(entry.path().filename()).starts_with("cwm-export-"))
            ++remaining_run_dirs;
    }
    EXPECT_EQ(remaining_run_dirs, 0U);
}

TEST(ConvertWithMossOperationsTest, ExportsWrappedNonPrivateStemSubdirectoryToDownloadAndWorkspace) {
    const ScopedEnv mode_env{"AXK_FAKE_CWM_MODE", "1"};
    const ScopedEnv wrap_env{"AXK_FAKE_CWM_WRAP_IN_STEM_DIR", "1"};
    ConvertWithMossTestHarness harness{"export_wrapped_stem"};

    const auto source_hds = harness.workspace_dir_ / "source.hds";
    std::filesystem::copy_file(fixture_hds_path(), source_hds);

    axk::app::OperationContext ctx;
    ctx.owner_id = "loopback";
    ctx.request_id = "req-wrapped-export";

    const auto opened = harness.registry_.invoke(
        "images.open",
        {{"sources", Json::array({{{"kind", "FILE"}, {"file", {{"rootId", "ws1"}, {"relativePath", "source.hds"}}}}})},
         {"accessMode", "READ_ONLY"}},
        ctx);
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    const std::string image_id = opened->at("imageId").get<std::string>();
    const std::string document_id = opened->at("documents").at(0).at("id").get<std::string>();
    const std::uint64_t revision = opened->at("revision").get<std::uint64_t>();

    const auto root_page = harness.images_.content({image_id, document_id}, "loopback", 50U);
    ASSERT_TRUE(root_page.has_value());
    ASSERT_FALSE(root_page->items.empty());
    const auto part_page =
        harness.images_.content({image_id, document_id}, "loopback", 50U, std::nullopt, root_page->items.front().id);
    ASSERT_TRUE(part_page.has_value());
    ASSERT_FALSE(part_page->items.empty());
    const std::string volume_id = part_page->items.front().id;

    // 1. DOWNLOAD archive must restrict unwrapped ConvertWithMoss output/<stem> permissions to 0700 and archive it.
    const Json dl_export_req{
        {"imageId", image_id},
        {"documentId", document_id},
        {"expectedRevision", revision},
        {"destinationFormat", "sfz"},
        {"roots", Json::array({{{"kind", "VOLUME"}, {"contentId", volume_id}}})},
        {"destination", {{"kind", "DOWNLOAD"}, {"directoryName", "WrappedExport"}}},
    };
    const auto dl_res = harness.registry_.invoke("images.convert_with_moss_export", dl_export_req, ctx);
    ASSERT_TRUE(dl_res.has_value()) << dl_res.error().code << ": " << dl_res.error().message;
    EXPECT_EQ(dl_res->at("destination"), "DOWNLOAD");
    EXPECT_EQ(dl_res->at("fileCount"), 1U);
    const std::string archive_id = dl_res->at("download").at("archiveId").get<std::string>();
    ASSERT_FALSE(archive_id.empty());
    auto opened_archive = harness.downloads_.open({archive_id}, "loopback");
    ASSERT_TRUE(opened_archive.has_value()) << opened_archive.error().message;
    EXPECT_EQ(opened_archive->snapshot.entry_count, std::size_t{2U});
    ASSERT_GT(opened_archive->snapshot.size_bytes, std::uint64_t{1024U});
    std::vector<std::byte> tar_bytes(static_cast<std::size_t>(opened_archive->snapshot.size_bytes));
    ASSERT_TRUE(opened_archive->reader->read_exact_at(0U, tar_bytes));
    const auto tar_header_name = [&](std::size_t offset) {
        const std::string_view raw{reinterpret_cast<const char *>(tar_bytes.data() + offset), 100U};
        const auto nul = raw.find('\0');
        return std::string{nul == std::string_view::npos ? raw : raw.substr(0U, nul)};
    };
    EXPECT_EQ(tar_header_name(0U), "Pgm 001");
    EXPECT_EQ(tar_header_name(512U), "Pgm 001/Pgm 001.sfz");

    // 2. WORKSPACE export unwraps output/<stem> cleanly into the destination folder.
    const Json ws_export_req{
        {"imageId", image_id},
        {"documentId", document_id},
        {"expectedRevision", revision},
        {"destinationFormat", "sfz"},
        {"roots", Json::array({{{"kind", "VOLUME"}, {"contentId", volume_id}}})},
        {"destination",
         {{"kind", "WORKSPACE"},
          {"output", {{"rootId", "ws1"}, {"relativePath", "WrappedWorkspace"}}},
          {"overwrite", false}}},
    };
    const auto ws_res = harness.registry_.invoke("images.convert_with_moss_export", ws_export_req, ctx);
    ASSERT_TRUE(ws_res.has_value()) << ws_res.error().code << ": " << ws_res.error().message;
    EXPECT_TRUE(std::filesystem::exists(harness.workspace_dir_ / "WrappedWorkspace" / "Pgm 001" / "Pgm 001.sfz"));
}

TEST(ConvertWithMossOperationsTest, CompiledMultiProgramSelectionDeduplicatesSharedWavesAndRejectsCrossImageSelection) {
    TempWorkspace temp{"compiled_selection"};
    const auto wav_path = temp.root / "shared.wav";
    {
        // Minimal 16-bit mono PCM WAV (256 frames at 44.1 kHz).
        constexpr std::uint32_t frames = 256U;
        constexpr std::uint32_t data_bytes = frames * 2U;
        constexpr std::uint32_t riff_size = 36U + data_bytes;
        std::ofstream out{wav_path, std::ios::binary};
        const auto write_u16 = [&](std::uint16_t v) {
            const char b[2] = {static_cast<char>(v & 0xFFU), static_cast<char>((v >> 8U) & 0xFFU)};
            out.write(b, 2);
        };
        const auto write_u32 = [&](std::uint32_t v) {
            const char b[4] = {static_cast<char>(v & 0xFFU), static_cast<char>((v >> 8U) & 0xFFU),
                               static_cast<char>((v >> 16U) & 0xFFU), static_cast<char>((v >> 24U) & 0xFFU)};
            out.write(b, 4);
        };
        out.write("RIFF", 4);
        write_u32(riff_size);
        out.write("WAVEfmt ", 8);
        write_u32(16U);
        write_u16(1U);
        write_u16(1U);
        write_u32(44100U);
        write_u32(88200U);
        write_u16(2U);
        write_u16(16U);
        out.write("data", 4);
        write_u32(data_bytes);
        for (std::uint32_t i = 0; i < frames; ++i)
            write_u16(static_cast<std::uint16_t>((i % 32U) * 512U));
    }

    // Build a 1-volume HDS containing 2 Programs whose Samples share 1 Wave Data object.
    axk::VolumeSpec vol;
    vol.name = "LibVol";
    axk::WaveformSpec wave;
    wave.id = "w1";
    wave.name = "SharedWave";
    wave.path = wav_path;
    wave.root_key = 60U;
    vol.waveforms.push_back(std::move(wave));
    axk::SampleSpec smp_a;
    smp_a.name = "SmpA";
    smp_a.waveform_id = "w1";
    vol.samples.push_back(std::move(smp_a));
    axk::SampleSpec smp_b;
    smp_b.name = "SmpB";
    smp_b.waveform_id = "w1";
    vol.samples.push_back(std::move(smp_b));
    axk::ProgramSpec prog_a;
    prog_a.number = 1U;
    prog_a.name = "ProgA";
    axk::ProgramAssignmentSpec assign_a;
    assign_a.target_kind = "SBNK";
    assign_a.target_name = "SmpA";
    prog_a.assignments.push_back(std::move(assign_a));
    vol.programs.push_back(std::move(prog_a));
    axk::ProgramSpec prog_b;
    prog_b.number = 2U;
    prog_b.name = "ProgB";
    axk::ProgramAssignmentSpec assign_b;
    assign_b.target_kind = "SBNK";
    assign_b.target_name = "SmpB";
    prog_b.assignments.push_back(std::move(assign_b));
    vol.programs.push_back(std::move(prog_b));

    axk::HdsBuildManifest manifest;
    manifest.schema_version = std::string{axk::build_manifest_schema_version};
    manifest.size_bytes = 8ULL * 1024ULL * 1024ULL;
    manifest.partitions.push_back({"PART 1", {vol}});

    const auto run_dir = temp.root / "staging" / "cwm-import-manual";
    std::filesystem::create_directories(run_dir);
    const auto hds0 = run_dir / "lib_0.hds";
    const auto hds1 = run_dir / "lib_1.hds";
    ASSERT_TRUE(axk::write_hds_image(manifest, hds0, true).has_value());
    ASSERT_TRUE(axk::write_hds_image(manifest, hds1, true).has_value());

    axk::app::OperationContext index_ctx;
    std::size_t next_vol = 1U;
    std::size_t next_item = 1U;
    std::vector<axk::app::StagedConvertWithMossItem> indexed_items;
    std::vector<std::string> warnings;
    ASSERT_TRUE(axk::app::convert_with_moss_internal::index_items_from_hds(hds0, 0U, index_ctx, next_vol, next_item,
                                                                           indexed_items, warnings)
                    .has_value());
    ASSERT_TRUE(axk::app::convert_with_moss_internal::index_items_from_hds(hds1, 1U, index_ctx, next_vol, next_item,
                                                                           indexed_items, warnings)
                    .has_value());

    std::vector<std::string> img0_prog_ids;
    std::vector<std::string> img0_prog_names;
    std::string img1_prog_id;
    std::size_t standalone_leaf_count = 0U;
    for (const auto &entry : indexed_items) {
        if (entry.root_kind == axk::PackageRootKind::prog) {
            EXPECT_EQ(entry.object_counts.programs, 1U);
            EXPECT_EQ(entry.object_counts.samples, 1U);
            EXPECT_EQ(entry.object_counts.wave_data, 1U);
            EXPECT_GT(entry.total_payload_bytes, 0U);
            EXPECT_TRUE(entry.parent_volume_item_id.has_value());
            if (entry.source_image_index == 0U) {
                img0_prog_ids.push_back(entry.staged_item_id);
                img0_prog_names.push_back(entry.display_name);
            } else if (img1_prog_id.empty()) {
                img1_prog_id = entry.staged_item_id;
            }
        } else if (entry.root_kind != axk::PackageRootKind::volume) {
            ++standalone_leaf_count;
        }
    }
    EXPECT_EQ(standalone_leaf_count, 0U);
    ASSERT_EQ(img0_prog_ids.size(), 2U);
    EXPECT_EQ(img0_prog_names, (std::vector<std::string>{"001: ProgA", "002: ProgB"}));
    ASSERT_FALSE(img1_prog_id.empty());

    axk::app::ConvertWithMossStagingStore store;
    axk::app::StagedConvertWithMossImportData import_data;
    import_data.run_directory = run_dir;
    import_data.hds_files = {hds0, hds1};
    import_data.total_disk_bytes = 16ULL * 1024ULL * 1024ULL;
    import_data.items = std::move(indexed_items);
    const auto stored = store.store("loopback", std::move(import_data));
    ASSERT_TRUE(stored.has_value()) << stored.error().message;

    // 1. Selecting both ProgA and ProgB from hds0 compiles into ONE deduplicated PortablePackage with 1 SMPL!
    const auto compiled = store.build_selection_package(stored->staged_import_id, img0_prog_ids, "loopback");
    ASSERT_TRUE(compiled.has_value()) << compiled.error().code << ": " << compiled.error().message;
    std::size_t prog_count = 0U;
    std::size_t sbnk_count = 0U;
    std::size_t smpl_count = 0U;
    for (const auto &node : compiled->nodes) {
        if (node.object_type == "PROG")
            ++prog_count;
        else if (node.object_type == "SBNK")
            ++sbnk_count;
        else if (node.object_type == "SMPL")
            ++smpl_count;
    }
    EXPECT_EQ(prog_count, 2U);
    EXPECT_EQ(sbnk_count, 2U);
    EXPECT_EQ(smpl_count, 1U); // SharedWave deduplicated across both compiled programs!

    // 2. Selecting items from different staged .hds files in one package ref must be rejected cleanly.
    const std::vector<std::string> cross_image{img0_prog_ids.front(), img1_prog_id};
    const auto rejected = store.build_selection_package(stored->staged_import_id, cross_image, "loopback");
    ASSERT_FALSE(rejected.has_value());
    EXPECT_EQ(rejected.error().code, "invalid_request");

    // 3. Reusing a SelectionSession across multiple selections from the same staged .hds keeps handles valid,
    //    enforces owner & release checks even with a warm cache, and defers staging directory deletion until
    //    the SelectionSession closes its open MediaContainer handles on destruction.
    {
        axk::app::ConvertWithMossStagingStore::SelectionSession session;
        const std::vector<std::string> first_prog{img0_prog_ids[0]};
        const std::vector<std::string> second_prog{img0_prog_ids[1]};
        const auto pkg_a =
            store.build_selection_package(stored->staged_import_id, first_prog, "loopback", {}, &session);
        ASSERT_TRUE(pkg_a.has_value()) << pkg_a.error().message;
        const auto pkg_b =
            store.build_selection_package(stored->staged_import_id, second_prog, "loopback", {}, &session);
        ASSERT_TRUE(pkg_b.has_value()) << pkg_b.error().message;
        EXPECT_NE(pkg_a->roots.front().display_name, pkg_b->roots.front().display_name);

        // Warm session must still reject another owner.
        const auto wrong_owner =
            store.build_selection_package(stored->staged_import_id, first_prog, "other-user", {}, &session);
        ASSERT_FALSE(wrong_owner.has_value());
        EXPECT_EQ(wrong_owner.error().code, "staged_import_not_found");

        // Releasing while session is alive removes store visibility immediately but keeps run_dir on disk
        // until session closes its MediaContainer handles (Windows close-before-unlink safety).
        ASSERT_TRUE(store.release(stored->staged_import_id, "loopback").has_value());
        EXPECT_TRUE(std::filesystem::exists(run_dir));

        const auto after_release =
            store.build_selection_package(stored->staged_import_id, first_prog, "loopback", {}, &session);
        ASSERT_FALSE(after_release.has_value());
        EXPECT_EQ(after_release.error().code, "staged_import_not_found");
    }

    // 4. Once SelectionSession destructs, handles close first and run_dir is deleted cleanly.
    EXPECT_FALSE(std::filesystem::exists(run_dir));
}

TEST(ConvertWithMossOperationsTest, RejectsUnsafeLibraryNamesAndHandlesTrailingSlashDirectoryStem) {
    const ScopedEnv mode_env{"AXK_FAKE_CWM_MODE", "1"};
    const ScopedEnv require_lib_env{"AXK_FAKE_CWM_REQUIRE_LIBRARY", "1"};
    const ScopedEnv fixture_env{"AXK_FAKE_CWM_IMPORT_HDS", axk::text::path_to_utf8(fixture_hds_path())};

    ConvertWithMossTestHarness harness{"unsafe_lib_names"};
    const auto sf2_dir = harness.workspace_dir_ / "BrassSection";
    std::filesystem::create_directories(sf2_dir);
    std::ofstream{sf2_dir / "horn.sf2"} << "sf2";

    for (const char *bad_name :
         {"../../escape", "sub/dir", "sub\\dir", "   ", " -opt", "-leading", ".", "..", "CON", "nul.txt", "COM1",
          "bad:name", "bad*name", "bad?name", "trailing.", ".leading", "trailing "}) {
        axk::app::OperationContext ctx;
        ctx.owner_id = "loopback";
        ctx.request_id = "req-bad-lib";
        const auto result =
            harness.registry_.invoke("convert_with_moss.import",
                                     {{"sourceFormat", "sf2"},
                                      {"source",
                                       {{"kind", "WORKSPACE_DIRECTORY"},
                                        {"directoryRef", {{"rootId", "ws1"}, {"relativePath", "BrassSection"}}}}},
                                      {"sampleOutput", "STEREO"},
                                      {"libraryName", bad_name}},
                                     ctx);
        ASSERT_FALSE(result.has_value()) << "Expected rejection for libraryName='" << bad_name << "'";
        EXPECT_EQ(result.error().code, "invalid_request") << "Wrong error for libraryName='" << bad_name << "'";
    }

    // Trailing slash on LOCAL_HOST_PATHS directory must still derive directory basename instead of "Converted".
    axk::app::OperationContext ok_ctx;
    ok_ctx.owner_id = "loopback";
    ok_ctx.request_id = "req-trailing-slash";
    const std::string trailing_dir = axk::text::path_to_utf8(sf2_dir) + "/";
    const auto ok_result =
        harness.registry_.invoke("convert_with_moss.import",
                                 {{"sourceFormat", "sf2"},
                                  {"source", {{"kind", "LOCAL_HOST_PATHS"}, {"localPaths", {trailing_dir}}}},
                                  {"sampleOutput", "STEREO"}},
                                 ok_ctx);
    ASSERT_TRUE(ok_result.has_value()) << ok_result.error().code << ": " << ok_result.error().message;
    EXPECT_EQ(ok_result->at("libraryName"), "BrassSection");
    ASSERT_TRUE(
        harness.staging_store_.release(ok_result->at("stagedImportId").get<std::string>(), "loopback").has_value());
}

TEST(ConvertWithMossOperationsTest, NaturalSortsSplitHdsFilesAndSanitizesProgramDisplayNames) {
    TempWorkspace temp{"natural_sort"};
    const auto out_dir = temp.root / "out";
    const auto sub_dir = out_dir / "sub";
    std::filesystem::create_directories(sub_dir);

    for (const char *name :
         {"Lib 10.hds", "Lib 2.hds", "Lib 02.hds", "Lib 1.hds", "Lib 0.hds", "Lib.hds", "Lib 2a.hds", " 2.hds"}) {
        std::ofstream{out_dir / name} << "hds";
    }
    std::ofstream{sub_dir / "Lib 2.hds"} << "hds";
    std::ofstream{sub_dir / "Lib.hds"} << "hds";

    const auto sorted = axk::app::convert_with_moss_internal::collect_generated_hds_files(out_dir);
    std::vector<std::string> relative_names;
    relative_names.reserve(sorted.size());
    for (const auto &path : sorted)
        relative_names.push_back(axk::text::path_to_utf8(std::filesystem::relative(path, out_dir)));

    const std::vector<std::string> expected{
        " 2.hds",    "Lib.hds",    "Lib 0.hds",  "Lib 1.hds",   "Lib 02.hds",
        "Lib 2.hds", "Lib 10.hds", "Lib 2a.hds", "sub/Lib.hds", "sub/Lib 2.hds",
    };
    EXPECT_EQ(relative_names, expected);

    using axk::app::convert_with_moss_internal::format_staged_item_display_name;
    EXPECT_EQ(format_staged_item_display_name("001", "ProgA", "Fallback"), "001: ProgA");
    EXPECT_EQ(format_staged_item_display_name("001", "  \tLead\n1\x7f  ", "Fallback"), "001: Lead 1");
    EXPECT_EQ(format_staged_item_display_name("001", "  \t\r\n ", "Fallback"), "001");
    EXPECT_EQ(format_staged_item_display_name("001", "001", "Fallback"), "001");
    EXPECT_EQ(format_staged_item_display_name("", "  Solo  ", "Fallback"), "Solo");
    EXPECT_EQ(format_staged_item_display_name("  ", std::nullopt, "Fallback"), "Fallback");
}

} // namespace
