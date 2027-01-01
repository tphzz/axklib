#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "axklib/formats/tx16w/codec.hpp"

namespace axk::tx16w::detail {

inline constexpr std::size_t filter_prefix_size = 16U + 31U * FilterEntries{}.size();

inline constexpr auto unresolved_filter_entries = [] {
    FilterEntries result;
    result.fill(FilterEntry::unresolved);
    return result;
}();

inline FilterEntries classify_filter_entries(std::span<const std::byte> prefix, std::uint64_t size) {
    constexpr std::array<std::uint8_t, 16> header{'L', 'M', '8', '9', '5', '3'};
    constexpr std::array<std::uint8_t, 31> reference{127, 0, 99, 9,  9, 99, 99, 99, 99, 99, 50, 50, 50, 50, 30, 0,
                                                     0,   4, 0,  60, 0, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0};
    const auto as_byte = [](std::uint8_t value) { return static_cast<std::byte>(value); };
    const auto entries = size == 1536U ? FilterEntries{}.size() : std::size_t{1U};
    if ((size != 1536U && size != 2048U) || prefix.size() < header.size() + reference.size() * entries ||
        !std::ranges::equal(prefix.first(header.size()), header, {}, {}, as_byte))
        return unresolved_filter_entries;
    auto result = unresolved_filter_entries;
    for (std::size_t i = 0; i < entries; ++i) {
        const auto record = prefix.subspan(header.size() + i * reference.size(), reference.size());
        // Matching the type byte alone does not identify the reference response.
        result[i] = std::ranges::equal(record, reference, {}, {}, as_byte) ? FilterEntry::reference
                                                                           : FilterEntry::non_reference;
    }
    return result;
}

inline bool qualified_filter_zero(FilterEntry entry) {
    return entry == FilterEntry::not_supplied || entry == FilterEntry::reference;
}

inline std::optional<std::string> filter_loss(std::uint8_t slot, const FilterEntries &entries) {
    if (slot < entries.size() && entries[slot] == FilterEntry::reference)
        return std::nullopt;
    if (slot != 0U)
        return "TX16W Timbre filter selection " + std::to_string(slot) +
               " is not transferred; the Sample uses the destination filter defaults";
    if (entries.front() == FilterEntry::non_reference)
        return "Timbre filter selection 0 refers to a non-reference bank entry; its response is not transferred";
    if (entries.front() == FilterEntry::unresolved)
        return "Timbre filter selection 0 has no uniquely readable supported bank entry; its response is unknown";
    return std::nullopt;
}

} // namespace axk::tx16w::detail
