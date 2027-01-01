#include "instrument.hpp"

#include <algorithm>
#include <bit>
#include <optional>

namespace axk::typhoon {
namespace {
using namespace iff;
struct Split {
    std::optional<std::uint8_t> first;
    std::optional<std::size_t> ref;
    bool additional_settings{};
};
Result<void> group(Item &item, Bytes body, std::size_t &index) {
    std::vector<Split> splits;
    std::vector<GroupModulationRow> modulation;
    bool modulation_understood = true;
    bool extra_group_settings = false;
    Bytes parm;
    auto ok = chunks(body, [&](std::string_view tag, Bytes field) -> Result<void> {
        if (tag == "Parm") {
            if (field.size() != 64 || !parm.empty())
                return std::unexpected(invalid("Unsupported group parameter layout"));
            parm = field;
        }
        if (tag == "Mod ") {
            if (field.size() == 6 && modulation.size() < 8) {
                auto byte = [&](unsigned i) { return std::to_integer<std::uint8_t>(field[i]); };
                modulation.push_back({byte(0), byte(1), byte(2), byte(3), byte(4), byte(5)});
                if (byte(0) > 14 || byte(1) > 12)
                    modulation_understood = false;
            } else
                modulation_understood = false;
        }
        if (tag != "Splt") {
            extra_group_settings |= tag != "Parm" && tag != "Mod ";
            return {};
        }
        if (splits.size() >= 256)
            return std::unexpected(invalid("Too many splits in one group"));
        auto &split = splits.emplace_back();
        return chunks(field, [&](std::string_view key, Bytes data) -> Result<void> {
            split.additional_settings |= key != "Wave";
            if (key == "Parm") {
                if (splits.size() == 1)
                    return {}; // The first split always starts at native key zero.
                if (split.first || data.size() != 2 || std::to_integer<unsigned>(data[0]) > 127)
                    return std::unexpected(invalid("Unsupported split point"));
                split.first = std::to_integer<std::uint8_t>(data[0]);
            }
            if (key == "Wave") {
                if (split.ref || index >= item.references.size())
                    return std::unexpected(invalid("Invalid split Wave reference"));
                split.ref = index++;
            }
            return {};
        });
    });
    if (!ok)
        return ok;
    if (parm.empty())
        return std::unexpected(invalid("Group has no range"));
    auto byte = [&](unsigned n) { return std::to_integer<std::uint8_t>(parm[n]); };
    if (byte(0) > byte(1) || byte(1) > 127 || byte(2) > byte(3) || byte(3) > 127)
        return std::unexpected(invalid("Unsupported group range"));
    if (byte(7) > 127)
        return std::unexpected(invalid("Group Volume is outside the supported range 0..127"));
    const auto trigger = static_cast<TriggerMode>(std::clamp<int>(std::bit_cast<std::int8_t>(byte(14)), -2, 1));
    const GroupAmplitudeEnvelope aeg{byte(22), byte(23), byte(24), byte(25), byte(26), byte(27)};
    constexpr unsigned voice_keys = 109, midi_origin = 12;
    item.has_split_table |= !splits.empty();
    for (std::size_t i = 0; i < splits.size(); ++i) {
        const auto &s = splits[i];
        if (i && !s.first)
            return std::unexpected(invalid("Missing split point"));
        const unsigned first = s.first.value_or(0);
        const unsigned next = i + 1U < splits.size() ? splits[i + 1].first.value_or(0) : voice_keys;
        if (i + 1U < splits.size() && next <= first)
            return std::unexpected(invalid("Split points not ascending"));
        if (!s.ref)
            continue; // An empty split closes the preceding region; it is not a Wave.
        const auto low = std::max<unsigned>(first, byte(0));
        const auto high = std::min<unsigned>({next - 1U, byte(1), voice_keys - 1U});
        if (low <= high)
            item.regions.push_back({*s.ref,
                                    static_cast<std::uint8_t>(low + midi_origin),
                                    static_cast<std::uint8_t>(high + midi_origin),
                                    byte(2),
                                    byte(3),
                                    byte(6),
                                    trigger,
                                    std::bit_cast<std::int8_t>(byte(4)),
                                    std::bit_cast<std::int8_t>(byte(5)),
                                    byte(7),
                                    aeg,
                                    std::bit_cast<std::int8_t>(byte(8)),
                                    byte(9),
                                    modulation,
                                    modulation_understood,
                                    {byte(28), byte(29), byte(30), byte(31), byte(32), byte(33)},
                                    {byte(10), byte(11), byte(12), byte(13)},
                                    {byte(14), byte(15), byte(16), byte(17), byte(18), byte(19), byte(20), byte(21)},
                                    !extra_group_settings && splits.size() == 1 && !s.additional_settings});
    }
    return {};
}
} // namespace
Result<void> instrument_layout(Item &item, iff::Bytes body) {
    if (item.type != "performance" && item.type != "voice")
        return {};
    std::size_t index = 0;
    auto ok = iff::chunks(body, [&](std::string_view tag, iff::Bytes field) -> Result<void> {
        if (item.type == "voice" && tag == "Grop")
            return group(item, field, index);
        if (item.type == "performance" && tag == "Parm") {
            if (field.size() != 4 || item.performance_parameters)
                item.additional_instrument_settings = true;
            else {
                auto &p = item.performance_parameters.emplace();
                std::ranges::transform(field, p.begin(), [](std::byte b) { return std::to_integer<std::uint8_t>(b); });
            }
            return {};
        }
        if (tag != "VInf" && !(item.type == "performance" && tag == "Entr"))
            item.additional_instrument_settings = true;
        if (item.type != "performance" || (tag != "Entr" && tag != "PChg"))
            return {};
        iff::Bytes parm;
        std::optional<std::size_t> target;
        auto result = iff::chunks(field, [&](std::string_view inner, iff::Bytes value) -> Result<void> {
            if (inner == "Parm") {
                item.additional_instrument_settings |= !parm.empty();
                parm = value;
            } else if (inner != "Voic")
                item.additional_instrument_settings = true;
            if (inner == "Voic") {
                if (target || index >= item.references.size())
                    return std::unexpected(iff::invalid("Invalid Voice reference"));
                target = index++;
            }
            return {};
        });
        if (!result || tag == "PChg" || !target)
            return result;
        if (parm.size() != 12)
            return std::unexpected(iff::invalid("Unknown Performance entry layout"));
        const auto byte = [&](unsigned offset) { return std::to_integer<std::uint8_t>(parm[offset]); };
        if (byte(1) > 127)
            return std::unexpected(iff::invalid("Unsupported Performance entry volume"));
        if (byte(2) > byte(3) || byte(3) > 108)
            return std::unexpected(iff::invalid("Unsupported Performance entry key limits"));
        item.parts.push_back({*target,
                              byte(0),
                              byte(1),
                              byte(2),
                              byte(3),
                              std::bit_cast<std::int8_t>(parm[4]),
                              std::bit_cast<std::int8_t>(parm[5]),
                              {byte(6), byte(7), byte(8), byte(9), byte(10), byte(11)}});
        return {};
    });
    if (!ok)
        return ok;
    if (index != item.references.size())
        return std::unexpected(iff::invalid("Unmapped native instrument references"));
    return {};
}
} // namespace axk::typhoon
