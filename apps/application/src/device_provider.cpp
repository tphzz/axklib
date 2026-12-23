#include "axklib/application/device_sessions.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

#include "axklib/application/secure_random.hpp"
#include "device_sessions_internal.hpp"
#include "read_diagnostics.hpp"

#if defined(AXK_BUILD_DEVICES)
#include "device_candidates.hpp"
#include "device_errors.hpp"
#include "device_native_safety.hpp"
#include "rawdisk/block_device.hpp"
#include "rawdisk/ownership.hpp"
#include "rawdisk/scsi2sd/v6.hpp"
#include "rawdisk/scsi2sd/xml.hpp"
#endif

namespace axk::app {
namespace {

#if defined(AXK_BUILD_DEVICES)
using device_detail::native_error;

class NativeTransport final : public DeviceTransport {
  public:
    NativeTransport(rawdisk::DeviceInfo info, std::shared_ptr<void> lease,
                    std::shared_ptr<rawdisk::AuthorizationSession> authorization,
                    std::unique_ptr<rawdisk::BlockDevice> device, std::vector<rawdisk::Range> protected_ranges,
                    std::map<std::uint64_t, std::vector<std::byte>> layout_guards)
        : info_(std::move(info)), lease_(std::move(lease)), authorization_(std::move(authorization)),
          device_(std::move(device)), protected_ranges_(std::move(protected_ranges)),
          layout_guards_(std::move(layout_guards)) {}

