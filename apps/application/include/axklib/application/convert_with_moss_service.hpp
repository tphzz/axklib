#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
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

struct StagedConvertWithMossPackage {
    std::string staged_package_id;
    std::string source_filename;
    axk::PortablePackage package;
    std::uint64_t retained_payload_bytes{};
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
                                         std::uint64_t maximum_retained_bytes = 1024ULL * 1024ULL * 1024ULL);
    ~ConvertWithMossStagingStore();
    ConvertWithMossStagingStore(const ConvertWithMossStagingStore &) = delete;
    ConvertWithMossStagingStore &operator=(const ConvertWithMossStagingStore &) = delete;
    ConvertWithMossStagingStore(ConvertWithMossStagingStore &&) noexcept;
    ConvertWithMossStagingStore &operator=(ConvertWithMossStagingStore &&) noexcept;

    [[nodiscard]] Result<StoredConvertWithMossImport> store(std::string owner_id,
                                                            std::vector<StagedConvertWithMossPackage> packages);
    [[nodiscard]] Result<axk::PortablePackage>
    clone_package(std::string_view staged_import_id, std::string_view staged_package_id, std::string_view owner_id);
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
