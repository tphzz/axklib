#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

#include <nlohmann/json.hpp>

#include "axklib/alteration.hpp"
#include "axklib/audio.hpp"
#include "axklib/audio_export.hpp"
#include "axklib/capacity_admission_internal.hpp"
#include "axklib/catalog.hpp"
#include "axklib/catalog_internal.hpp"
#include "axklib/package.hpp"
#include "axklib/package_archive.hpp"
#include "axklib/package_import_planning.hpp"
#include "axklib/relationship.hpp"
#include "axklib/sfs.hpp"
#include "axklib/writer.hpp"

namespace {

using Clock = std::chrono::steady_clock;

struct Measurement {
    std::string name;
    double wall_ms{};
};

Measurement measure(std::string name, const std::function<void()> &operation) {
    const auto start = Clock::now();
    operation();
    const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    return {std::move(name), elapsed};
}

std::uint64_t peak_memory_bytes() {
#if defined(__unix__) || defined(__APPLE__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return 0U;
#if defined(__APPLE__)
    return static_cast<std::uint64_t>(usage.ru_maxrss);
#else
    return static_cast<std::uint64_t>(usage.ru_maxrss) * 1024U;
#endif
#else
    return 0U;
#endif
}

template <typename T> const T &require(const axk::Result<T> &result, std::string_view label) {
    if (!result)
        throw std::runtime_error(std::string{label} + ": " + axk::render_error(result.error()));
    return *result;
}

} // namespace

