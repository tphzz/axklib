#include "axklib/application/operation_registry.hpp"
#include "operation_registry_capacity.hpp"
#include "operation_registry_conversions.hpp"
#include "operation_registry_devices.hpp"
#include "operation_registry_filesystem.hpp"
#include "operation_registry_floppy.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "axklib/application/system_service.hpp"

#include "operation_registry_program_assignments.hpp"

namespace {

using axk::app::ExecutionMode;
using axk::app::HttpMethod;
using axk::app::OperationClass;
using axk::app::OperationDescriptor;
const std::array descriptors{
    OperationDescriptor{"system.version",
                        "axklib --version",
                        HttpMethod::get,
                        "/api/v1/system/version",
                        ExecutionMode::request,
                        {},
                        "EmptyRequest",
                        "VersionResponse"},
    OperationDescriptor{"images.open",
                        {},
                        HttpMethod::post,
                        "/api/v1/images",
                        ExecutionMode::job,
                        {},
                        "ImageOpenRequest",
                        "ImageSession",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"report.info",
                        "axklib info",
                        HttpMethod::post,
                        "/api/v1/reports/info",
                        ExecutionMode::job,
                        {},
                        "InfoRequest",
                        "InfoResult"},
    OperationDescriptor{"report.objects",
                        "axklib objects",
                        HttpMethod::post,
                        "/api/v1/reports/objects",
                        ExecutionMode::job,
                        {},
                        "ObjectsRequest",
                        "ReportResult"},
    OperationDescriptor{"report.relationships",
                        "axklib relationships",
                        HttpMethod::post,
                        "/api/v1/reports/relationships",
                        ExecutionMode::job,
                        {},
                        "RelationshipsRequest",
                        "RelationshipsResult"},
    OperationDescriptor{"report.inventory",
                        "axklib inventory",
                        HttpMethod::post,
                        "/api/v1/reports/inventory",
                        ExecutionMode::job,
                        {},
                        "InventoryRequest",
                        "InventoryResult"},
    OperationDescriptor{"report.coverage",
                        "axklib coverage",
                        HttpMethod::post,
                        "/api/v1/reports/coverage",
                        ExecutionMode::job,
                        {},
                        "CoverageRequest",
                        "ReportResult"},
    OperationDescriptor{"corpus.audit",
                        "axklib corpus audit",
                        HttpMethod::post,
                        "/api/v1/corpus-audits",
                        ExecutionMode::job,
                        {},
                        "CorpusAuditRequest",
                        "CorpusAuditResult"},
    OperationDescriptor{"extract.wav", "axklib extract wav", HttpMethod::post, "/api/v1/extractions",
                        ExecutionMode::job, "WAV", "ExtractionRequest", "ExtractionResult", OperationClass::write,
                        true},
    OperationDescriptor{"extract.sfz", "axklib extract sfz", HttpMethod::post, "/api/v1/extractions",
                        ExecutionMode::job, "SFZ", "ExtractionRequest", "ExtractionResult", OperationClass::write,
                        true},
    OperationDescriptor{"package.export",
                        "axklib package export",
                        HttpMethod::post,
                        "/api/v1/package-exports",
                        ExecutionMode::job,
                        {},
                        "PackageExportRequest",
                        "PackageExportResult",
                        OperationClass::write,
                        true},
    OperationDescriptor{"package.inspect",
                        "axklib package inspect",
                        HttpMethod::post,
                        "/api/v1/package-inspections",
                        ExecutionMode::request,
                        {},
                        "PackageReadRequest",
                        "PackageInspection"},
    OperationDescriptor{"audio.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/audio-inspections",
                        ExecutionMode::request,
                        {},
                        "AudioInspectionRequest",
                        "AudioSourceInfo",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"midi.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/midi-inspections",
                        ExecutionMode::request,
                        {},
                        "MidiInspectionRequest",
                        "MidiInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"package.verify",
                        "axklib package verify",
                        HttpMethod::post,
                        "/api/v1/package-verifications",
                        ExecutionMode::request,
                        {},
                        "PackageReadRequest",
                        "PackageVerification"},
    OperationDescriptor{"package.plan_import",
                        "axklib package plan-import",
                        HttpMethod::post,
                        "/api/v1/package-import-plans",
                        ExecutionMode::request,
                        {},
                        "PackageImportPlanRequest",
                        "PackageImportPlan"},
    OperationDescriptor{"package.plan_import.release",
                        {},
                        HttpMethod::post,
                        "/api/v1/package-import-plan-releases",
                        ExecutionMode::request,
                        {},
                        "PlanTokenRequest",
                        "PlanReleaseResult",
                        OperationClass::write,
                        false,
                        false},
    OperationDescriptor{"package.import",
                        "axklib package import",
                        HttpMethod::post,
                        "/api/v1/package-imports",
                        ExecutionMode::job,
                        {},
                        "PackageImportRequest",
                        "PackageImportResult",
                        OperationClass::write,
                        true},
    OperationDescriptor{"images.package_import.plan",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-package-import-plans",
                        ExecutionMode::request,
                        {},
                        "ImageSessionPackageImportPlanRequest",
                        "ImageSessionPackageImportPlan",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.package_import.release",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-package-import-plan-releases",
                        ExecutionMode::request,
                        {},
                        "PlanTokenRequest",
                        "PlanReleaseResult",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.package_import",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-package-imports",
                        ExecutionMode::job,
                        {},
                        "PackageImportRequest",
                        "ImageSessionPackageImportResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.package_export",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-package-exports",
                        ExecutionMode::job,
                        {},
                        "ImageSessionPackageExportRequest",
                        "ImageSessionPackageExportResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.volume_package_export.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-volume-package-export-inspections",
                        ExecutionMode::request,
                        {},
                        "ImageSessionVolumePackageExportInspectionRequest",
                        "ImageSessionVolumePackageExportInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.volume_package_export",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-volume-package-exports",
                        ExecutionMode::job,
                        {},
                        "ImageSessionVolumePackageExportRequest",
                        "ImageSessionVolumePackageExportResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.volume_floppy_export.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-volume-floppy-export-inspections",
                        ExecutionMode::request,
                        {},
                        "ImageSessionVolumeFloppyExportInspectionRequest",
                        "ImageSessionVolumeFloppyExportInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.volume_floppy_export",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-volume-floppy-exports",
                        ExecutionMode::job,
                        {},
                        "ImageSessionVolumeFloppyExportRequest",
                        "ImageSessionVolumeFloppyExportResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.audio_export.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-audio-export-inspections",
                        ExecutionMode::request,
                        {},
                        "ImageSessionAudioExportInspectionRequest",
                        "ImageSessionAudioExportInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.audio_export",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-audio-exports",
                        ExecutionMode::job,
                        {},
                        "ImageSessionAudioExportRequest",
                        "ImageSessionAudioExportResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.sequence_export",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-sequence-exports",
                        ExecutionMode::job,
                        {},
                        "ImageSessionSequenceExportRequest",
                        "ImageSessionSequenceExportResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.media_conversion.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-media-conversion-inspections",
                        ExecutionMode::request,
                        {},
                        "ImageSessionMediaConversionInspectionRequest",
                        "ImageSessionMediaConversionInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.media_conversion",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-media-conversions",
                        ExecutionMode::job,
                        {},
                        "ImageSessionMediaConversionRequest",
                        "ImageSessionMediaConversionResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.extent_layout.repair",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-extent-layout-repairs",
                        ExecutionMode::job,
                        {},
                        "ImageSessionExtentLayoutRepairRequest",
                        "ImageSessionExtentLayoutRepairResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"files.archive",
                        {},
                        HttpMethod::post,
                        "/api/v1/files/archive",
                        ExecutionMode::job,
                        {},
                        "DirectoryArchiveRequest",
                        "DirectoryArchiveResult",
                        OperationClass::read,
                        true,
                        false},
    OperationDescriptor{"report.orphans",
                        "axklib orphans",
                        HttpMethod::post,
                        "/api/v1/reports/orphans",
                        ExecutionMode::job,
                        {},
                        "OrphansRequest",
                        "OrphansResult"},
    OperationDescriptor{"report.validate",
                        "axklib validate",
                        HttpMethod::post,
                        "/api/v1/reports/validation",
                        ExecutionMode::job,
                        {},
                        "ValidationRequest",
                        "ValidationResult"},
    OperationDescriptor{"create.plan",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-build-plans",
                        ExecutionMode::request,
                        {},
                        "ImageBuildPlanRequest",
                        "ImageBuildPlan",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"create.hds.profiles",
                        {},
                        HttpMethod::get,
                        "/api/v1/hard-disk-creation-profiles",
                        ExecutionMode::request,
                        {},
                        "EmptyRequest",
                        "HardDiskCreationProfiles",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"create.hds.plan",
                        {},
                        HttpMethod::post,
                        "/api/v1/hard-disk-build-plans",
                        ExecutionMode::request,
                        {},
                        "HardDiskCreationPlanRequest",
                        "ImageBuildPlan",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"create.floppy.plan",
                        {},
                        HttpMethod::post,
                        "/api/v1/floppy-build-plans",
                        ExecutionMode::request,
                        {},
                        "FloppyCreationPlanRequest",
                        "ImageBuildPlan",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"create.hds", "axklib create hds", HttpMethod::post, "/api/v1/image-builds", ExecutionMode::job,
                        "HDS", "ImageBuildRequest", "ImageBuildResult", OperationClass::write, true},
    OperationDescriptor{"create.floppy", "axklib create floppy", HttpMethod::post, "/api/v1/image-builds",
                        ExecutionMode::job, "FLOPPY", "ImageBuildRequest", "ImageBuildResult", OperationClass::write,
                        true},
    OperationDescriptor{"create.iso", "axklib create iso", HttpMethod::post, "/api/v1/image-builds", ExecutionMode::job,
                        "ISO", "ImageBuildRequest", "ImageBuildResult", OperationClass::write, true},
    OperationDescriptor{"create.manifest",
                        "axklib create manifest",
                        HttpMethod::post,
                        "/api/v1/manifest-templates",
                        ExecutionMode::request,
                        {},
                        "ManifestTemplateRequest",
                        "ManifestTemplateResult"},
    OperationDescriptor{"alter.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-alteration-inspections",
                        ExecutionMode::request,
                        {},
                        "ImageAlterationInspectionRequest",
                        "ImageAlterationInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"alter.hds",
                        "axklib alter hds",
                        HttpMethod::post,
                        "/api/v1/image-alterations",
                        ExecutionMode::job,
                        {},
                        "ImageAlterationRequest",
                        "ImageAlterationResult",
                        OperationClass::write,
                        true},
    OperationDescriptor{"images.alter",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-session-alterations",
                        ExecutionMode::job,
                        {},
                        "ImageSessionAlterationRequest",
                        "ImageSessionAlterationResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.deletion.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-object-deletion-inspections",
                        ExecutionMode::request,
                        {},
                        "ImageObjectDeletionRequest",
                        "ImageObjectDeletionInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.volume_deletion.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-volume-deletion-inspections",
                        ExecutionMode::request,
                        {},
                        "ImageVolumeDeletionInspectionRequest",
                        "ImageVolumeDeletionInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.placement.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-object-placement-inspections",
                        ExecutionMode::request,
                        {},
                        "ImagePlacementInspectionRequest",
                        "ImagePlacementInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.placement.repair",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-object-placement-repairs",
                        ExecutionMode::job,
                        {},
                        "ImagePlacementRepairRequest",
                        "ImageSessionAlterationResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.deletion.orphans.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-wave-data-orphan-inspections",
                        ExecutionMode::request,
                        {},
                        "ImageWaveDataOrphanInspectionRequest",
                        "ImageWaveDataOrphanInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.programs.generate.inspect",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-program-generation-inspections",
                        ExecutionMode::request,
                        {},
                        "ImageProgramGenerationInspectionRequest",
                        "ImageProgramGenerationInspection",
                        OperationClass::read,
                        false,
                        false},
    OperationDescriptor{"images.programs.generate",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-program-generations",
                        ExecutionMode::job,
                        {},
                        "ImageProgramGenerationRequest",
                        "ImageProgramGenerationResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"images.delete",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-object-deletions",
                        ExecutionMode::job,
                        {},
                        "ImageObjectDeletionRequest",
                        "ImageObjectDeletionResult",
                        OperationClass::write,
                        true,
                        false},
    OperationDescriptor{"alter.manifest",
                        "axklib alter manifest",
                        HttpMethod::post,
                        "/api/v1/alteration-manifest-templates",
                        ExecutionMode::request,
                        {},
                        "AlterationManifestTemplateRequest",
                        "ManifestTemplateResult"},
    OperationDescriptor{"images.preview",
                        {},
                        HttpMethod::post,
                        "/api/v1/image-waveform-previews",
                        ExecutionMode::job,
                        {},
                        "ImagePreviewRequest",
                        "ImageWaveformPreview",
                        OperationClass::read,
                        false,
                        false,
                        true},
    OperationDescriptor{"auditions.prepare",
                        {},
                        HttpMethod::post,
                        "/api/v1/auditions",
                        ExecutionMode::job,
                        {},
                        "AuditionPrepareRequest",
                        "AuditionBundle",
                        OperationClass::read,
                        false,
                        false,
                        true},
};

axk::app::Error registry_error(std::string code, std::string message) { return {std::move(code), std::move(message)}; }

} // namespace

