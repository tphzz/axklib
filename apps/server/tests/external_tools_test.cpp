#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "axklib/server/external_tools.hpp"
#include "axklib/server/workspaces.hpp"

namespace {

struct TempDir {
    std::filesystem::path path;

    explicit TempDir(const std::string &tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("axk_ext_tools_" + tag + "_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

TEST(ExternalToolsStoreTest, PersistsSettingsEnforcesRevisionsAndRejectsOverlappingStaging) {
    TempDir temp{"persist"};
    const auto store_file = temp.path / "config" / "external-tools.json";
    const auto default_staging = temp.path / "state" / "convertwithmoss-staging";
    const auto state_dir = temp.path / "state";
    const auto custom_staging = temp.path / "custom-staging";
    const auto workspace_dir = temp.path / "workspace";
    std::filesystem::create_directories(state_dir);
    std::filesystem::create_directories(custom_staging);
    std::filesystem::create_directories(workspace_dir);

    axk::server::ExternalToolsOptions opts;
    opts.store_path = store_file;
    opts.default_staging_directory = default_staging;
    opts.protected_paths = {state_dir, store_file};

    auto store = axk::server::ExternalToolsStore::open(opts);
    ASSERT_TRUE(store.has_value()) << store.error().message;
    EXPECT_EQ(store->effective_staging_directory(), default_staging);

    // Update to DISABLED with custom staging directory.
    axk::server::ConvertWithMossSettings settings;
    settings.mode = axk::app::ConvertWithMossMode::disabled;
    settings.staging_directory = custom_staging;

    const std::vector<std::filesystem::path> ws_paths{workspace_dir};
    auto updated = store->update(settings, 0U, ws_paths);
    ASSERT_TRUE(updated.has_value()) << updated.error().message;
    EXPECT_EQ(updated->revision, 1U);
    EXPECT_EQ(updated->inspection.status, axk::app::ConvertWithMossStatus::disabled);
    EXPECT_EQ(updated->effective_staging_directory, std::filesystem::canonical(custom_staging));

    // Stale revision must be rejected with 409 conflict code.
    auto stale = store->update(settings, 0U, ws_paths);
    ASSERT_FALSE(stale.has_value());
    EXPECT_EQ(stale.error().code, "external_tools_revision_conflict");

    // Staging overlapping protected server state or workspace must be rejected.
    axk::server::ConvertWithMossSettings bad_protected = settings;
    bad_protected.staging_directory = state_dir / "nested";
    auto rejected_protected = store->update(bad_protected, 1U, ws_paths);
    ASSERT_FALSE(rejected_protected.has_value());
    EXPECT_EQ(rejected_protected.error().code, "invalid_external_tool_config");

    axk::server::ConvertWithMossSettings bad_ws = settings;
    bad_ws.staging_directory = workspace_dir / "staging";
    auto rejected_ws = store->update(bad_ws, 1U, ws_paths);
    ASSERT_FALSE(rejected_ws.has_value());
    EXPECT_EQ(rejected_ws.error().code, "invalid_external_tool_config");

    // Reopening from disk preserves persisted settings and revision.
    auto reopened = axk::server::ExternalToolsStore::open(opts);
    ASSERT_TRUE(reopened.has_value());
    const auto snap = reopened->snapshot(false);
    EXPECT_EQ(snap.revision, 1U);
    EXPECT_EQ(snap.mode, axk::app::ConvertWithMossMode::disabled);
    EXPECT_EQ(snap.effective_staging_directory, std::filesystem::canonical(custom_staging));
}

TEST(ExternalToolsStoreTest, RecoversGracefullyFromCorruptConfigFile) {
    TempDir temp{"corrupt"};
    const auto store_file = temp.path / "external-tools.json";
    {
        std::ofstream out{store_file};
        out << "{ broken json";
    }

    axk::server::ExternalToolsOptions opts;
    opts.store_path = store_file;
    opts.default_staging_directory = temp.path / "staging";

    auto store = axk::server::ExternalToolsStore::open(opts);
    ASSERT_TRUE(store.has_value());
    const auto snap = store->snapshot(false);
    EXPECT_TRUE(snap.configuration_issue.has_value());
    EXPECT_EQ(snap.revision, 0U);

    axk::server::ConvertWithMossSettings clean;
    clean.mode = axk::app::ConvertWithMossMode::disabled;
    auto repaired = store->update(clean, 0U);
    ASSERT_TRUE(repaired.has_value());
    EXPECT_FALSE(repaired->configuration_issue.has_value());
    EXPECT_EQ(repaired->revision, 1U);
}

TEST(ExternalToolsStoreTest, RejectsUnsafeStartupStagingAndBlocksPostStartupWorkspaceOverlap) {
    TempDir temp{"overlap"};
    const auto state_dir = temp.path / "state";
    const auto default_staging = state_dir / "convertwithmoss-staging";
    const auto store_file = temp.path / "config" / "external-tools.json";
    const auto custom_staging = temp.path / "cwm-stage";
    std::filesystem::create_directories(state_dir);
    std::filesystem::create_directories(custom_staging);

    // Tampered config pointing staging inside protected server state falls back safely at startup.
    std::filesystem::create_directories(store_file.parent_path());
    {
        std::ofstream out{store_file};
        out << R"({"schemaVersion":1,"revision":2,"convertWithMoss":{"mode":"DISABLED","executablePath":null,"stagingDirectory":")"
            << (state_dir / "escape").generic_string() << R"("}})";
    }
    axk::server::ExternalToolsOptions opts;
    opts.store_path = store_file;
    opts.default_staging_directory = default_staging;
    opts.protected_paths = {state_dir, store_file};
    auto opened = axk::server::ExternalToolsStore::open(opts);
    ASSERT_TRUE(opened.has_value()) << opened.error().message;
    EXPECT_EQ(opened->effective_staging_directory(), default_staging);
    EXPECT_TRUE(opened->snapshot(false).configuration_issue.has_value());

    // Dynamically updating WorkspaceStore protected path blocks creating overlapping workspaces after startup.
    auto ws_store = axk::server::WorkspaceStore::open(temp.path / "workspaces.json", {state_dir});
    ASSERT_TRUE(ws_store.has_value());
    ws_store->set_dynamic_protected_path(custom_staging);
    auto overlap_ws = ws_store->add("Overlaps Staging", custom_staging, true, 0U);
    EXPECT_FALSE(overlap_ws.has_value());
}

} // namespace