    std::uint64_t size() const noexcept override { return info_.size_bytes; }
    std::uint32_t sector_size() const noexcept override { return info_.sector_size; }
    std::string carrier_identity() const override { return info_.carrier_id; }
    std::string media_identity() const override {
        auto result = std::format("{}:{}:{}:{}", info_.model, info_.serial, info_.size_bytes, info_.sector_size);
        for (const auto &[offset, bytes] : layout_guards_)
            result += std::format(":{}:{}", offset, *device_detail::digest(bytes));
        return result;
    }
    Result<void> verify_bound() const override {
        std::unique_lock lock{mutex_, std::defer_lock};
        {
            const ReadDiagnosticTimer wait{ReadMetric::transport_wait};
            lock.lock();
        }
        return verify_locked();
    }
    Result<void> authorize_writes() override {
        const std::scoped_lock lock{mutex_};
        if (auto checked = verify_locked(); !checked)
            return checked;
        if (device_->writable())
            return {};
        device_.reset();
        auto opened = rawdisk::open_device(info_, rawdisk::Access::ReadWrite, authorization_);
        if (!opened) {
            const auto err = opened.error();
            if (err == rawdisk::make_error_code(rawdisk::Errc::elevation_cancelled) ||
                err == rawdisk::make_error_code(rawdisk::Errc::authorization_denied)) {
                // If the user cancelled or declined the OS elevation prompt, try to restore
                // the read-only handle so browsing can continue; otherwise fail closed.
                auto reopened = rawdisk::open_device(info_, rawdisk::Access::ReadOnly, authorization_);
                if (reopened) {
                    device_ = std::move(*reopened);
                    if (verify_locked())
                        return std::unexpected(native_error(err));
                    device_.reset();
                }
            }
            invalidated_ = true;
            return std::unexpected(native_error(err));
        }
        device_ = std::move(*opened);
        return verify_locked();
    }
    bool has_write_handle() const override {
        const std::scoped_lock lock{mutex_};
        return device_ && device_->writable();
    }
    bool invalidated() const noexcept override {
        const std::scoped_lock lock{mutex_};
        return invalidated_ || !device_;
    }
    Result<DeviceWriteSafety> inspect_write_safety() const override {
        const std::scoped_lock lock{mutex_};
        if (auto checked = verify_locked(); !checked)
            return std::unexpected(checked.error());
        return device_detail::native_write_safety(info_, initialization_claim_ ? device_.get() : nullptr,
                                                  authorization_.get());
    }
    Result<void> authorize_initialization(const DeviceWriteSafety &expected) override {
        const std::scoped_lock lock{mutex_};
        if (!device_ || device_->writable() || initialization_claim_)
            return std::unexpected(
                Error{"device_format_claim_required", "Formatting requires a fresh read-only connection"});
        auto inspected = device_detail::native_write_safety(info_, nullptr, authorization_.get());
        if (!inspected || !inspected->complete || !inspected->non_dismounting_claim_supported ||
            !inspected->mounted.empty() || inspected->membership != expected.membership)
            return std::unexpected(Error{"device_busy", "Device safety state changed or prevents formatting"});
        device_.reset();
        auto opened = rawdisk::open_device(info_, rawdisk::Access::ReadWriteUnmounted, authorization_);
        if (!opened) {
            invalidated_ = true;
            return std::unexpected(native_error(opened.error()));
        }
        device_ = std::move(*opened);
        initialization_claim_ = expected.membership;
        return verify_locked();
    }
    Result<void> verify_initialization_claim() const override {
        const std::scoped_lock lock{mutex_};
        if (!initialization_claim_ || !device_ || !device_->writable())
            return std::unexpected(
                Error{"device_format_claim_required", "No non-dismounting initialization claim is held"});
        return verify_locked();
    }
    Result<void> verify_read_bound() const override {
        std::unique_lock lock{mutex_, std::defer_lock};
        {
            const ReadDiagnosticTimer wait{ReadMetric::transport_wait};
            lock.lock();
        }
        if (invalidated_ || !device_)
            return std::unexpected(Error{"device_disconnected", "device session is disconnected"});
        auto checked = [&] {
            const ReadDiagnosticTimer identity{ReadMetric::identity_time};
            return device_->verify_binding();
        }();
        if (!checked) {
            invalidated_ = true;
            return std::unexpected(native_error(checked.error()));
        }
        return verify_layout_locked();
    }
    axk::Result<void> read_exact_at(std::uint64_t offset, std::span<std::byte> bytes) const override {
        std::unique_lock lock{mutex_, std::defer_lock};
        {
            const ReadDiagnosticTimer wait{ReadMetric::transport_wait};
            lock.lock();
        }
        if (invalidated_ || !device_)
            return std::unexpected(axk::make_error(axk::ErrorCode::io_read_failed, axk::ErrorCategory::io,
                                                   "device session is disconnected"));
        if (offset > size() || bytes.size() > size() - offset)
            return std::unexpected(axk::make_error(axk::ErrorCode::out_of_bounds, axk::ErrorCategory::io,
                                                   "device read is outside target"));
        const auto sector = static_cast<std::uint64_t>(sector_size());
        while (!bytes.empty()) {
            const auto within = static_cast<std::size_t>(offset % sector);
            const auto count = std::min<std::size_t>(bytes.size(), 1024U * 1024U - within);
            const auto total = ((within + count + sector - 1U) / sector) * sector;
            std::vector<std::byte> buffer(static_cast<std::size_t>(total));
            ReadDiagnosticScope::add(
                device_->uses_elevation_helper() ? ReadMetric::helper_reads : ReadMetric::direct_reads, 1U);
            if (auto read = device_->read(offset / sector, buffer); !read) {
                invalidated_ = true;
                return std::unexpected(
                    axk::make_error(axk::ErrorCode::io_read_failed, axk::ErrorCategory::io, read.error().message()));
            }
            std::copy_n(buffer.begin() + static_cast<std::ptrdiff_t>(within), count, bytes.begin());
            bytes = bytes.subspan(count);
            offset += count;
        }
        return {};
    }
    Result<void> write_exact_at(std::uint64_t offset, std::span<const std::byte> bytes) override {
        const std::scoped_lock lock{mutex_};
        if (invalidated_ || !device_)
            return std::unexpected(Error{"device_disconnected", "device session is disconnected"});
        if (offset % sector_size() != 0U || bytes.size() % sector_size() != 0U)
            return std::unexpected(Error{"device_write_alignment", "device writes require complete physical sectors"});
        if (offset > size() || bytes.size() > size() - offset)
            return std::unexpected(Error{"device_write_range", "device write is outside its carrier"});
        const rawdisk::Range range{offset / sector_size(), (offset + bytes.size()) / sector_size()};
        if (std::ranges::any_of(protected_ranges_,
                                [&](const auto &protected_range) { return protected_range.overlaps(range); }))
            return std::unexpected(Error{"device_write_protected", "write overlaps SCSI2SD configuration sectors"});
        if (auto written = device_->write(offset / sector_size(), bytes); !written) {
            invalidated_ = true;
            return std::unexpected(native_error(written.error()));
        }
        return {};
    }
    Result<void> flush() override {
        const std::scoped_lock lock{mutex_};
        if (invalidated_ || !device_)
            return std::unexpected(Error{"device_disconnected", "device session is disconnected"});
        if (auto flushed = device_->flush(); !flushed)
            return std::unexpected(native_error(flushed.error()));
        return {};
    }

