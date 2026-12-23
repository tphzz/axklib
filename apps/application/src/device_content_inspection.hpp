#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "device_sessions_internal.hpp"

namespace axk::app::device_detail {

struct DetectedContent {
    std::string kind;
    std::string type;
    std::string label;
    std::uint64_t offset{};
    std::uint64_t size{};
    bool validated{};
};

struct ContentInspection {
    std::vector<DetectedContent> contents;
    std::vector<std::string> warnings;
    Guards guards;
    bool complete{true};
    bool crosses_target{};
    bool shared_partition_metadata{};
};
using InspectionClock = std::function<std::chrono::steady_clock::time_point()>;

// Physical offsets are carrier-relative, independently of the future SFS view.
[[nodiscard]] Result<ContentInspection> inspect_contents(const RandomAccessReader &carrier,
                                                         const DeviceTargetDescription &target,
                                                         const CancellationToken &cancellation = {},
                                                         InspectionClock now = std::chrono::steady_clock::now);

// Bounded signature sniff (<= 64 KiB read) for clear user-facing errors when a physical
// device holds a non-sampler OS filesystem (NTFS, exFAT, FAT32, APFS, HFS+, ext2/3/4,
// BitLocker, LUKS, GPT, Apple partition map, or MBR).
[[nodiscard]] std::optional<std::string> detect_non_sampler_filesystem(const RandomAccessReader &reader);
} // namespace axk::app::device_detail
