#include "device_content_inspection.hpp"
#include "device_sessions_internal.hpp"
#include "device_sfs_validation.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string_view>

#include "axklib/bytes.hpp"
#include "axklib/sfs.hpp"
#include "axklib/writer.hpp"

namespace axk::app::device_detail {
namespace {
bool has_sfs_magic(std::span<const std::byte> bytes) {
    constexpr std::string_view magic{"YAMAHA_dev3"};
    return bytes.size() >= magic.size() && std::memcmp(bytes.data(), magic.data(), magic.size()) == 0;
}

std::optional<std::uint64_t> declared_prefix(std::span<const std::byte> bytes, std::uint64_t physical_size) {
    if (!has_sfs_magic(bytes))
        return {};
    const ByteReader reader{bytes};
    const auto size = static_cast<std::uint64_t>(*reader.be32(0xa0U)) * 512U;
    if (size < physical_size)
        return size;
    return {};
}
} // namespace

Result<std::shared_ptr<Source>> prepare_source(const std::shared_ptr<Connection> &connection,
                                               const DeviceTargetDescription &target,
                                               const CancellationToken &cancellation, bool allow_target_mutation) {
    if (const auto active = cancellation.check(); !active)
        return std::unexpected(Error{"operation_cancelled", active.error().message});
    auto full = std::make_shared<Source>(connection, target);
    if (target.size_bytes <= maximum_hds_size)
        return full;
    std::array<std::byte, 1024U> headers{};
    if (auto read = full->read_exact_at(0U, headers); !read)
        return std::unexpected(Error{"device_read_failed", read.error().message});
    const auto primary = std::span{headers}.first(512U);
    const auto backup = std::span{headers}.last(512U);
    const bool saw_sfs_magic = has_sfs_magic(primary) || has_sfs_magic(backup);
    const auto first = declared_prefix(primary, target.size_bytes);
    const auto second = declared_prefix(backup, target.size_bytes);
    if (first || second) {
        if (first && first == second && *first >= minimum_hds_size && *first <= maximum_hds_size &&
            std::equal(primary.begin(), primary.end(), backup.begin())) {
            auto bounded = std::make_shared<Source>(connection, target, *first);
            OpenOptions options{};
            options.cancellation = cancellation;
            const auto opened = open_image(bounded, std::filesystem::path{}, options);
            if (!opened && opened.error().code == ErrorCode::operation_cancelled)
                return std::unexpected(Error{"operation_cancelled", opened.error().message});
            if (connection->invalidated)
                return std::unexpected(Error{"device_read_failed", "Device changed while validating SFS prefix"});
            if (!opened && opened.error().category == ErrorCategory::io)
                return std::unexpected(Error{"device_read_failed", opened.error().message});
            if (opened && valid_sfs_envelope(*opened, *first))
                return bounded;
        }
        if (allow_target_mutation) {
            constexpr std::string_view damaged_notice{
                "Read-only: the smaller SFS declaration is damaged or inconsistent."};
            for (auto &selected : connection->device.targets) {
                if (selected.id == target.id) {
                    selected.read_only = true;
                    if (std::ranges::find(selected.notices, damaged_notice) == selected.notices.end())
                        selected.notices.emplace_back(damaged_notice);
                }
            }
        }
    }
    if (target.size_bytes > maximum_sampler_device_bytes) {
        const double gb = static_cast<double>(target.size_bytes) / 1'000'000'000.0;
        if (saw_sfs_magic) {
            return std::unexpected(
                Error{"device_sfs_damaged",
                      std::format("Cannot open this {:.1f} GB device: found a Yamaha SFS header, but its >8 GiB "
                                  "declaration or allocation metadata is damaged or inconsistent.",
                                  gb)});
        }
        if (const auto fs = detect_non_sampler_filesystem(*full)) {
            return std::unexpected(
                Error{"device_unsupported_filesystem",
                      std::format("Cannot open this {:.1f} GB device: detected {} filesystem (not a supported Yamaha "
                                  "sampler disk) and no validated SFS extent up to 8 GiB.",
                                  gb, *fs)});
        }
        return std::unexpected(
            Error{"device_prefix_invalid",
                  std::format("Cannot open this {:.1f} GB device: no Yamaha SFS filesystem was found (devices larger "
                              "than 8 GiB require a validated SFS extent up to 8 GiB).",
                              gb)});
    }
    return full;
}
} // namespace axk::app::device_detail