axk::app::Result<void> axk::app::OperationRegistry::declare(OperationDescriptor descriptor) {
    if (descriptor.id.empty() || (descriptor.cli_parity && descriptor.cli_command.empty()) ||
        descriptor.route.empty() || descriptor.request_schema.empty() || descriptor.result_schema.empty()) {
        return std::unexpected(registry_error("invalid_operation_descriptor", "operation metadata is incomplete"));
    }
    if (!descriptor.route.starts_with("/api/v1/")) {
        return std::unexpected(registry_error("invalid_operation_descriptor", "operation route must be in the v1 API"));
    }
    if (by_id_.contains(descriptor.id))
        return std::unexpected(registry_error("duplicate_operation", "operation ID is already registered"));
    if (!descriptor.cli_command.empty() &&
        std::ranges::any_of(operations_, [&descriptor](const RegisteredOperation &operation) {
            return operation.descriptor.cli_command == descriptor.cli_command;
        })) {
        return std::unexpected(registry_error("duplicate_operation", "CLI command path is already registered"));
    }
    by_id_.emplace(descriptor.id, operations_.size());
    operations_.push_back({std::move(descriptor), {}, {}, 0U});
    return {};
}

axk::app::Result<void> axk::app::OperationRegistry::bind_path_accesses(std::string_view operation_id,
                                                                       PathAccessResolver resolver) {
    const auto found = by_id_.find(std::string{operation_id});
    if (found == by_id_.end())
        return std::unexpected(registry_error("unknown_operation", "operation is not registered"));
    if (!resolver)
        return std::unexpected(registry_error("invalid_path_access_resolver", "path access resolver is empty"));
    auto &operation = operations_[found->second];
    if (operation.path_access_resolver) {
        return std::unexpected(
            registry_error("duplicate_path_access_resolver", "operation already has a path access resolver"));
    }
    operation.path_access_resolver = std::move(resolver);
    return {};
}

