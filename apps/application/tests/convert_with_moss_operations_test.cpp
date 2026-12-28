#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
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

    // 1. Run convert_with_moss.import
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

    const std::string staged_import_id = import_res->at("stagedImportId").get<std::string>();
    ASSERT_FALSE(staged_import_id.empty());
    ASSERT_TRUE(import_res->at("packages").is_array());
    ASSERT_GE(import_res->at("packages").size(), 1U);
    const std::string staged_package_id = import_res->at("packages").front().at("stagedPackageId").get<std::string>();
    EXPECT_TRUE(import_res->at("packages").front().at("inspection").at("valid").get<bool>());

    // Staging run directory must have been cleaned up automatically.
    std::size_t remaining_run_dirs = 0U;
    for (const auto &entry : std::filesystem::directory_iterator(harness.staging_dir_)) {
        if (axk::text::path_to_utf8(entry.path().filename()).starts_with("cwm-import-"))
            ++remaining_run_dirs;
    }
    EXPECT_EQ(remaining_run_dirs, 0U);

    // Owner isolation check: another owner cannot read or release the staged import.
    const auto wrong_owner = harness.staging_store_.clone_package(staged_import_id, staged_package_id, "other-user");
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

    // 3. Plan import using the existing images.package_import.plan with stagedConvertWithMossPackage!
    const Json plan_req{
        {"imageId", image_id},
        {"documentId", document_id},
        {"expectedRevision", revision},
        {"packages", Json::array({{{"stagedConvertWithMossPackage",
                                    {{"stagedImportId", staged_import_id}, {"stagedPackageId", staged_package_id}}}}})},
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

    // 5. Release staged import explicitly.
    ASSERT_TRUE(harness.staging_store_.release(staged_import_id, "loopback").has_value());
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

} // namespace
