#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "axklib/application/filesystem.hpp"
#include "axklib/application/image_session_contracts.hpp"
#include "axklib/application/image_sessions.hpp"
#include "axklib/filesystems/fat/floppy_writer.hpp"
#include "axklib/server/contract.hpp"
#include "axklib/writer.hpp"
#include "axklib/writer_internal.hpp"

namespace {

TEST(ImageSessionContract, RequiresBoundedExplicitSourcesAndRejectsObsoleteShapes) {
    const axk::server::OpenApiValidator validator;
    using Json = nlohmann::json;
    const Json file{{"kind", "FILE"}, {"file", {{"rootId", "workspace"}, {"relativePath", "disk.ima"}}}};
    const Json directory{{"kind", "DIRECTORY"}, {"directory", {{"rootId", "workspace"}, {"relativePath", "objects"}}}};
    EXPECT_TRUE(validator.validate("ImageOpenRequest", {{"sources", Json::array({file, directory})}}));
    EXPECT_FALSE(validator.validate("ImageOpenRequest", {{"source", file}}));
    EXPECT_FALSE(validator.validate("ImageOpenRequest", {{"sources", Json::array({file})}, {"source", file}}));
    EXPECT_FALSE(validator.validate("ImageOpenRequest", {{"sources", Json::array()}}));
    EXPECT_FALSE(validator.validate("ImageOpenRequest", {{"sources", Json::array({file, file})}}));
    auto obsolete = directory;
    obsolete["kind"] = "AXK_OBJECT_DIRECTORY";
    EXPECT_FALSE(validator.validate("ImageOpenRequest", {{"sources", Json::array({obsolete})}}));
    Json sources = Json::array();
    for (int index = 0; index < 33; ++index) {
        auto source = file;
        source["file"]["relativePath"] = std::to_string(index) + ".ima";
        sources.push_back(std::move(source));
    }
    EXPECT_FALSE(validator.validate("ImageOpenRequest", {{"sources", sources}}));
    sources.erase(32);
    EXPECT_TRUE(validator.validate("ImageOpenRequest", {{"sources", sources}}));
}

TEST(ImageSessionContract, NativeAlterationsRequireAnExplicitDocument) {
    const axk::server::OpenApiValidator validator;
    nlohmann::json request{{"imageId", "image-1"},
                           {"documentId", "document-a-series-source-2"},
                           {"expectedRevision", 1},
                           {"manifest", {{"inline", nlohmann::json::object()}}}};
    EXPECT_TRUE(validator.validate("ImageSessionAlterationRequest", request));
    request["documentId"] = "";
    EXPECT_FALSE(validator.validate("ImageSessionAlterationRequest", request));
    request.erase("documentId");
    EXPECT_FALSE(validator.validate("ImageSessionAlterationRequest", request));
}

TEST(ImageSessionContract, FilesystemRootAcceptsFatFloppyContentsCapability) {
    const axk::server::OpenApiValidator validator;
    const nlohmann::json capability{{"rootId", "fat-0"},
                                    {"createDirectory", true},
                                    {"putFile", true},
                                    {"deleteEntry", true},
                                    {"renameEntry", true},
                                    {"moveEntry", true},
                                    {"maximumNameBytes", 12},
                                    {"namePolicy", "FAT_8_3_UPPERCASE"},
                                    {"namePattern", ""},
                                    {"nameHint", ""},
                                    {"supportedImports", {"FAT_FLOPPY_CONTENTS"}}};
    EXPECT_TRUE(validator.validate("ImageFilesystemRootCapabilities", capability));
}

TEST(ImageSessionContract, InspectedImageEntriesAreRestrictedToFilesystemEditInputs) {
    const axk::server::OpenApiValidator validator;
    using Json = nlohmann::json;
    const Json reference{{"imageEntryRef", {{"inspectionToken", std::string(64U, 'a')}, {"entryId", "f1"}}}};
    EXPECT_TRUE(validator.validate("FilesystemEditInput", reference));
    EXPECT_FALSE(validator.validate("FilesystemFileInput", reference));
    EXPECT_FALSE(validator.validate("FilesystemImageInspectionRequest", {{"source", reference}}));
    auto mixed = reference;
    mixed["fileRef"] = {{"rootId", "root"}, {"relativePath", "disk.ima"}};
    EXPECT_FALSE(validator.validate("FilesystemEditInput", mixed));
    auto invalid = reference;
    invalid["imageEntryRef"]["inspectionToken"] = "guess";
    EXPECT_FALSE(validator.validate("FilesystemEditInput", invalid));
    const Json snapshot{{"revision", "inspection:f1"}, {"sizeBytes", 5}, {"sha256", std::string(64U, 'b')}};
    const Json result{
        {"inspectionToken", std::string(64U, 'a')},
        {"entries",
         Json::array(
             {{{"entryId", "f1"}, {"relativePath", {"SONG.S1A"}}, {"directory", false}, {"snapshot", snapshot}}})}};
    EXPECT_TRUE(validator.validate("FilesystemImageInspection", result));
    EXPECT_TRUE(validator.validate("FilesystemImageReleaseRequest", {{"inspectionToken", std::string(64U, 'a')}}));
}

TEST(ImageSessionContract, FilesystemAttributesRequireStructuredPresentationAndStableIdentity) {
    const axk::server::OpenApiValidator validator;
    nlohmann::json attribute{{"code", "sfs.file-write"},
                             {"label", "File write flag"},
                             {"value", "Enabled"},
                             {"description", "Ordinary data writes only."},
                             {"summary", "File write flag: Enabled"}};
    EXPECT_TRUE(validator.validate("ImageFilesystemAttribute", attribute));
    attribute["summary"] = "";
    EXPECT_TRUE(validator.validate("ImageFilesystemAttribute", attribute));
    attribute.erase("code");
    EXPECT_FALSE(validator.validate("ImageFilesystemAttribute", attribute));
    EXPECT_FALSE(validator.validate("ImageFilesystemAttribute", "Write enabled"));
}

TEST(ImageSessionContract, SystemContextsRequireStorageRevisionAndAllStoredParts) {
    const axk::server::OpenApiValidator validator;
    nlohmann::json parts = nlohmann::json::array();
    for (int index = 0; index < 32; ++index) {
        const std::string port = index < 16 ? "A" : "B";
        const auto channel = index % 16 + 1;
        const auto label = port + (channel < 10 ? "0" : "") + std::to_string(channel);
        parts.push_back({{"partNumber", index + 1},
                         {"partLabel", label},
                         {"midi", {{"port", port}, {"channel", channel}, {"display", label}}},
                         {"programNumber", index + 1},
                         {"master", index == 31}});
    }
    nlohmann::json context{{"fileKind", "SYSTEM2"},
                           {"availability", "AVAILABLE"},
                           {"storageRevision", 0},
                           {"savedProgramMode", "MULTI"},
                           {"basicReceive", {{"port", "B"}, {"channel", 16}, {"display", "B16"}}},
                           {"omni", false},
                           {"programChangeEnabled", true},
                           {"parts", parts}};
    for (const auto revision : std::array{0, 1}) {
        context["storageRevision"] = revision;
        EXPECT_TRUE(validator.validate("SystemProgramContext", context)) << context.dump();
    }
    context["storageRevision"] = 2;
    EXPECT_FALSE(validator.validate("SystemProgramContext", context));
    context["storageRevision"] = 0;
    context["model"] = "A4000";
    EXPECT_FALSE(validator.validate("SystemProgramContext", context));
    context.erase("model");
    context["parts"].erase(context["parts"].begin() + 16, context["parts"].end());
    EXPECT_FALSE(validator.validate("SystemProgramContext", context));
    context["parts"] = parts;
    context.erase("storageRevision");
    EXPECT_FALSE(validator.validate("SystemProgramContext", context));
}

TEST(ImageSessionContract, AcceptsEverySerializedFloppyMarker) {
    const axk::server::OpenApiValidator validator;
    axk::app::ImageSessionSummary summary;
    summary.image_id = "image-test";
    summary.revision = 1U;
    axk::app::ImageSourceSummary member;
    member.id = "source-1";
    member.source = {.root_id = "workspace", .relative_path = "ordinary.ima", .kind = axk::app::ImageSourceKind::file};
    member.format = "fat12_floppy";
    summary.sources.push_back(member);
    auto &document = summary.documents.emplace_back();
    document.id = "document-a-series-source-1";
    document.format_id = "yamaha.a-series";
    document.profile = "a-series";
    document.name = "Ordinary";
    document.completeness = "COMPLETE";
    document.format = "fat12_floppy";
    document.source_member_ids = {"source-1"};
    document.floppy_set = axk::app::ImageFloppySetSummary{
        .status = axk::app::ImageFloppySetStatus::single,
        .set_label = "ORDINARY",
        .members = {{.index = 1U, .label = "ORDINARY", .marker = "ORDINARY"}},
        .next_required_index = {},
    };
    for (const auto marker : std::array{"NONE", "ORDINARY", "CONTINUATION", "FINAL", "INVALID"}) {
        SCOPED_TRACE(marker);
        document.floppy_set->members.front().marker = marker;
        const auto serialized = axk::app::image_session_summary_json(summary);
        const auto wire = validator.wire_value("ImageSession", serialized);
        EXPECT_EQ(wire.at("documents").at(0).at("floppySet").at("members").at(0).at("marker"), marker);
        EXPECT_TRUE(validator.validate("ImageSession", wire)) << wire.dump();
    }
    for (const auto marker : std::array{"ordinary", "UNKNOWN"}) {
        document.floppy_set->members.front().marker = marker;
        EXPECT_FALSE(validator.validate("ImageSession", axk::app::image_session_summary_json(summary)));
    }
}

TEST(ImageSessionContract, RepresentsUnnumberedAndTwoDigitCatalogMembers) {
    const axk::server::OpenApiValidator validator;
    for (const auto index : std::array{0, 1, 32, 33, 99}) {
        const nlohmann::json member{{"index", index}, {"label", "DJ TSUYOSHI     "}, {"marker", "ORDINARY"}};
        EXPECT_TRUE(validator.validate("ImageFloppySetMember", member)) << member.dump();
    }
    for (const auto index : std::array{-1, 100}) {
        const nlohmann::json member{{"index", index}, {"label", "INVALID"}, {"marker", "ORDINARY"}};
        EXPECT_FALSE(validator.validate("ImageFloppySetMember", member));
    }
}

TEST(ImageSessionContract, KeepsCatalogOrdinalRangeSeparateFromAttachmentLimit) {
    const axk::server::OpenApiValidator validator;
    const nlohmann::json member{{"index", 99}, {"label", "SET           99"}, {"marker", "CONTINUATION"}};
    nlohmann::json set{{"status", "INCOMPLETE"},
                       {"setLabel", "SET"},
                       {"members", nlohmann::json::array({member})},
                       {"nextRequiredIndex", 100}};
    EXPECT_TRUE(validator.validate("ImageFloppySet", set));
    for (const auto next : std::array{0, 101}) {
        set["nextRequiredIndex"] = next;
        EXPECT_FALSE(validator.validate("ImageFloppySet", set));
    }
    set["nextRequiredIndex"] = nullptr;
    for (int index = 1; index < 33; ++index)
        set["members"].push_back(member);
    EXPECT_FALSE(validator.validate("ImageFloppySet", set));
}

std::filesystem::path unique_temp_path(std::string_view prefix) {
    static std::atomic<std::uint64_t> counter{0U};
    std::random_device random;
    return std::filesystem::temp_directory_path() /
           (std::string{prefix} + "-" + std::to_string(random()) + "-" + std::to_string(random()) + "-" +
            std::to_string(counter.fetch_add(1U, std::memory_order_relaxed)));
}

class FloppyOpenContract : public ::testing::Test {
  protected:
    void SetUp() override {
        directory_ = unique_temp_path("axklib-floppy-open-contract");
        ASSERT_TRUE(std::filesystem::create_directory(directory_));
    }

