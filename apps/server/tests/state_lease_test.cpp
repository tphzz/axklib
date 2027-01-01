#include <atomic>
#include <cstdint>
#include <filesystem>
#include <random>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "axklib/server/state_lease.hpp"

namespace {

std::filesystem::path unique_temp_path(std::string_view prefix) {
    static std::atomic<std::uint64_t> counter{0U};
    std::random_device random;
    return std::filesystem::temp_directory_path() /
           (std::string{prefix} + "-" + std::to_string(random()) + "-" + std::to_string(random()) + "-" +
            std::to_string(counter.fetch_add(1U, std::memory_order_relaxed)));
}

class StateLeaseTest : public testing::Test {
  protected:
    void SetUp() override {
        root_ = unique_temp_path("axklib-server-state-lease-test");
        std::error_code error;
        std::filesystem::remove_all(root_, error);
        std::filesystem::create_directories(root_);
    }

    void TearDown() override {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
    }

    std::filesystem::path root_;
};

TEST_F(StateLeaseTest, RejectsASecondOwnerUntilTheFirstLeaseIsReleased) {
    const auto state_lock = root_ / "state" / ".axklib-server-owner.lock";
    const auto catalog_lock = root_ / "config" / ".workspaces-owner.lock";
    {
        auto first = axk::server::StateNamespaceLease::acquire({state_lock, catalog_lock});
        ASSERT_TRUE(first) << first.error().message;

        auto second = axk::server::StateNamespaceLease::acquire({catalog_lock, state_lock});
        ASSERT_FALSE(second);
        EXPECT_EQ(second.error().code, "server_state_in_use");
    }
    auto after_release = axk::server::StateNamespaceLease::acquire({state_lock, catalog_lock});
    ASSERT_TRUE(after_release) << after_release.error().message;
}

} // namespace
