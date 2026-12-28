#include <gtest/gtest.h>

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>

#include "axklib/application/convert_with_moss.hpp"

namespace {

class ScopedEnvVar {
  public:
    ScopedEnvVar(std::string name, std::string value) : name_(std::move(name)) {
#if defined(_WIN32)
        char *buf = nullptr;
        std::size_t len = 0;
        if (_dupenv_s(&buf, &len, name_.c_str()) == 0 && buf != nullptr) {
            previous_ = std::string{buf};
            std::free(buf);
        }
        _putenv_s(name_.c_str(), value.c_str());
#else
        if (const char *raw = std::getenv(name_.c_str()); raw != nullptr)
            previous_ = std::string{raw};
        ::setenv(name_.c_str(), value.c_str(), 1);
#endif
    }
    ~ScopedEnvVar() {
#if defined(_WIN32)
        _putenv_s(name_.c_str(), previous_ ? previous_->c_str() : "");
#else
        if (previous_)
            ::setenv(name_.c_str(), previous_->c_str(), 1);
        else
            ::unsetenv(name_.c_str());
#endif
    }

  private:
    std::string name_;
    std::optional<std::string> previous_;
};

TEST(ConvertWithMossFormatsTest, ParsesVersionAllowedFormatsProgressAndUnknownFallback) {
    EXPECT_EQ(axk::app::parse_convert_with_moss_version("ConvertWithMoss 22.2.0\n"),
              std::optional<std::string>{"22.2.0"});
    EXPECT_EQ(axk::app::parse_convert_with_moss_version("SomethingElse 1.0\n"), std::nullopt);

    EXPECT_FALSE(axk::app::is_convert_with_moss_version_supported("21.9.9"));
    EXPECT_FALSE(axk::app::is_convert_with_moss_version_supported("22.1.9"));
    EXPECT_FALSE(axk::app::is_convert_with_moss_version_supported("22.1"));
    EXPECT_FALSE(axk::app::is_convert_with_moss_version_supported("22.2.0-beta1"));
    EXPECT_FALSE(axk::app::is_convert_with_moss_version_supported("22"));
    EXPECT_FALSE(axk::app::is_convert_with_moss_version_supported("invalid"));
    EXPECT_TRUE(axk::app::is_convert_with_moss_version_supported("22.2.0"));
    EXPECT_TRUE(axk::app::is_convert_with_moss_version_supported("22.2"));
    EXPECT_TRUE(axk::app::is_convert_with_moss_version_supported("22.2.0+build42"));
    EXPECT_TRUE(axk::app::is_convert_with_moss_version_supported("22.2.1"));
    EXPECT_TRUE(axk::app::is_convert_with_moss_version_supported("22.3.0"));
    EXPECT_TRUE(axk::app::is_convert_with_moss_version_supported("23.0.0"));
    EXPECT_TRUE(axk::app::is_convert_with_moss_version_supported("100.0.0"));

    const auto formats = axk::app::parse_convert_with_moss_allowed_formats(
        "Invalid value for source format: list\nAllowed values are: [sfz, aseries, nki, customfuture, sfz]\n");
    ASSERT_EQ(formats.size(), 4U);
    EXPECT_EQ(formats[0], "aseries");
    EXPECT_EQ(formats[1], "customfuture");
    EXPECT_EQ(formats[2], "nki");
    EXPECT_EQ(formats[3], "sfz");

    const auto progress =
        axk::app::parse_convert_with_moss_progress_line("CWM_PROGRESS pct=42 phase=sample detail=Kick 01.wav");
    ASSERT_TRUE(progress.has_value());
    EXPECT_EQ(progress->percent, 42U);
    EXPECT_EQ(progress->phase, "sample");
    EXPECT_EQ(progress->detail, "Kick 01.wav");

    const auto done = axk::app::parse_convert_with_moss_progress_line("CWM_PROGRESS pct=100 phase=done detail=");
    ASSERT_TRUE(done.has_value());
    EXPECT_EQ(done->percent, 100U);
    EXPECT_EQ(done->phase, "done");
    EXPECT_EQ(done->detail, "");

    EXPECT_EQ(axk::app::parse_convert_with_moss_progress_line("not progress"), std::nullopt);

    const auto known = axk::app::describe_convert_with_moss_format("sfz");
    EXPECT_EQ(known.id, "sfz");
    EXPECT_EQ(known.label, "SFZ (.sfz)");
    EXPECT_EQ(known.group, "Software & Open");

    const auto unknown = axk::app::describe_convert_with_moss_format("brandnewformat");
    EXPECT_EQ(unknown.id, "brandnewformat");
    EXPECT_EQ(unknown.label, "brandnewformat");
    EXPECT_EQ(unknown.group, "Other");
}

TEST(ConvertWithMossLocatorTest, InspectsFakeExecutableDynamicallyAndFiltersASeriesFromLists) {
    ScopedEnvVar fake_mode{"AXK_FAKE_CWM_MODE", "1"};
    ScopedEnvVar fake_ver{"AXK_FAKE_CWM_VERSION", "22.2.0"};
    ScopedEnvVar fake_src{"AXK_FAKE_CWM_SOURCES", "sfz, nki, aseries, futureinput"};
    ScopedEnvVar fake_dst{"AXK_FAKE_CWM_DESTS", "sfz, decentsampler, aseries, futureout"};

    axk::app::ConvertWithMossResolutionInput input;
    input.mode = axk::app::ConvertWithMossMode::custom;
    input.configured_executable = std::filesystem::path{AXK_EXTERNAL_PROCESS_TEST_HELPER};

    const auto inspected = axk::app::inspect_convert_with_moss(input);
    EXPECT_EQ(inspected.status, axk::app::ConvertWithMossStatus::available) << inspected.status_message;
    EXPECT_EQ(inspected.detection_source, axk::app::ConvertWithMossDetectionSource::custom);
    EXPECT_EQ(inspected.version, std::optional<std::string>{"22.2.0"});
    EXPECT_TRUE(inspected.supports_a_series_import);
    EXPECT_TRUE(inspected.supports_a_series_export);
    ASSERT_EQ(inspected.import_source_formats.size(), 3U);
    ASSERT_EQ(inspected.export_destination_formats.size(), 3U);

    // Unknown formats returned by CLI are preserved under "Other" rather than dropped.
    EXPECT_EQ(inspected.import_source_formats.back().id, "futureinput");
    EXPECT_EQ(inspected.import_source_formats.back().group, "Other");
    EXPECT_EQ(inspected.export_destination_formats.back().id, "futureout");
    EXPECT_EQ(inspected.export_destination_formats.back().group, "Other");
}

TEST(ConvertWithMossLocatorTest, RejectsVersionsBelowMinimum22_2_0EvenWithASeriesSupport) {
    ScopedEnvVar fake_mode{"AXK_FAKE_CWM_MODE", "1"};
    ScopedEnvVar fake_ver{"AXK_FAKE_CWM_VERSION", "22.1.9"};
    ScopedEnvVar fake_src{"AXK_FAKE_CWM_SOURCES", "sfz, aseries"};
    ScopedEnvVar fake_dst{"AXK_FAKE_CWM_DESTS", "sfz, aseries"};

    axk::app::ConvertWithMossResolutionInput input;
    input.mode = axk::app::ConvertWithMossMode::custom;
    input.configured_executable = std::filesystem::path{AXK_EXTERNAL_PROCESS_TEST_HELPER};

    const auto inspected = axk::app::inspect_convert_with_moss(input);
    EXPECT_EQ(inspected.status, axk::app::ConvertWithMossStatus::unsupported_version);
    EXPECT_EQ(inspected.version, std::optional<std::string>{"22.1.9"});
    EXPECT_NE(inspected.status_message.find("22.2.0"), std::string::npos);
    EXPECT_FALSE(inspected.supports_a_series_import);
    EXPECT_FALSE(inspected.supports_a_series_export);
    EXPECT_TRUE(inspected.import_source_formats.empty());
    EXPECT_TRUE(inspected.export_destination_formats.empty());
}

TEST(ConvertWithMossLocatorTest, FlagsUnsupportedVersionWithoutASeriesSupport) {
    ScopedEnvVar fake_mode{"AXK_FAKE_CWM_MODE", "1"};
    ScopedEnvVar fake_ver{"AXK_FAKE_CWM_VERSION", "22.2.0"};
    ScopedEnvVar fake_src{"AXK_FAKE_CWM_SOURCES", "sfz, nki"};
    ScopedEnvVar fake_dst{"AXK_FAKE_CWM_DESTS", "sfz, sf2"};

    axk::app::ConvertWithMossResolutionInput input;
    input.mode = axk::app::ConvertWithMossMode::custom;
    input.configured_executable = std::filesystem::path{AXK_EXTERNAL_PROCESS_TEST_HELPER};

    const auto inspected = axk::app::inspect_convert_with_moss(input);
    EXPECT_EQ(inspected.status, axk::app::ConvertWithMossStatus::unsupported_version);
    EXPECT_NE(inspected.status_message.find("aseries"), std::string::npos);
    EXPECT_FALSE(inspected.supports_a_series_import);
    EXPECT_FALSE(inspected.supports_a_series_export);
    EXPECT_TRUE(inspected.import_source_formats.empty());
    EXPECT_TRUE(inspected.export_destination_formats.empty());
}

TEST(ConvertWithMossLocatorTest, DisabledModeSkipsProbing) {
    axk::app::ConvertWithMossResolutionInput input;
    input.mode = axk::app::ConvertWithMossMode::disabled;
    const auto inspected = axk::app::inspect_convert_with_moss(input);
    EXPECT_EQ(inspected.status, axk::app::ConvertWithMossStatus::disabled);
}

} // namespace