  private:
    Result<void> verify_locked() const {
        if (invalidated_ || !device_)
            return std::unexpected(Error{"device_disconnected", "device session is disconnected; select it again"});
        auto checked = [&] {
            const ReadDiagnosticTimer identity{ReadMetric::identity_time};
            return device_->verify_binding();
        }();
        if (!checked) {
            invalidated_ = true;
            return std::unexpected(native_error(checked.error()));
        }
        if (initialization_claim_) {
            auto safety = device_detail::native_write_safety(info_, device_.get(), authorization_.get());
            if (!safety || !safety->complete || !safety->non_dismounting_claim_supported || !safety->mounted.empty() ||
                safety->membership != *initialization_claim_) {
                invalidated_ = true;
                return std::unexpected(Error{"device_changed", "The non-dismounting format claim is no longer valid"});
            }
        }
        return verify_layout_locked();
    }
    Result<void> verify_layout_locked() const {
        for (const auto &[lba, expected] : layout_guards_) {
            const ReadDiagnosticTimer guard{ReadMetric::layout_time};
            ReadDiagnosticScope::add(ReadMetric::layout_reads, 1U);
            ReadDiagnosticScope::add(ReadMetric::layout_bytes, expected.size());
            ReadDiagnosticScope::add(
                device_->uses_elevation_helper() ? ReadMetric::helper_reads : ReadMetric::direct_reads, 1U);
            std::vector<std::byte> current(expected.size());
            if (!device_->read(lba, current) || current != expected) {
                invalidated_ = true;
                return std::unexpected(Error{"device_changed", "device layout changed; select it again"});
            }
        }
        return {};
    }
    rawdisk::DeviceInfo info_;
    std::shared_ptr<void> lease_;
    std::shared_ptr<rawdisk::AuthorizationSession> authorization_;
    mutable std::unique_ptr<rawdisk::BlockDevice> device_;
    std::vector<rawdisk::Range> protected_ranges_;
    std::map<std::uint64_t, std::vector<std::byte>> layout_guards_;
    mutable std::mutex mutex_;
    mutable bool invalidated_{};
    std::optional<std::string> initialization_claim_;
};

class NativeProvider final : public DeviceProvider {
  public:
    explicit NativeProvider(const std::filesystem::path &helper, std::uint64_t parent_window = 0U)
        : helper_(helper), parent_window_(parent_window) {}
    bool formatting_supported() const noexcept override {
#if defined(_WIN32)
        return false;
#else
        return true;
#endif
    }
    std::optional<std::string> formatting_unavailable_reason() const override {
#if defined(_WIN32)
        return "Windows formatting is unavailable: complete non-dismounting mount inspection and "
               "automatic-remount inhibition are not qualified.";
#else
        return std::nullopt;
#endif
    }
    std::optional<std::string> carrier_identity_for_candidate(std::string_view candidate_id) const override {
        const std::scoped_lock lock{mutex_};
        const auto found = candidates_.find(candidate_id);
        if (found == candidates_.end() || found->second.carrier_id.empty())
            return std::nullopt;
        return found->second.carrier_id;
    }
    Result<std::vector<DeviceCandidate>> list() override {
        auto devices = rawdisk::list_usb_devices();
        if (!devices)
            return std::unexpected(native_error(devices.error()));
        Result<std::vector<DeviceCandidate>> result;
        std::vector<rawdisk::DeviceInfo> snapshot;
        {
            // Keep mutex_ as a leaf lock: never hold it across OS/USB descriptor I/O.
            const std::scoped_lock lock{mutex_};
            result = device_detail::refresh_candidates(candidates_, *devices, [] { return secure_random_hex(16U); });
            if (!result)
                return result;
            snapshot.reserve(result->size());
            for (const auto &candidate : *result)
                snapshot.push_back(candidates_.at(candidate.id));
        }
        for (std::size_t idx = 0U; idx < result->size(); ++idx) {
            const auto &info = snapshot[idx];
            const auto presentation = rawdisk::describe_usb_device(info);
            (*result)[idx].identity =
                device_detail::identity_details(info, presentation ? *presentation : rawdisk::DevicePresentation{});
        }
        return result;
    }
    Result<ConnectedDevice> connect(std::string_view candidate_id, std::string_view layout,
                                    std::string_view xml) override {
        std::optional<rawdisk::scsi2sd::xml::Config> xml_config;
        if (layout == "scsi2sd-xml") {
            auto parsed = rawdisk::scsi2sd::xml::parse(xml);
            if (!parsed)
                return std::unexpected(Error{"device_layout_invalid", "invalid SCSI2SD XML"});
            xml_config = std::move(*parsed);
        } else if (layout != "raw" && layout != "scsi2sd-v6") {
            return std::unexpected(Error{"device_layout_invalid", "unsupported device layout"});
        }
        rawdisk::DeviceInfo info;
        std::shared_ptr<rawdisk::AuthorizationSession> authorization;
        {
            // Keep mutex_ strictly as a leaf lock so UAC/polkit prompts and USB I/O never block list().
            const std::scoped_lock lock{mutex_};
            const auto found = candidates_.find(std::string{candidate_id});
            if (found == candidates_.end())
                return std::unexpected(Error{"device_selection_stale", "refresh the device list and select again"});
            info = found->second;
            if (!authorization_) {
                rawdisk::ElevationOptions options{};
                options.helper_path = helper_;
                if (parent_window_ != 0U)
                    options.parent_window = reinterpret_cast<void *>(static_cast<std::uintptr_t>(parent_window_));
                auto created = rawdisk::create_authorization_session(options);
                if (!created)
                    return std::unexpected(native_error(created.error()));
                authorization_ = std::move(*created);
            }
            authorization = authorization_;
        }
        auto directory = rawdisk::carrier_lease_directory();
        if (!directory)
            return std::unexpected(native_error(directory.error()));
        auto lease = rawdisk::claim_carrier(*directory, info.carrier_id);
        if (!lease)
            return std::unexpected(native_error(lease.error()));
        auto opened = rawdisk::open_device(info, rawdisk::Access::ReadOnly, authorization);
        if (!opened)
            return std::unexpected(native_error(opened.error()));
        std::vector<DeviceTargetDescription> targets;
        std::vector<rawdisk::Range> protected_ranges;
        std::map<std::uint64_t, std::vector<std::byte>> layout_guards;
        if (layout == "raw") {
            if (info.sector_size == 512U) {
                for (const auto lba : {rawdisk::scsi2sd::v6::config_lba(info.size_bytes / 512U),
                                       rawdisk::scsi2sd::v6::misplaced_save_lba(info.size_bytes / 512U)}) {
                    if (!lba)
                        continue;
                    auto config = rawdisk::scsi2sd::v6::read_config(**opened, *lba);
                    if (!config)
                        return std::unexpected(native_error(config.error()));
                    if (rawdisk::scsi2sd::v6::decode(*config))
                        return std::unexpected(
                            Error{"device_layout_required", "select the stored SCSI2SD layout for this carrier"});
                }
            }
            targets.push_back(
                {"disk", info.model, 0U, info.size_bytes, info.sector_size, info.sector_size != 512U, {}});
        } else {
            rawdisk::VolumeSet volumes;
            std::vector<rawdisk::scsi2sd::Target> configured_targets;
            bool layout_confirmed{};
            if (layout == "scsi2sd-v6") {
                auto config = rawdisk::scsi2sd::v6::read_primary(**opened);
                if (!config) {
                    if (config.error() == rawdisk::Errc::layout_not_found)
                        return std::unexpected(Error{"device_layout_unavailable",
                                                     "No SCSI2SDv6 configuration found in the final two sectors."});
                    if (config.error() == rawdisk::Errc::layout_invalid ||
                        config.error() == rawdisk::Errc::invalid_argument)
                        return std::unexpected(
                            Error{"device_layout_invalid",
                                  "The SCSI2SDv6 configuration has invalid or unsupported target geometry."});
                    return std::unexpected(native_error(config.error()));
                }
                layout_confirmed = true;
                const auto bytes = rawdisk::scsi2sd::v6::encode(*config);
                layout_guards.emplace((*opened)->sector_count() - rawdisk::scsi2sd::v6::kConfigSectors,
                                      std::vector<std::byte>{bytes.begin(), bytes.end()});
                configured_targets.assign(config->targets.begin(), config->targets.end());
                volumes = rawdisk::scsi2sd::v6::to_volumes(*config, info.size_bytes / 512U);
            } else if (layout == "scsi2sd-xml") {
                if (info.sector_size != 512U)
                    return std::unexpected(Error{"device_layout_invalid", "invalid SCSI2SD XML or carrier geometry"});
                volumes = rawdisk::scsi2sd::xml::to_volumes(*xml_config, info.size_bytes / 512U);
                configured_targets = xml_config->targets;
                const auto lba = rawdisk::scsi2sd::v6::config_lba(info.size_bytes / 512U);
                if (lba) {
                    auto bytes = rawdisk::scsi2sd::v6::read_config(**opened, *lba);
                    if (!bytes)
                        return std::unexpected(native_error(bytes.error()));
                    auto stored = rawdisk::scsi2sd::v6::decode(*bytes);
                    layout_confirmed =
                        stored && rawdisk::scsi2sd::same_target_layout(stored->targets, xml_config->targets);
                    layout_guards.emplace(*lba, std::vector<std::byte>{bytes->begin(), bytes->end()});
                }
            } else {
                return std::unexpected(Error{"device_layout_invalid", "unsupported device layout"});
            }
            for (const auto &volume : volumes.volumes) {
                const auto bytes = volume.sector_count * volume.sector_size;
                if (!volume.usable || bytes == 0U)
                    continue;
                DeviceTargetDescription target{volume.id,
                                               volume.label,
                                               volume.range.begin * volumes.parent_sector_size,
                                               bytes,
                                               volume.sector_size,
                                               !layout_confirmed || volume.sector_size != 512U ||
                                                   !rawdisk::check_writable(volumes, volume.id),
                                               {}};
                const auto configured = std::ranges::find_if(configured_targets, [&](const auto &value) {
                    return value.enabled && std::to_string(value.scsi_id) == volume.id;
                });
                if (configured != configured_targets.end() && configured->device_type <= 5U)
                    target.scsi = DeviceScsiTarget{configured->scsi_id, configured->device_type, configured->vendor,
                                                   configured->product, configured->revision,    configured->serial};
                if (!layout_confirmed)
                    target.notices.push_back(
                        "Read-only: layout is not confirmed by the card's primary V6 configuration.");
                for (const auto &notice : volumes.notices)
                    target.notices.push_back(notice.text);
                for (const auto &notice : volume.notices)
                    target.notices.push_back(notice.text);
                targets.push_back(std::move(target));
            }
            protected_ranges = volumes.protected_ranges;
            for (const auto &range : protected_ranges) {
                // Bind the exact bytes used for parsing, not a later configuration snapshot.
                if (layout_guards.contains(range.begin))
                    continue;
                const auto size = (range.end - range.begin) * info.sector_size;
                if (size > 1024U * 1024U)
                    return std::unexpected(Error{"device_layout_invalid", "layout guard range is too large"});
                std::vector<std::byte> bytes(static_cast<std::size_t>(size));
                if (auto read = (*opened)->read(range.begin, bytes); !read)
                    return std::unexpected(native_error(read.error()));
                layout_guards.emplace(range.begin, std::move(bytes));
            }
        }
        if (targets.empty())
            return std::unexpected(Error{"device_targets_unavailable", "no structurally eligible device targets"});
        const auto presentation = rawdisk::describe_usb_device(info);
        return ConnectedDevice{
            std::make_shared<NativeTransport>(info, std::move(*lease), std::move(authorization), std::move(*opened),
                                              std::move(protected_ranges), std::move(layout_guards)),
            {std::string{candidate_id}, info.model, info.serial, info.size_bytes, info.sector_size,
             device_detail::identity_details(info, presentation ? *presentation : rawdisk::DevicePresentation{}),
             info.removable, device_detail::to_host_volumes(info.host_volumes)},
            std::move(targets)};
    }

