#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <gtest/gtest.h>

#include "axklib/application/download_archives.hpp"
#include "axklib/io.hpp"
#include "private_storage.hpp"

namespace {

std::filesystem::path unique_temp_path(std::string_view prefix) {
    static std::atomic<std::uint64_t> counter{0U};
    std::random_device random;
    return std::filesystem::temp_directory_path() /
           (std::string{prefix} + "-" + std::to_string(random()) + "-" + std::to_string(random()) + "-" +
            std::to_string(counter.fetch_add(1U, std::memory_order_relaxed)));
}

class DownloadArchiveStoreTest : public testing::Test {
  protected:
    void SetUp() override {
        root_ = unique_temp_path("axklib-download-archives");
        std::filesystem::create_directories(root_ / "exports/nested");
        std::ofstream{root_ / "exports/alpha.txt", std::ios::binary} << "alpha";
        std::ofstream{root_ / "exports/nested/beta.bin", std::ios::binary} << "beta";
        auto sandbox = axk::app::Sandbox::create({{"workspace", "Workspace", root_, true}});
        ASSERT_TRUE(sandbox) << sandbox.error().message;
        sandbox_ = std::make_unique<axk::app::Sandbox>(std::move(*sandbox));
    }

    void TearDown() override { std::filesystem::remove_all(root_); }

