#include "device_image_transfer_internal.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <openssl/evp.h>

#include "axklib/sfs.hpp"
#include "axklib/utf8.hpp"
#include "axklib/writer.hpp"
#include "device_sfs_validation.hpp"

namespace axk::app::transfer_detail {
namespace {

constexpr std::size_t edge_fingerprint_window = 64U * 1024U;

Result<std::string> compute_edge_sha256(const RandomAccessReader &reader, const CancellationToken &cancellation) {
    StreamingSha256 hasher;
    if (auto init = hasher.init(); !init)
        return std::unexpected(init.error());
    const auto total = reader.size();
    const auto head_len = static_cast<std::size_t>(std::min<std::uint64_t>(total, edge_fingerprint_window));
    if (head_len > 0U) {
        if (cancellation.is_cancelled())
            return std::unexpected(Error{"operation_cancelled", "Source image inspection cancelled"});
        std::vector<std::byte> buf(head_len);
        if (auto read = reader.read_exact_at(0U, buf); !read)
            return std::unexpected(Error{"io_failed", read.error().message});
        if (auto up = hasher.update(buf); !up)
            return std::unexpected(up.error());
    }
    if (total > edge_fingerprint_window) {
        if (cancellation.is_cancelled())
            return std::unexpected(Error{"operation_cancelled", "Source image inspection cancelled"});
        const auto tail_len =
            static_cast<std::size_t>(std::min<std::uint64_t>(total - head_len, edge_fingerprint_window));
        std::vector<std::byte> buf(tail_len);
        if (auto read = reader.read_exact_at(total - tail_len, buf); !read)
            return std::unexpected(Error{"io_failed", read.error().message});
        if (auto up = hasher.update(buf); !up)
            return std::unexpected(up.error());
    }
    return hasher.finish();
}

Result<std::int64_t> local_file_mtime_ns(const std::filesystem::path &path) {
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (ec)
        return std::unexpected(Error{"entry_not_found", "Selected local image file is unavailable"});
    return std::chrono::duration_cast<std::chrono::nanoseconds>(mtime.time_since_epoch()).count();
}

} // namespace

struct StreamingSha256::Impl {
    EVP_MD_CTX *ctx{};
    ~Impl() {
        if (ctx)
            EVP_MD_CTX_free(ctx);
    }
};

StreamingSha256::StreamingSha256() : impl_(std::make_unique<Impl>()) {}
StreamingSha256::~StreamingSha256() = default;

Result<void> StreamingSha256::init() {
    if (impl_->ctx) {
        EVP_MD_CTX_free(impl_->ctx);
        impl_->ctx = nullptr;
    }
    impl_->ctx = EVP_MD_CTX_new();
    if (!impl_->ctx || EVP_DigestInit_ex(impl_->ctx, EVP_sha256(), nullptr) != 1)
        return std::unexpected(Error{"hash_failed", "Could not initialize SHA-256"});
    return {};
}

Result<void> StreamingSha256::update(std::span<const std::byte> bytes) {
    if (!impl_->ctx)
        return std::unexpected(Error{"hash_failed", "SHA-256 context is not initialized"});
    if (!bytes.empty() && EVP_DigestUpdate(impl_->ctx, bytes.data(), bytes.size()) != 1)
        return std::unexpected(Error{"hash_failed", "Could not update SHA-256"});
    return {};
}

Result<std::string> StreamingSha256::finish() {
    if (!impl_->ctx)
        return std::unexpected(Error{"hash_failed", "SHA-256 context is not initialized"});
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest_bytes{};
    unsigned int size{};
    if (EVP_DigestFinal_ex(impl_->ctx, digest_bytes.data(), &size) != 1 || size != 32U)
        return std::unexpected(Error{"hash_failed", "Could not finalize SHA-256"});
    constexpr std::string_view alphabet = "0123456789abcdef";
    std::string hex;
    hex.reserve(64U);
    for (std::size_t i = 0U; i < size; ++i) {
        hex.push_back(alphabet[digest_bytes[i] >> 4U]);
        hex.push_back(alphabet[digest_bytes[i] & 0x0fU]);
    }
    return hex;
}

TransferProgressThrottle::TransferProgressThrottle(ProgressSink *sink, std::chrono::milliseconds interval)
    : sink_(sink), interval_(interval) {}

void TransferProgressThrottle::report(ProgressPhase phase, std::uint64_t completed, std::uint64_t total,
                                      std::string_view label, bool force) {
    if (!sink_)
        return;
    const auto now = Clock::now();
    std::uint64_t percent = 0U;
    if (total > 0U) {
        if (completed >= total) {
            percent = 100U;
        } else if (completed <= std::numeric_limits<std::uint64_t>::max() / 100U) {
            percent = (completed * 100U) / total;
        } else {
            percent = std::min<std::uint64_t>(100U, completed / std::max<std::uint64_t>(1U, total / 100U));
        }
    }
    const bool phase_changed = !has_emitted_ || phase != last_phase_;
    const bool interval_elapsed = !has_emitted_ || (now - last_emit_) >= interval_;
    const bool percent_step =
        !has_emitted_ || (percent >= last_percent_ + 2U) || (percent == 100U && last_percent_ != 100U);
    if (!force && !phase_changed && !interval_elapsed && !percent_step)
        return;
    has_emitted_ = true;
    last_emit_ = now;
    last_percent_ = percent;
    last_phase_ = phase;
    sink_->report(Progress{phase, completed, total, std::string{label}, {}});
}

Result<ImageLocationSpec> parse_image_location(const Json &object, bool allow_local_host_paths,
                                               std::string_view owner_id, bool must_exist_file) {
    try {
        const auto kind = object.at("kind").get<std::string>();
        if (kind == "WORKSPACE_FILE") {
            const auto &file = object.at("file");
            const FileRef ref{file.at("rootId").get<std::string>(), file.at("relativePath").get<std::string>()};
            if (ref.root_id.empty() || ref.relative_path.empty())
                return std::unexpected(
                    Error{"invalid_request", "Workspace file reference requires rootId and relativePath"});
            return ImageLocationSpec{ImageLocationKind::workspace_file, ref, {}, ref.relative_path};
        }
        if (kind == "LOCAL_HOST_PATH") {
            if (!allow_local_host_paths || owner_id != "loopback") {
                return std::unexpected(
                    Error{"device_local_path_restricted",
                          "Local host path device imaging is restricted to local loopback desktop sessions."});
            }
            const auto raw = object.at("path").get<std::string>();
            if (raw.empty() || raw.find('\0') != std::string::npos)
                return std::unexpected(Error{"invalid_request", "Local host path must be a non-empty UTF-8 path"});
            auto parsed = axk::text::path_from_utf8(raw);
            if (!parsed || !parsed->is_absolute() || parsed->filename().empty())
                return std::unexpected(Error{"invalid_request", "Local host path must be an absolute file path"});
            std::error_code ec;
            if (must_exist_file) {
                const auto st = std::filesystem::status(*parsed, ec);
                if (ec || !std::filesystem::is_regular_file(st))
                    return std::unexpected(Error{"entry_not_found", "Selected local image file does not exist"});
                const auto canonical = std::filesystem::canonical(*parsed, ec);
                if (ec)
                    return std::unexpected(Error{"entry_not_found", "Selected local image file could not be resolved"});
                return ImageLocationSpec{
                    ImageLocationKind::local_host_path, {}, canonical, axk::text::path_to_utf8(canonical)};
            }
            const auto parent = parsed->parent_path();
            const auto parent_st = std::filesystem::status(parent, ec);
            if (ec || !std::filesystem::is_directory(parent_st))
                return std::unexpected(Error{"entry_not_found", "Destination directory does not exist"});
            const auto canonical_parent = std::filesystem::canonical(parent, ec);
            if (ec)
                return std::unexpected(Error{"entry_not_found", "Destination directory could not be resolved"});
            const auto target_path = canonical_parent / parsed->filename();
            const auto existing_st = std::filesystem::symlink_status(target_path, ec);
            if (!ec) {
                if (std::filesystem::is_symlink(existing_st))
                    return std::unexpected(Error{"invalid_request", "Destination path must not be a symbolic link"});
                if (std::filesystem::is_directory(existing_st))
                    return std::unexpected(Error{"invalid_request", "Destination path refers to a directory"});
                if (std::filesystem::exists(existing_st) && !std::filesystem::is_regular_file(existing_st))
                    return std::unexpected(Error{"invalid_request", "Destination path refers to a non-regular file"});
            }
            return ImageLocationSpec{
                ImageLocationKind::local_host_path, {}, target_path, axk::text::path_to_utf8(target_path)};
        }
        return std::unexpected(Error{"invalid_request", "Unsupported image location kind"});
    } catch (const Json::exception &) {
        return std::unexpected(Error{"invalid_request", "Image location payload is malformed"});
    }
}

Result<OpenedImageSource> open_image_source(const ImageLocationSpec &location, const Sandbox *sandbox,
                                            const CancellationToken &cancellation) {
    if (location.kind == ImageLocationKind::workspace_file) {
        if (!sandbox)
            return std::unexpected(Error{"sandbox_unavailable", "Workspace storage is unavailable"});
        auto opened = sandbox->open_file(location.workspace_file);
        if (!opened)
            return std::unexpected(opened.error());
        auto edge = compute_edge_sha256(*opened->reader, cancellation);
        if (!edge)
            return std::unexpected(edge.error());
        SourceFingerprint fp{opened->size, opened->revision, 0, std::move(*edge)};
        return OpenedImageSource{location, opened->reader, opened->verify_unchanged, std::move(fp)};
    }
    auto reader = FileReader::open(location.local_path);
    if (!reader)
        return std::unexpected(Error{"entry_not_found", reader.error().message});
    auto mtime = local_file_mtime_ns(location.local_path);
    if (!mtime)
        return std::unexpected(mtime.error());
    auto edge = compute_edge_sha256(**reader, cancellation);
    if (!edge)
        return std::unexpected(edge.error());
    const auto path = location.local_path;
    const auto expected_size = (*reader)->size();
    const auto expected_mtime = *mtime;
    SourceFingerprint fp{expected_size, {}, expected_mtime, std::move(*edge)};
    auto verify = [path, expected_size, expected_mtime]() -> Result<void> {
        std::error_code ec;
        const auto st = std::filesystem::status(path, ec);
        if (ec || !std::filesystem::is_regular_file(st))
            return std::unexpected(Error{"source_changed", "Source image file is no longer accessible"});
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size != expected_size)
            return std::unexpected(Error{"source_changed", "Source image file size changed after review"});
        auto current_mtime = local_file_mtime_ns(path);
        if (!current_mtime || *current_mtime != expected_mtime)
            return std::unexpected(Error{"source_changed", "Source image file was modified after review"});
        return {};
    };
    return OpenedImageSource{location, *reader, std::move(verify), std::move(fp)};
}