    void TearDown() override {
        std::error_code error;
        std::filesystem::remove_all(directory_, error);
    }

    std::filesystem::path directory_;
};

TEST_F(FloppyOpenContract, OpensUnnumberedOrdinaryFloppyThroughTheSerializedSessionContract) {
    axk::detail::PreparedMediaImage image;
    const auto filename = axk::detail::yamaha_floppy_physical_filename("A3000.SYM", 1U);
    ASSERT_TRUE(filename) << filename.error().message;
    image.retained_files.push_back({*filename, {}});
    image.floppy_catalog = axk::YamahaFloppyCatalog{"DJ TSUYOSHI", {{1U, R"(\A3000.SYM)"}}, {R"(\OTHERS)"}};
    const auto bytes = axk::detail::build_fat12_image(image, {});
    ASSERT_TRUE(bytes) << bytes.error().message;
    {
        std::ofstream output{directory_ / "ordinary.ima", std::ios::binary};
        output.write(reinterpret_cast<const char *>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        ASSERT_TRUE(output);
    }
    auto sandbox = axk::app::Sandbox::create({{"fixture", "Fixture", directory_, false}});
    ASSERT_TRUE(sandbox) << sandbox.error().message;
    axk::app::ImageSessionManager sessions{*sandbox};
    const auto opened = sessions.open({.sources = {{"fixture", "ordinary.ima"}}, .selected_formats = {}}, "owner");
    ASSERT_TRUE(opened) << opened.error().message;
    ASSERT_EQ(opened->sources.size(), 1U);
    EXPECT_EQ(opened->sources.front().format, "fat12");
    ASSERT_EQ(opened->documents.size(), 1U);
    EXPECT_EQ(opened->documents.front().format_id, "yamaha.a-series");
    ASSERT_TRUE(opened->documents.front().floppy_set.has_value());
    EXPECT_EQ(opened->documents.front().floppy_set->status, axk::app::ImageFloppySetStatus::single);
    const axk::server::OpenApiValidator validator;
    const auto wire = validator.wire_value("ImageSession", axk::app::image_session_summary_json(*opened));
    EXPECT_TRUE(validator.validate("ImageSession", wire)) << wire.dump();
}

TEST_F(FloppyOpenContract, AdmitsFormattedBlankASeriesFloppiesAndKeepsGenericOrHybridFat12FilesOnly) {
    for (const auto mode : {axk::FloppyFormatMode::quick, axk::FloppyFormatMode::full}) {
        const auto name = mode == axk::FloppyFormatMode::quick ? "blank_quick.ima" : "blank_full.ima";
        const auto written = axk::write_formatted_floppy_image({.mode = mode}, directory_ / name, true);
        ASSERT_TRUE(written) << written.error().message;
    }

    // Generic empty FAT12 image without YAMAHA.SYM must stay Files-only.
    {
        const auto bytes = axk::filesystems::build_floppy(axk::filesystems::FloppyLayout::hd_1440k, {}, {});
        ASSERT_TRUE(bytes) << bytes.error().message;
        std::ofstream output{directory_ / "generic_empty.ima", std::ios::binary};
        output.write(reinterpret_cast<const char *>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        ASSERT_TRUE(output);
    }

    // Hybrid FAT12 image with YAMAHA.SYM plus an unrelated DOS file must stay Files-only.
    {
        axk::detail::PreparedMediaImage hybrid_image;
        const auto marker = axk::detail::yamaha_floppy_physical_filename("A3000.SYM", 2U);
        ASSERT_TRUE(marker) << marker.error().message;
        hybrid_image.retained_files.push_back({*marker, {}});
        hybrid_image.retained_files.push_back({"README.TXT", {std::byte{'h'}, std::byte{'i'}}});
        hybrid_image.floppy_catalog = axk::YamahaFloppyCatalog{"HYBRID", {{2U, R"(\A3000.SYM)"}}, {R"(\OTHERS)"}};
        const auto bytes = axk::detail::build_fat12_image(hybrid_image, {});
        ASSERT_TRUE(bytes) << bytes.error().message;
        std::ofstream output{directory_ / "hybrid.ima", std::ios::binary};
        output.write(reinterpret_cast<const char *>(bytes->data()), static_cast<std::streamsize>(bytes->size()));
        ASSERT_TRUE(output);
    }

    auto sandbox = axk::app::Sandbox::create({{"fixture", "Fixture", directory_, false}});
    ASSERT_TRUE(sandbox) << sandbox.error().message;
    axk::app::ImageSessionManager sessions{*sandbox};
    const axk::server::OpenApiValidator validator;

    for (const auto *blank_name : {"blank_quick.ima", "blank_full.ima"}) {
        const auto opened = sessions.open({.sources = {{"fixture", blank_name}}, .selected_formats = {}}, "owner");
        ASSERT_TRUE(opened) << blank_name << ": " << opened.error().message;
        ASSERT_EQ(opened->documents.size(), 1U) << blank_name;
        EXPECT_EQ(opened->documents.front().format_id, "yamaha.a-series");
        const auto wire = validator.wire_value("ImageSession", axk::app::image_session_summary_json(*opened));
        EXPECT_TRUE(validator.validate("ImageSession", wire)) << wire.dump();
    }

    for (const auto *non_device_name : {"generic_empty.ima", "hybrid.ima"}) {
        const auto opened = sessions.open({.sources = {{"fixture", non_device_name}}, .selected_formats = {}}, "owner");
        ASSERT_TRUE(opened) << non_device_name << ": " << opened.error().message;
        EXPECT_TRUE(opened->documents.empty()) << non_device_name;
    }
}

} // namespace