    std::filesystem::path root_;
    std::unique_ptr<axk::app::Sandbox> sandbox_;
};

TEST_F(DownloadArchiveStoreTest, CreatesOwnerBoundDeterministicTarAndRemovesItExplicitly) {
    axk::app::DownloadArchiveStore store{root_ / "archives", 1024U * 1024U, 1024U * 1024U, 16U,
                                         std::chrono::seconds{30}};
    const auto created = store.create("owner-a", *sandbox_, {"workspace", "exports"});
    ASSERT_TRUE(created) << created.error().message;
    EXPECT_EQ(created->filename, "exports.tar");
    EXPECT_EQ(created->entry_count, 3U);
    EXPECT_EQ(created->size_bytes, 3584U);

    const auto denied = store.open(created->reference, "owner-b");
    ASSERT_FALSE(denied);
    EXPECT_EQ(denied.error().code, "download_archive_not_found");

    std::vector<char> bytes;
    {
        const auto content = store.open(created->reference, "owner-a");
        ASSERT_TRUE(content) << content.error().message;
        bytes.resize(static_cast<std::size_t>(content->reader->size()));
        ASSERT_TRUE(content->reader->read_exact_at(0U, std::as_writable_bytes(std::span{bytes})));
    }
    ASSERT_EQ(bytes.size(), created->size_bytes);
#if !defined(_WIN32)
    const auto archive_path = root_ / "archives" / (created->reference.archive_id + ".tar");
    EXPECT_EQ(std::filesystem::status(root_ / "archives").permissions() & std::filesystem::perms::all,
              std::filesystem::perms::owner_all);
    EXPECT_EQ(std::filesystem::status(archive_path).permissions() & std::filesystem::perms::all,
              std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
#endif
    EXPECT_EQ(std::string(bytes.data(), 9U), "alpha.txt");
    EXPECT_EQ(std::string(bytes.data() + 512, 5U), "alpha");
    EXPECT_EQ(std::string(bytes.data() + 1024, 6U), "nested");
    EXPECT_EQ(bytes[1024U + 156U], '5');
    EXPECT_EQ(std::string(bytes.data() + 1536, 15U), "nested/beta.bin");
    EXPECT_EQ(std::string(bytes.data() + 2048, 4U), "beta");

    ASSERT_TRUE(store.remove(created->reference, "owner-a"));
    EXPECT_FALSE(store.inspect(created->reference, "owner-a"));
}

TEST_F(DownloadArchiveStoreTest, CancellationDoesNotPublishOrReserveAnArchive) {
    axk::app::DownloadArchiveStore store{root_ / "cancelled", 4096U, 4096U, 16U, std::chrono::seconds{30}};
    axk::CancellationSource cancellation;
    cancellation.cancel();

    const auto cancelled = store.create("owner", *sandbox_, {"workspace", "exports"}, cancellation.token());
    ASSERT_FALSE(cancelled);
    EXPECT_EQ(cancelled.error().code, "operation_cancelled");
    EXPECT_TRUE(std::filesystem::is_empty(root_ / "cancelled"));

    const auto created = store.create("owner", *sandbox_, {"workspace", "exports"});
    ASSERT_TRUE(created) << created.error().message;
}

TEST_F(DownloadArchiveStoreTest, RemovesOrdinaryPrivateCacheDebrisAndExportsAfterRestart) {
    const auto staging = root_ / "restart-cache";
    {
        axk::app::DownloadArchiveStore initialized{staging, 8192U, 8192U, 16U, std::chrono::seconds{30}};
        ASSERT_TRUE(initialized.storage_ready());
    }
    for (const auto name : std::array<std::string_view, 3U>{"owner.lock", "unused.receipt", "unrecognized-cache-file"})
        std::ofstream{staging / std::filesystem::path{name}} << "obsolete disposable cache data";

    for (std::size_t restart = 0U; restart < 2U; ++restart) {
        axk::app::DownloadArchiveStore store{staging, 8192U, 8192U, 16U, std::chrono::seconds{30}};
        ASSERT_TRUE(store.storage_ready());
        EXPECT_TRUE(std::filesystem::is_empty(staging));
        const auto created = store.create("owner", *sandbox_, {"workspace", "exports"});
        ASSERT_TRUE(created) << created.error().message;
        EXPECT_EQ(created->entry_count, 3U);
        EXPECT_TRUE(store.open(created->reference, "owner"));
    }
    EXPECT_TRUE(std::filesystem::exists(root_ / "exports/alpha.txt"));
}

TEST_F(DownloadArchiveStoreTest, ArchivesOnlyPrivateServerOwnedDirectoriesWithAnExplicitFilename) {
    const auto owned = root_ / "owned-export";
    std::filesystem::create_directory(owned);
    std::filesystem::permissions(owned, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace);
    std::ofstream{owned / "instrument.sfz"} << "<region>\n";
    axk::app::DownloadArchiveStore store{root_ / "owned-archives", 1024U * 1024U, 1024U * 1024U, 16U,
                                         std::chrono::seconds{30}};

    const auto created = store.create_owned_directory("owner", owned, "Instrument.tar");
    ASSERT_TRUE(created) << created.error().message;
    EXPECT_EQ(created->filename, "Instrument.tar");
    EXPECT_EQ(created->media_type, "application/x-tar");
    EXPECT_EQ(created->entry_count, 1U);

    EXPECT_FALSE(store.create_owned_directory("owner", owned, "../escape.tar"));
#if !defined(_WIN32)
    std::filesystem::permissions(owned, std::filesystem::perms::owner_all | std::filesystem::perms::group_read,
                                 std::filesystem::perm_options::replace);
    const auto public_source = store.create_owned_directory("owner", owned, "Public.tar");
    ASSERT_FALSE(public_source);
    EXPECT_EQ(public_source.error().code, "invalid_archive_request");
#endif
}

TEST_F(DownloadArchiveStoreTest, RetainsOwnerBoundNonArchiveDownloads) {
    axk::app::DownloadArchiveStore store{root_ / "retained", 1024U, 1024U, 4U, std::chrono::seconds{30}};
    const std::array payload{std::byte{0x41}, std::byte{0x58}, std::byte{0x4b}};
    const auto created = store.retain("owner-a", "Volume.axkvol", "application/octet-stream", payload);
    ASSERT_TRUE(created) << created.error().message;
    EXPECT_EQ(created->filename, "Volume.axkvol");
    EXPECT_EQ(created->media_type, "application/octet-stream");
    EXPECT_EQ(created->size_bytes, payload.size());
    EXPECT_EQ(created->entry_count, 0U);

    const auto denied = store.open(created->reference, "owner-b");
    ASSERT_FALSE(denied);
    EXPECT_EQ(denied.error().code, "download_archive_not_found");
    const auto content = store.open(created->reference, "owner-a");
    ASSERT_TRUE(content) << content.error().message;
    std::array<std::byte, 3U> read{};
    ASSERT_TRUE(content->reader->read_exact_at(0U, read));
    EXPECT_EQ(read, payload);
    EXPECT_EQ(content->path.extension(), ".download");
}

TEST_F(DownloadArchiveStoreTest, StreamsOwnerPrivateGeneratedFilesIntoRetainedDownloads) {
    const auto owned = root_ / "owned-file";
    std::filesystem::create_directory(owned);
    std::filesystem::permissions(owned, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace);
    std::vector<std::byte> expected(2U * 1024U * 1024U + 37U);
    for (std::size_t index{}; index < expected.size(); ++index)
        expected[index] = static_cast<std::byte>(index % 251U);
    {
        std::ofstream output{owned / "disk.iso", std::ios::binary};
        output.write(reinterpret_cast<const char *>(expected.data()), static_cast<std::streamsize>(expected.size()));
    }
    axk::app::DownloadArchiveStore store{root_ / "owned-file-downloads", 4U * 1024U * 1024U, 4U * 1024U * 1024U, 4U,
                                         std::chrono::seconds{30}};

    const auto created =
        store.retain_owned_file("owner", owned / "disk.iso", "Sampler.iso", "application/x-iso9660-image");
    ASSERT_TRUE(created) << created.error().message;
    EXPECT_EQ(created->filename, "Sampler.iso");
    EXPECT_EQ(created->size_bytes, expected.size());
    const auto content = store.open(created->reference, "owner");
    ASSERT_TRUE(content) << content.error().message;
    std::vector<std::byte> actual(expected.size());
    ASSERT_TRUE(content->reader->read_exact_at(0U, actual));
    EXPECT_EQ(actual, expected);

#if !defined(_WIN32)
    std::filesystem::permissions(owned, std::filesystem::perms::owner_all | std::filesystem::perms::group_read,
                                 std::filesystem::perm_options::replace);
    const auto public_source =
        store.retain_owned_file("owner", owned / "disk.iso", "Public.iso", "application/x-iso9660-image");
    ASSERT_FALSE(public_source);
    EXPECT_EQ(public_source.error().code, "invalid_archive_request");
#endif
}

TEST_F(DownloadArchiveStoreTest, EnforcesEntryByteAndRetentionLimitsWithoutLeavingStagingFiles) {
    auto now = std::chrono::steady_clock::now();
    axk::app::DownloadArchiveStore limited{root_ / "limited",  2048U, 2048U, 1U, std::chrono::seconds{5},
                                           [&] { return now; }};
    const auto too_many = limited.create("owner", *sandbox_, {"workspace", "exports"});
    ASSERT_FALSE(too_many);
    EXPECT_EQ(too_many.error().code, "download_archive_too_large");
    EXPECT_FALSE(too_many.error().retryable);

    axk::app::DownloadArchiveStore expiring{root_ / "expiring", 4096U, 4096U, 4U, std::chrono::seconds{5},
                                            [&] { return now; }};
    const auto created = expiring.create("owner", *sandbox_, {"workspace", "exports"});
    ASSERT_TRUE(created) << created.error().message;
    now += std::chrono::seconds{6};
    expiring.cleanup();
    const auto expired = expiring.inspect(created->reference, "owner");
    ASSERT_FALSE(expired);
    EXPECT_EQ(expired.error().code, "download_archive_not_found");
}

TEST_F(DownloadArchiveStoreTest, FailsClosedWhenAStartupLeftoverCannotBeRemoved) {
    const auto staging = root_ / "startup-leftover";
    {
        axk::app::DownloadArchiveStore initialized{staging, 4096U, 4096U, 4U, std::chrono::seconds{5}};
        ASSERT_TRUE(initialized.storage_ready());
    }
    std::filesystem::create_directories(staging / "stale.tar");
    std::ofstream{staging / "stale.tar/payload"} << "data";

    axk::app::DownloadArchiveStore store{staging, 4096U, 4096U, 4U, std::chrono::seconds{5}};

    EXPECT_FALSE(store.storage_ready());
    const auto created = store.create("owner", *sandbox_, {"workspace", "exports"});
    ASSERT_FALSE(created);
    EXPECT_EQ(created.error().code, "archive_storage_unavailable");
    EXPECT_NE(created.error().message.find("non-regular"), std::string::npos);
    EXPECT_TRUE(std::filesystem::exists(staging / "stale.tar/payload"));
}

#if !defined(_WIN32)
TEST_F(DownloadArchiveStoreTest, RejectsCacheSymlinksWithoutTouchingTheirTargets) {
    const auto staging = root_ / "symlink-cache";
    {
        axk::app::DownloadArchiveStore initialized{staging, 8192U, 8192U, 16U, std::chrono::seconds{30}};
        ASSERT_TRUE(initialized.storage_ready());
    }
    const auto outside = root_ / "outside.txt";
    std::ofstream{outside} << "keep";
    std::filesystem::create_symlink(outside, staging / "linked.tar");
    axk::app::DownloadArchiveStore rejected{staging, 8192U, 8192U, 16U, std::chrono::seconds{30}};
    EXPECT_FALSE(rejected.storage_ready());
    EXPECT_EQ(std::filesystem::file_size(outside), 4U);
    EXPECT_TRUE(std::filesystem::is_symlink(staging / "linked.tar"));
}

TEST_F(DownloadArchiveStoreTest, DoesNotRepairOrCleanAnOverPermissiveCache) {
    const auto staging = root_ / "public-cache";
    std::filesystem::create_directory(staging);
    const auto mode = std::filesystem::perms::owner_all | std::filesystem::perms::group_read;
    std::filesystem::permissions(staging, mode, std::filesystem::perm_options::replace);
    std::ofstream{staging / "keep"} << "keep";
    axk::app::DownloadArchiveStore rejected{staging, 8192U, 8192U, 16U, std::chrono::seconds{30}};
    EXPECT_FALSE(rejected.storage_ready());
    EXPECT_EQ(std::filesystem::status(staging).permissions() & std::filesystem::perms::all, mode);
    EXPECT_TRUE(std::filesystem::exists(staging / "keep"));
}
#else
TEST_F(DownloadArchiveStoreTest, ReportsCacheRemovalFailureWithoutDeclaringStorageReady) {
    const auto staging = root_ / "locked-cache";
    {
        axk::app::DownloadArchiveStore initialized{staging, 8192U, 8192U, 16U, std::chrono::seconds{30}};
        ASSERT_TRUE(initialized.storage_ready());
    }
    const auto retained = staging / "locked.download";
    std::ofstream{retained} << "keep";
    const auto close_handle = [](void *handle) {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    };
    // Deny delete sharing, since the MSVC STL can remove read-only files.
    std::unique_ptr<void, decltype(close_handle)> lock{CreateFileW(retained.c_str(), GENERIC_READ,
                                                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr),
                                                       close_handle};
    ASSERT_NE(lock.get(), INVALID_HANDLE_VALUE) << GetLastError();
    std::error_code removal_error;
    EXPECT_FALSE(std::filesystem::remove(retained, removal_error));
    ASSERT_TRUE(removal_error);

    {
        axk::app::DownloadArchiveStore rejected{staging, 8192U, 8192U, 16U, std::chrono::seconds{30}};
        const auto result = rejected.retain("owner", "test.bin", "application/octet-stream", {});
        EXPECT_FALSE(rejected.storage_ready());
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, "archive_storage_unavailable");
        EXPECT_NE(result.error().message.find("cannot be removed"), std::string::npos);
        std::ifstream input{retained, std::ios::binary};
        const std::string contents{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
        EXPECT_EQ(contents, "keep");
    }

    lock.reset();
    axk::app::DownloadArchiveStore recovered{staging, 8192U, 8192U, 16U, std::chrono::seconds{30}};
    EXPECT_TRUE(recovered.storage_ready());
    EXPECT_FALSE(std::filesystem::exists(retained));
}
#endif

TEST_F(DownloadArchiveStoreTest, RetainsExpiredArchiveAndQuotaWhenRemovalFails) {
    auto now = std::chrono::steady_clock::now();
    axk::app::DownloadArchiveStore store{root_ / "locked",   3584U, 3584U, 4U, std::chrono::seconds{5},
                                         [&] { return now; }};
    const auto created = store.create("owner", *sandbox_, {"workspace", "exports"});
    ASSERT_TRUE(created) << created.error().message;
    {
        const auto content = store.open(created->reference, "owner");
        ASSERT_TRUE(content) << content.error().message;
    }
    const auto path = root_ / "locked" / (created->reference.archive_id + ".tar");

    ASSERT_TRUE(std::filesystem::remove(path));
    ASSERT_TRUE(std::filesystem::create_directory(path));
    std::ofstream{path / "transfer-open"} << "held";
    now += std::chrono::seconds{6};
    store.cleanup();

    const auto retained = store.inspect(created->reference, "owner");
    ASSERT_TRUE(retained) << retained.error().message;
    const auto exhausted = store.create("owner", *sandbox_, {"workspace", "exports"});
    ASSERT_FALSE(exhausted);
    EXPECT_EQ(exhausted.error().code, "download_archive_quota_exceeded");
}

TEST_F(DownloadArchiveStoreTest, ActiveDownloadLeaseDefersExpiryAndDeletion) {
    auto now = std::chrono::steady_clock::now();
    axk::app::DownloadArchiveStore store{root_ / "leased",   4096U, 4096U, 4U, std::chrono::seconds{5},
                                         [&] { return now; }};
    const auto created = store.create("owner", *sandbox_, {"workspace", "exports"});
    ASSERT_TRUE(created) << created.error().message;
    auto opened = store.open(created->reference, "owner");
    ASSERT_TRUE(opened) << opened.error().message;
    std::optional<axk::app::DownloadArchiveContent> content{std::move(*opened)};
    EXPECT_EQ(content->path, root_ / "leased" / (created->reference.archive_id + ".tar"));

    now += std::chrono::seconds{6};
    store.cleanup();
    EXPECT_TRUE(std::filesystem::is_regular_file(content->path));
    const auto in_use = store.remove(created->reference, "owner");
    ASSERT_FALSE(in_use);
    EXPECT_EQ(in_use.error().code, "archive_in_use");
    EXPECT_TRUE(in_use.error().retryable);

    content.reset();
    store.cleanup();
    EXPECT_FALSE(std::filesystem::exists(root_ / "leased" / (created->reference.archive_id + ".tar")));
    const auto expired = store.inspect(created->reference, "owner");
    ASSERT_FALSE(expired);
    EXPECT_EQ(expired.error().code, "download_archive_not_found");
}

TEST_F(DownloadArchiveStoreTest, ConcurrentReservationsCannotExceedTheArchiveQuota) {
    axk::app::DownloadArchiveStore store{root_ / "concurrent", 3584U, 3584U, 16U, std::chrono::seconds{30}};
    constexpr std::size_t contenders = 8U;
    std::barrier start{static_cast<std::ptrdiff_t>(contenders)};
    std::atomic<std::size_t> accepted{};
    std::atomic<std::size_t> rejected{};
    std::vector<std::thread> threads;
    threads.reserve(contenders);
    for (std::size_t index = 0; index < contenders; ++index) {
        threads.emplace_back([&, index] {
            start.arrive_and_wait();
            const auto created = store.create("owner-" + std::to_string(index), *sandbox_, {"workspace", "exports"});
            if (created) {
                ++accepted;
            } else if (created.error().code == "download_archive_quota_exceeded") {
                ++rejected;
            }
        });
    }
    for (auto &thread : threads) {
        thread.join();
    }

    EXPECT_EQ(accepted, 1U);
    EXPECT_EQ(rejected, contenders - 1U);
}

TEST_F(DownloadArchiveStoreTest, CountsAndArchivesWideEmptyDirectoryTrees) {
    constexpr std::size_t file_count = 1500U;
    std::filesystem::create_directories(root_ / "wide/empty/leaf");
    for (std::size_t index = 0U; index < file_count; ++index)
        std::ofstream{root_ / "wide" / ("file-" + std::to_string(index) + ".bin"), std::ios::binary}.put('x');

    axk::app::DownloadArchiveStore store{root_ / "wide-archives", 4U * 1024U * 1024U, 4U * 1024U * 1024U,
                                         file_count + 2U, std::chrono::seconds{30}};
    const auto created = store.create("owner", *sandbox_, {"workspace", "wide"});
    ASSERT_TRUE(created) << created.error().message;
    EXPECT_EQ(created->entry_count, file_count + 2U);

    const auto content = store.open(created->reference, "owner");
    ASSERT_TRUE(content) << content.error().message;
    std::vector<std::byte> bytes(static_cast<std::size_t>(content->reader->size()));
    ASSERT_TRUE(content->reader->read_exact_at(0U, bytes));
    std::size_t directory_headers{};
    for (std::size_t offset = 0U; offset + 512U <= bytes.size();) {
        const auto header = std::span{bytes}.subspan(offset, 512U);
        if (std::ranges::all_of(header, [](std::byte value) { return value == std::byte{}; }))
            break;
        if (header[156U] == std::byte{'5'})
            ++directory_headers;
        std::uint64_t size{};
        for (std::size_t digit = 124U;
             digit < 135U && header[digit] >= std::byte{'0'} && header[digit] <= std::byte{'7'}; ++digit) {
            size = size * 8U + static_cast<std::uint64_t>(std::to_integer<unsigned int>(header[digit]) - '0');
        }
        offset += 512U + static_cast<std::size_t>((size + 511U) / 512U) * 512U;
    }
    EXPECT_EQ(directory_headers, 2U);
}

TEST_F(DownloadArchiveStoreTest, RestrictPrivateDirectoryTightensPermissionsAndRejectsSymlinks) {
    const auto target = root_ / "restrict-target";
    std::filesystem::create_directories(target);
#if !defined(_WIN32)
    constexpr auto mode_0755 = std::filesystem::perms::owner_all | std::filesystem::perms::group_read |
                               std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
                               std::filesystem::perms::others_exec;
    std::filesystem::permissions(target, mode_0755, std::filesystem::perm_options::replace);
    const auto link = root_ / "restrict-link";
    std::filesystem::create_directory_symlink(target, link);

    const auto link_result = axk::app::detail::restrict_private_directory(link);
    EXPECT_FALSE(link_result.has_value());
    EXPECT_EQ(std::filesystem::status(target).permissions() & std::filesystem::perms::all, mode_0755);

    const auto restricted = axk::app::detail::restrict_private_directory(target);
    ASSERT_TRUE(restricted.has_value()) << restricted.error().message;
    EXPECT_EQ(std::filesystem::status(target).permissions() & std::filesystem::perms::all,
              std::filesystem::perms::owner_all);
#else
    const auto restricted = axk::app::detail::restrict_private_directory(target);
    ASSERT_TRUE(restricted.has_value()) << restricted.error().message;
#endif
}

} // namespace