Result<void> verify_source_unchanged(const OpenedImageSource &opened, const SourceFingerprint &expected,
                                     const CancellationToken &cancellation) {
    if (opened.fingerprint.size_bytes != expected.size_bytes ||
        opened.fingerprint.workspace_revision != expected.workspace_revision ||
        opened.fingerprint.local_mtime_ns != expected.local_mtime_ns ||
        opened.fingerprint.edge_sha256 != expected.edge_sha256) {
        return std::unexpected(Error{"source_changed", "Source image changed after review; inspect again"});
    }
    if (opened.verify_unchanged) {
        if (auto ok = opened.verify_unchanged(); !ok)
            return std::unexpected(Error{"source_changed", ok.error().message});
    }
    if (opened.reader) {
        auto live_edge = compute_edge_sha256(*opened.reader, cancellation);
        if (!live_edge)
            return std::unexpected(live_edge.error());
        if (*live_edge != expected.edge_sha256)
            return std::unexpected(
                Error{"source_changed", "Source image contents changed after review; inspect again"});
    }
    return {};
}

Result<Json> classify_source_image(const std::shared_ptr<const RandomAccessReader> &reader,
                                   std::string_view display_name, std::uint32_t target_sector_size,
                                   const CancellationToken &cancellation) {
    const auto size = reader->size();
    const bool aligned = target_sector_size > 0U && size > 0U && (size % target_sector_size) == 0U;
    const auto sector_count = target_sector_size > 0U ? size / target_sector_size : 0U;
    std::string format_kind = "RAW_NON_SFS";
    std::string summary = "Raw binary image (no Yamaha SFS header detected)";
    std::optional<std::string> warning;
    std::optional<std::uint32_t> partition_count;
    std::optional<std::uint32_t> volume_count;

    if (size >= 1024U) {
        std::array<std::byte, 16U> head{};
        if (auto read = reader->read_exact_at(0U, head); !read)
            return std::unexpected(Error{"io_failed", read.error().message});
        if (std::memcmp(head.data(), "YAMAHA_dev3", 11U) == 0) {
            OpenOptions options{};
            options.cancellation = cancellation;
            auto opened = open_image(reader, std::filesystem::path{}, options);
            if (!opened && opened.error().code == ErrorCode::operation_cancelled)
                return std::unexpected(Error{"operation_cancelled", opened.error().message});
            if (opened && valid_sfs_envelope(*opened, size)) {
                format_kind = "VALIDATED_SFS";
                std::uint32_t total_volumes = 0U;
                for (const auto &partition : opened->partitions()) {
                    std::unordered_map<std::uint32_t, const IndexRecord *> dirs;
                    for (const auto &rec : partition.records)
                        if (rec.directory_id)
                            dirs.emplace(rec.directory_id->value, &rec);
                    if (const auto root = locate_partition_root_record(partition)) {
                        const auto found = std::ranges::find(partition.records, *root, &IndexRecord::sfs_id);
                        if (found != partition.records.end() && found->directory_id) {
                            for (const auto &entry : found->directory_entries) {
                                if (entry.state != DirectoryEntryState::live || !entry.target_link_id ||
                                    entry.name == "." || entry.name == ".." ||
                                    is_partition_support_root_entry(entry.name))
                                    continue;
                                const auto d = dirs.find(entry.target_link_id->value);
                                if (d != dirs.end() && d->second->parent_directory_id &&
                                    d->second->parent_directory_id->value == found->directory_id->value)
                                    ++total_volumes;
                            }
                        }
                    }
                }
                partition_count = static_cast<std::uint32_t>(opened->partitions().size());
                volume_count = total_volumes;
                summary = std::format("Validated Yamaha SFS · {} {} · {} {}", *partition_count,
                                      *partition_count == 1U ? "partition" : "partitions", *volume_count,
                                      *volume_count == 1U ? "volume" : "volumes");
            } else {
                format_kind = "INCONSISTENT_SFS";
                summary = "Yamaha SFS header detected (metadata inconsistent or incomplete)";
                warning = "Source file has a Yamaha SFS header, but strict SFS envelope validation did not pass. Raw "
                          "bytes will still be written verbatim if you proceed.";
            }
        } else {
            warning = "Source file does not contain a Yamaha SFS header. Raw bytes will be written verbatim.";
        }
    } else {
        warning = "Source file is smaller than 1 KiB. Raw bytes will be written verbatim.";
    }

    Json result{{"displayName", display_name}, {"sizeBytes", size},         {"sectorCount", sector_count},
                {"sectorAligned", aligned},    {"formatKind", format_kind}, {"summary", summary}};
    if (partition_count)
        result["partitionCount"] = *partition_count;
    if (volume_count)
        result["volumeCount"] = *volume_count;
    if (warning)
        result["warning"] = *warning;
    return result;
}