  private:
    std::filesystem::path helper_;
    std::uint64_t parent_window_{};
    std::shared_ptr<rawdisk::AuthorizationSession> authorization_;
    std::map<std::string, rawdisk::DeviceInfo, std::less<>> candidates_;
    mutable std::mutex mutex_;
};
#else
class NativeProvider final : public DeviceProvider {
  public:
    bool available() const noexcept override { return false; }
    bool formatting_supported() const noexcept override { return false; }
    std::optional<std::string> formatting_unavailable_reason() const override {
        return "this build does not include device access";
    }
    Result<std::vector<DeviceCandidate>> list() override {
        return std::unexpected(Error{"devices_unavailable", "this build does not include device access"});
    }
    Result<ConnectedDevice> connect(std::string_view, std::string_view, std::string_view) override {
        return std::unexpected(Error{"devices_unavailable", "this build does not include device access"});
    }
};
#endif
} // namespace

std::shared_ptr<DeviceProvider> native_device_provider(const std::filesystem::path &helper,
                                                       std::uint64_t parent_window) {
#if defined(AXK_BUILD_DEVICES)
    return std::make_shared<NativeProvider>(helper, parent_window);
#else
    static_cast<void>(helper);
    static_cast<void>(parent_window);
    return std::make_shared<NativeProvider>();
#endif
}

bool native_device_writes_qualified() noexcept {
#if defined(AXK_BUILD_DEVICES) &&                                                                                      \
    ((defined(__APPLE__) && (defined(__x86_64__) || defined(__aarch64__))) ||                                          \
     ((defined(__linux__) || defined(_WIN32)) && (defined(__x86_64__) || defined(_M_X64))))
    return true;
#else
    return false;
#endif
}
} // namespace axk::app