int main(int argc, char **argv) try {
    if (argc != 3) {
        std::cerr << "usage: axk_workflow_benchmark IMAGE OUTPUT_JSON\n";
        return 2;
    }
    const std::filesystem::path source{argv[1]};
    const std::filesystem::path output_json{argv[2]};
    const auto scratch = output_json.parent_path() / "benchmark-tmp";
    std::error_code filesystem_error;
    std::filesystem::remove_all(scratch, filesystem_error);
    std::filesystem::create_directories(scratch);
    std::vector<Measurement> measurements;

    axk::Container container;
    measurements.push_back(measure("cold_open", [&] { container = require(axk::open_image(source), "open"); }));
    axk::ObjectCatalog catalog;
    measurements.push_back(
        measure("inventory", [&] { catalog = require(axk::build_object_catalog(container), "inventory"); }));
    axk::RelationshipGraph graph;
    measurements.push_back(measure("relationships", [&] { graph = axk::build_relationship_graph(catalog); }));
    const auto waveform = std::ranges::find_if(
        catalog.objects, [](const auto &object) { return object.object.header.type == axk::ObjectType::smpl; });
    measurements.push_back(measure("preview", [&] {
        if (waveform == catalog.objects.end())
            throw std::runtime_error("benchmark fixture has no waveform");
        const auto decoded = require(axk::decode_waveform(container, *waveform), "decode waveform");
        static_cast<void>(require(axk::build_preview_envelope(decoded, 512U), "preview"));
    }));
    measurements.push_back(measure("exact_export", [&] {
        const auto plan = require(axk::build_export_plan(container, catalog, graph), "export plan");
        static_cast<void>(require(axk::write_export_audio(plan, scratch / "export"), "export"));
    }));

    const auto build = require(
        axk::parse_hds_build_manifest(
            R"({"schema_version":"1.0","size_bytes":1048576,"partitions":[{"name":"hd1","volumes":[{"name":"Volume","waveforms":[],"samples":[]}]}]})"),
        "build manifest");
    measurements.push_back(measure("fresh_write", [&] {
        static_cast<void>(require(axk::write_hds_image(build, scratch / "fresh.hds"), "fresh write"));
    }));
    const auto alteration = require(
        axk::parse_alteration_manifest(
            R"({"schema_version":"1.0","operations":[{"id":"delete","type":"delete_volume","partition_index":0,"volume_name":"New Volume"}]})"),
        "alteration manifest");
    measurements.push_back(measure("alteration_plan", [&] {
        static_cast<void>(require(axk::inspect_hds_alteration(source, alteration), "alteration inspection"));
    }));
    measurements.push_back(measure("alteration_apply", [&] {
        static_cast<void>(require(axk::alter_hds(source, alteration, scratch / "altered.hds"), "alteration apply"));
    }));

    const auto source_media = require(axk::open_media(source), "open media");
    const auto &source_container = std::get<axk::Container>(source_media.storage());
    const auto metadata_catalog = require(axk::detail::build_object_catalog(source_container, 64U * 1024U * 1024U, {},
                                                                            axk::MediaObjectReadMode::decoded_metadata),
                                          "metadata catalog");
    std::vector<const axk::ObjectSnapshot *> metadata_ptrs;
    metadata_ptrs.reserve(metadata_catalog.objects.size());
    for (const auto &object : metadata_catalog.objects)
        metadata_ptrs.push_back(&object);
    axk::PackageRootSelector benchmark_selector;
    benchmark_selector.kind = axk::PackageRootKind::volume;
    benchmark_selector.partition_index = std::uint8_t{0U};
    benchmark_selector.volume_name = "New Volume";
    const std::array<axk::PackageRootSelector, 1> benchmark_selectors{benchmark_selector};
    const auto built_package = require(axk::build_portable_package(source_media, benchmark_selectors), "build package");
    const std::array<axk::PortablePackage, 1> packages{built_package.package};
    const auto source_reader = require(axk::FileReader::open(source), "open reader");
    const auto snapshot_id =
        axk::package_internal::hex_digest(require(axk::package_internal::sha256_reader(*source_reader), "sha256"));
    axk::PackageImportRequest package_request;
    axk::PackageRootDestination package_destination;
    package_destination.package_index = 0U;
    package_destination.root_index = 0U;
    package_destination.partition_index = 0U;
    package_destination.volume_name = "BenchVol";
    package_destination.create_destination = true;
    package_request.root_destinations.push_back(package_destination);
    axk::package_import_internal::RetainedPackageImportStats plan_stats;
    measurements.push_back(measure("package_import_plan", [&] {
        const axk::package_import_internal::RetainedPackageImportTarget retained{
            source_reader,           source,      &source_media, snapshot_id, metadata_ptrs,
            metadata_catalog.issues, &plan_stats, true};
        const auto plan =
            require(axk::package_import_internal::plan_package_import_retained(retained, packages, package_request),
                    "package import plan");
        static_cast<void>(require(
            axk::detail::inspect_planned_sfs_package_capacity(source_container, packages, plan, metadata_ptrs, {}),
            "package import capacity"));
    }));

    nlohmann::ordered_json report = {
        {"schema_version", "1.0"},
        {"source_size_bytes", std::filesystem::file_size(source)},
        {"object_count", catalog.objects.size()},
        {"peak_memory_bytes", peak_memory_bytes()},
#if defined(__clang__)
        {"compiler", "clang"},
#elif defined(__GNUC__)
        {"compiler", "gcc"},
#elif defined(_MSC_VER)
        {"compiler", "msvc"},
#else
        {"compiler", "unknown"},
#endif
        {"metrics", nlohmann::ordered_json::array()},
    };
    const auto source_bytes = std::filesystem::file_size(source);
    for (const auto &measurement : measurements) {
        const auto bytes = measurement.name == "fresh_write" ? 1'048'576U : source_bytes;
        const auto throughput =
            measurement.wall_ms <= 0.0 ? 0.0 : static_cast<double>(bytes) / (measurement.wall_ms / 1000.0);
        report["metrics"].push_back({{"name", measurement.name},
                                     {"wall_ms", measurement.wall_ms},
                                     {"bytes_processed", bytes},
                                     {"bytes_per_second", throughput}});
    }
    std::filesystem::create_directories(output_json.parent_path());
    std::ofstream{output_json} << report.dump(2) << '\n';
    std::filesystem::remove_all(scratch, filesystem_error);
    return 0;
} catch (const std::exception &exception) {
    std::cerr << exception.what() << '\n';
    return 1;
}