Result<Guards> read_write_boundary_guards(const Connection &connection, const DeviceTargetDescription &target,
                                          std::uint64_t write_bytes, Guards guards,
                                          const CancellationToken &cancellation) {
    const auto read_range = [&](std::uint64_t rel_offset, std::uint64_t byte_len) -> Result<void> {
        if (rel_offset >= target.size_bytes || byte_len == 0U)
            return {};
        const auto clamped = std::min<std::uint64_t>(byte_len, target.size_bytes - rel_offset);
        const auto aligned = (clamped / 512U) * 512U;
        if (aligned == 0U)
            return {};
        if (cancellation.is_cancelled())
            return std::unexpected(Error{"operation_cancelled", "Write review cancelled"});
        std::vector<std::byte> bytes(static_cast<std::size_t>(aligned));
        const auto abs_offset = target.offset + rel_offset;
        if (auto read = connection.device.transport->read_exact_at(abs_offset, bytes); !read)
            return std::unexpected(Error{"device_read_failed", read.error().message});
        for (std::size_t i = 0U; i < bytes.size(); i += 512U) {
            auto hashed = digest(std::span{bytes}.subspan(i, 512U));
            if (!hashed)
                return std::unexpected(hashed.error());
            const auto &hash = *hashed;
            const auto sector_off = abs_offset + i;
            const auto found = guards.find(sector_off);
            if (found != guards.end() && found->second != hash)
                return std::unexpected(Error{"device_changed", "Device contents changed during write review"});
            if (guards.size() >= maximum_guard_sectors && found == guards.end())
                return std::unexpected(Error{"device_guard_capacity", "Write review guard budget is exhausted"});
            guards[sector_off] = hash;
        }
        return {};
    };
    // Guard leading 16 sectors and trailing 4 sectors of the write range plus final 2 sectors of target.
    if (auto r = read_range(0U, std::min<std::uint64_t>(write_bytes, 16U * 512U)); !r)
        return std::unexpected(r.error());
    if (write_bytes > 16U * 512U) {
        const auto tail_len = std::min<std::uint64_t>(write_bytes - 16U * 512U, 4U * 512U);
        if (auto r = read_range(write_bytes - tail_len, tail_len); !r)
            return std::unexpected(r.error());
    }
    if (target.size_bytes >= 2U * 512U) {
        if (auto r = read_range(target.size_bytes - 2U * 512U, 2U * 512U); !r)
            return std::unexpected(r.error());
    }
    return guards;
}

} // namespace axk::app::transfer_detail
