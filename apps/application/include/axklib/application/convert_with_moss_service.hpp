#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "axklib/application/contracts.hpp"
#include "axklib/application/convert_with_moss.hpp"
#include "axklib/application/filesystem.hpp"
#include "axklib/application/operation_registry.hpp"
#include "axklib/application/uploads.hpp"
#include "axklib/io.hpp"
#include "axklib/package.hpp"

namespace axk::app {

class DownloadArchiveStore;
class ImageSessionManager;

struct ConvertWithMossRuntimeConfig {
    ConvertWithMossInspectionResult inspection;
    std::filesystem::path staging_directory;
    bool allow_local_host_paths{};
};

using ConvertWithMossRuntimeProvider = std::function<Result<ConvertWithMossRuntimeConfig>(const CancellationToken &)>;

struct StagedConvertWithMossObjectCounts {
    std::size_t programs{};
    std::size_t sample_banks{};
    std::size_t samples{};
    std::size_t wave_data{};
    std::size_t sequences{};
};

struct StagedConvertWithMossItem {
    std::string staged_item_id;
    std::size_t source_image_index{};
    std::string source_filename;
    axk::PackageKind package_kind{axk::PackageKind::volume};
    axk::PackageRootKind root_kind{axk::PackageRootKind::volume};
    std::string display_name;
    std::string source_volume_name;
    std::optional<std::string> parent_volume_item_id;
    axk::PackageRootSelector selector;
    std::size_t object_count{};
    StagedConvertWithMossObjectCounts object_counts;
    std::uint64_t total_payload_bytes{};
    bool valid{true};
    std::vector<axk::PackageIssue> issues;
};

struct StagedConvertWithMossImportData {
    std::filesystem::path run_directory;
    std::vector<std::filesystem::path> hds_files;
    std::uint64_t total_disk_bytes{};
    std::vector<StagedConvertWithMossItem> items;
};

struct StoredConvertWithMossImport {
    std::string staged_import_id;
    std::uint64_t expires_in_seconds{};
};

class ConvertWithMossStagingStore {
  public:
    using Clock = std::chrono::steady_clock;

    explicit ConvertWithMossStagingStore(std::chrono::seconds retention = std::chrono::minutes{30},
                                         std::size_t maximum_imports_per_owner = 16U,
                                         std::size_t maximum_total_imports = 32U,
                                         std::uint64_t maximum_retained_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL);
    ~ConvertWithMossStagingStore();
    ConvertWithMossStagingStore(const ConvertWithMossStagingStore &) = delete;
    ConvertWithMossStagingStore &operator=(const ConvertWithMossStagingStore &) = delete;
    ConvertWithMossStagingStore(ConvertWithMossStagingStore &&) noexcept;
    ConvertWithMossStagingStore &operator=(ConvertWithMossStagingStore &&) noexcept;

    // Single-request cache reusing opened staged .hds MediaContainers across multiple volume/item builds.
    // Not thread-safe; scope to one planning pass because it pins staging directory leases until destroyed.
    class SelectionSession {
      public:
        SelectionSession();
        ~SelectionSession();
        SelectionSession(SelectionSession &&) noexcept;
        SelectionSession &operator=(SelectionSession &&) noexcept;
        SelectionSession(const SelectionSession &) = delete;
        SelectionSession &operator=(const SelectionSession &) = delete;

      private:
        friend class ConvertWithMossStagingStore;
        struct Cache;
        std::unique_ptr<Cache> cache_;
    };

    [[nodiscard]] Result<StoredConvertWithMossImport> store(std::string owner_id, StagedConvertWithMossImportData data);
    [[nodiscard]] Result<axk::PortablePackage> build_selection_package(std::string_view staged_import_id,
                                                                       std::span<const std::string> staged_item_ids,
                                                                       std::string_view owner_id,
                                                                       const CancellationToken &cancellation = {},
                                                                       SelectionSession *session = nullptr);
    [[nodiscard]] Result<void> release(std::string_view staged_import_id, std::string_view owner_id);
    void cleanup_expired();

  private:
    struct State;
    std::shared_ptr<State> state_;
};

[[nodiscard]] Result<std::size_t>
cleanup_abandoned_convert_with_moss_staging(const std::filesystem::path &staging_directory);

[[nodiscard]] Result<void> bind_convert_with_moss_operations(OperationRegistry &registry, const Sandbox &sandbox,
                                                             UploadStore &uploads, ImageSessionManager &images,
                                                             DownloadArchiveStore &downloads,
                                                             ConvertWithMossStagingStore &staging_store,
                                                             ConvertWithMossRuntimeProvider runtime_provider);

} // namespace axk::app