axk::app::Result<void> axk::app::OperationRegistry::bind(std::string_view operation_id, Handler handler) {
    const auto found = by_id_.find(std::string{operation_id});
    if (found == by_id_.end())
        return std::unexpected(registry_error("unknown_operation", "operation is not registered"));
    if (!handler)
        return std::unexpected(registry_error("invalid_operation_handler", "operation handler is empty"));
    auto &operation = operations_[found->second];
    if (operation.handler)
        return std::unexpected(registry_error("duplicate_operation_handler", "operation already has a handler"));
    operation.handler_type_hash = handler.target_type().hash_code();
    operation.handler = std::move(handler);
    return {};
}

axk::app::Result<axk::app::OperationRegistry::Json>
axk::app::OperationRegistry::invoke(std::string_view operation_id, const Json &input,
                                    const OperationContext &context) const {
    const auto found = by_id_.find(std::string{operation_id});
    if (found == by_id_.end())
        return std::unexpected(registry_error("unknown_operation", "operation is not registered"));
    const auto &operation = operations_[found->second];
    if (!operation.handler) {
        return std::unexpected(
            registry_error("operation_not_implemented", "operation is registered but not implemented"));
    }
    return operation.handler(input, context);
}
axk::app::Result<std::vector<axk::app::PathAccess>>
axk::app::OperationRegistry::path_accesses(std::string_view operation_id, const Json &input,
                                           const OperationContext &context) const {
    const auto found = by_id_.find(std::string{operation_id});
    if (found == by_id_.end())
        return std::unexpected(registry_error("unknown_operation", "operation is not registered"));
    const auto &operation = operations_[found->second];
    if (!operation.path_access_resolver)
        return std::vector<PathAccess>{};
    return operation.path_access_resolver(input, context);
}
std::vector<axk::app::OperationEntry> axk::app::OperationRegistry::entries() const {
    std::vector<OperationEntry> result;
    result.reserve(operations_.size());
    for (const auto &operation : operations_)
        result.push_back({operation.descriptor, static_cast<bool>(operation.handler), operation.handler_type_hash});
    return result;
}

const axk::app::OperationDescriptor *axk::app::OperationRegistry::find(std::string_view operation_id) const noexcept {
    const auto found = by_id_.find(std::string{operation_id});
    return found == by_id_.end() ? nullptr : &operations_[found->second].descriptor;
}

bool axk::app::OperationRegistry::is_implemented(std::string_view operation_id) const noexcept {
    const auto found = by_id_.find(std::string{operation_id});
    return found != by_id_.end() && static_cast<bool>(operations_[found->second].handler);
}

axk::app::OperationRegistry axk::app::make_operation_registry() {
    OperationRegistry registry;
    for (const auto &descriptor : descriptors) {
        if (!registry.declare(descriptor))
            std::terminate();
    }
    for (const auto &descriptor : conversion_descriptors()) {
        if (!registry.declare(descriptor))
            std::terminate();
    }
    for (const auto &descriptor : program_assignment_cleanup_descriptors()) {
        if (!registry.declare(descriptor))
            std::terminate();
    }
    for (const auto &descriptor : capacity_descriptors()) {
        if (!registry.declare(descriptor))
            std::terminate();
    }
    for (const auto &descriptor : filesystem_descriptors()) {
        if (!registry.declare(descriptor))
            std::terminate();
    }
    for (const auto &descriptor : floppy_import_descriptors()) {
        if (!registry.declare(descriptor))
            std::terminate();
    }
    for (const auto &descriptor : device_descriptors()) {
        if (!registry.declare(descriptor))
            std::terminate();
    }
    if (!registry.bind_typed<EmptyRequest, VersionResponse>("system.version", system_version))
        std::terminate();
    return registry;
}
