#include "axklib/formats/tx16w/codec.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace axk::tx16w {
namespace {

constexpr std::size_t header_size = 32U;
constexpr std::size_t setup_size = 1536U;
constexpr std::size_t voice_file_size = 8704U;
constexpr std::size_t performance_file_size = 5120U;
constexpr std::size_t record_header_size = 16U;
constexpr std::size_t voice_count = 32U;
constexpr std::size_t voice_stride = 0x92U;
constexpr std::size_t timbre_stride = 0x38U;
constexpr std::size_t timbre_table_offset = record_header_size + voice_count * voice_stride;
constexpr std::size_t extended_timbre_playback_offset = 0x3650U;
constexpr std::size_t wave_reference_count = 64U;
constexpr std::size_t wave_reference_stride = 16U;

Error parse_error(ErrorCode code, std::string message, std::string_view source_name = {}) {
    ErrorContext context;
    if (!source_name.empty())
        context.source_path = std::string{source_name};
    return make_error(code, ErrorCategory::object, std::move(message), std::move(context));
}

bool has_magic(std::span<const std::byte> bytes) {
    constexpr std::array magic{std::byte{'L'}, std::byte{'M'}, std::byte{'8'},
                               std::byte{'9'}, std::byte{'5'}, std::byte{'3'}};
    return bytes.size() >= magic.size() && std::ranges::equal(std::span{bytes}.first(magic.size()), magic);
}

Result<void> require_file(std::span<const std::byte> bytes, std::size_t minimum_size, std::string_view kind,
                          std::string_view source_name = {}) {
    if (bytes.size() < minimum_size) {
        return std::unexpected{parse_error(ErrorCode::container_truncated,
                                           std::string{kind} + " is shorter than its " + std::to_string(minimum_size) +
                                               "-byte native layout",
                                           source_name)};
    }
    if (!has_magic(bytes)) {
        return std::unexpected{parse_error(ErrorCode::object_malformed,
                                           std::string{kind} + " does not start with TX16W magic LM8953", source_name)};
    }
    return {};
}

Result<std::string> fixed_text(std::span<const std::byte> bytes, std::size_t offset, std::size_t width,
                               std::string_view field) {
    if (offset > bytes.size() || width > bytes.size() - offset) {
        return std::unexpected{
            parse_error(ErrorCode::container_truncated, std::string{field} + " extends beyond the TX16W file")};
    }
    std::string text;
    text.reserve(width);
    for (const auto value : bytes.subspan(offset, width)) {
        const auto character = std::to_integer<unsigned char>(value);
        if (character == 0U)
            break;
        if (character < 0x20U || character > 0x7eU)
            break;
        text.push_back(static_cast<char>(character));
    }
    while (!text.empty() && text.back() == ' ')
        text.pop_back();
    const auto first = text.find_first_not_of(' ');
    if (first == std::string::npos)
        text.clear();
    else if (first != 0U)
        text.erase(0U, first);
    return text;
}

std::uint32_t part_length(std::span<const std::byte> bytes, std::size_t offset) {
    return std::to_integer<std::uint32_t>(bytes[offset]) | (std::to_integer<std::uint32_t>(bytes[offset + 1U]) << 8U) |
           ((std::to_integer<std::uint32_t>(bytes[offset + 2U]) & 0x01U) << 16U);
}

struct SampleRateDecode {
    std::uint32_t rate{};
    SampleRateSource source{SampleRateSource::defaulted_33333};
    std::uint8_t native_rate_code{};
    std::uint8_t attack_marker{};
    std::uint8_t repeat_marker{};
};

SampleRateDecode sample_rate(std::span<const std::byte> bytes) {
    const auto native_rate_code = std::to_integer<std::uint8_t>(bytes[23U]);
    const auto attack_marker = std::to_integer<std::uint8_t>(bytes[26U]);
    const auto repeat_marker = std::to_integer<std::uint8_t>(bytes[29U]);
    const auto decoded = [&](std::uint32_t rate, SampleRateSource source) {
        return SampleRateDecode{rate, source, native_rate_code, attack_marker, repeat_marker};
    };
    switch (native_rate_code) {
    case 1U:
        return decoded(33333U, SampleRateSource::explicit_header);
    case 2U:
        return decoded(50000U, SampleRateSource::explicit_header);
    case 3U:
        return decoded(16667U, SampleRateSource::explicit_header);
    default:
        break;
    }
    if ((attack_marker & 0xfeU) == 0x06U && (repeat_marker & 0xfeU) == 0x52U)
        return decoded(33333U, SampleRateSource::length_markers);
    if ((attack_marker & 0xfeU) == 0x10U && (repeat_marker & 0xfeU) == 0x00U)
        return decoded(50000U, SampleRateSource::length_markers);
    if ((attack_marker & 0xfeU) == 0xf6U && (repeat_marker & 0xfeU) == 0x52U)
        return decoded(16667U, SampleRateSource::length_markers);
    return decoded(33333U, SampleRateSource::defaulted_33333);
}

struct SetupLayoutDecode {
    NativeSetupLayout layout{NativeSetupLayout::legacy};
    bool write_protected{};
};

Result<SetupLayoutDecode> native_layout(std::span<const std::byte> bytes, std::string_view source_name) {
    constexpr std::array version_0200{std::byte{'0'}, std::byte{'2'}, std::byte{'0'}, std::byte{'0'}};
    if (std::ranges::equal(bytes.subspan(7U, version_0200.size()), version_0200))
        return SetupLayoutDecode{NativeSetupLayout::version_0200, false};
    const auto legacy_tail = bytes.subspan(7U, 9U);
    const auto protection = std::to_integer<std::uint8_t>(bytes[6U]);
    if (std::ranges::all_of(legacy_tail, [](std::byte value) { return value == std::byte{0}; }) && protection <= 1U)
        return SetupLayoutDecode{NativeSetupLayout::legacy, protection == 1U};
    return std::unexpected{parse_error(ErrorCode::unsupported_profile,
                                       "TX16W file uses an unsupported native layout signature", source_name)};
}

std::int16_t expand_pcm(std::uint16_t packed) {
    auto signed_value = static_cast<std::int32_t>(packed);
    if ((packed & 0x0800U) != 0U)
        signed_value -= 0x1000;
    return static_cast<std::int16_t>(signed_value * 16);
}

std::string uppercase(std::string value) {
    std::ranges::transform(value, value.begin(),
                           [](unsigned char character) { return static_cast<char>(std::toupper(character)); });
    return value;
}

} // namespace

std::optional<FileIdentity> identify_file(std::string_view name) {
    const auto slash = name.find_last_of("/\\");
    const auto base = name.substr(slash == std::string_view::npos ? 0U : slash + 1U);
    if (base.size() < 5U || base[base.size() - 4U] != '.' || !std::isdigit(static_cast<unsigned char>(base.back())) ||
        !std::isdigit(static_cast<unsigned char>(base[base.size() - 2U]))) {
        return std::nullopt;
    }
    const auto kind = static_cast<char>(std::toupper(static_cast<unsigned char>(base[base.size() - 3U])));
    const auto set_name = std::string{base.substr(0U, base.size() - 4U)};
    auto set_key = uppercase(set_name);
    set_key.push_back('|');
    set_key.append(base.substr(base.size() - 2U));
    const auto one_based_slot = static_cast<std::uint8_t>((base[base.size() - 2U] - '0') * 10 + (base.back() - '0'));
    const auto native_slot = one_based_slot == 0U ? std::uint8_t{0U} : static_cast<std::uint8_t>(one_based_slot - 1U);
    return FileIdentity{kind, std::move(set_key), set_name, native_slot};
}

Result<WaveHeader> decode_wave_header(std::span<const std::byte> bytes, std::uint64_t file_size,
                                      std::string source_name) {
    if (const auto required = require_file(bytes, header_size, "TX16W Wave", source_name); !required)
        return std::unexpected{required.error()};
    const auto rate = sample_rate(bytes);
    const auto format = std::to_integer<std::uint8_t>(bytes[22U]);
    if (format != 0x49U && format != 0xc9U) {
        return std::unexpected{parse_error(ErrorCode::audio_unsupported_format,
                                           "TX16W Wave has an unknown loop-mode encoding", source_name)};
    }

    WaveHeader result;
    result.name = std::move(source_name);
    result.sample_rate = rate.rate;
    result.attack_frames = part_length(bytes, 24U);
    result.repeat_frames = part_length(bytes, 27U);
    result.looped = format == 0x49U;
    result.sample_rate_source = rate.source;
    result.native_rate_code = rate.native_rate_code;
    result.native_attack_rate_marker = rate.attack_marker;
    result.native_repeat_rate_marker = rate.repeat_marker;
    if (const auto identity = identify_file(result.name); identity && identity->kind == 'W')
        result.native_slot = identity->native_slot;
    const auto logical_frames = static_cast<std::uint64_t>(result.attack_frames) + result.repeat_frames;
    const auto packed_bytes = ((logical_frames + 1U) / 2U) * 3U;
    if (file_size < header_size || packed_bytes > file_size - header_size) {
        return std::unexpected{parse_error(ErrorCode::container_truncated,
                                           "TX16W packed PCM payload is shorter than its declared logical length",
                                           result.name)};
    }
    return result;
}

Result<Wave> decode_wave(std::span<const std::byte> bytes, std::string source_name) {
    auto header = decode_wave_header(bytes, bytes.size(), std::move(source_name));
    if (!header)
        return std::unexpected(header.error());
    Wave result;
    static_cast<WaveHeader &>(result) = std::move(*header);
    const auto logical_frames = static_cast<std::uint64_t>(result.attack_frames) + result.repeat_frames;
    auto pcm = decode_packed_pcm(bytes.subspan(header_size), 0U, static_cast<std::size_t>(logical_frames));
    if (!pcm)
        return std::unexpected(pcm.error());
    result.pcm = std::move(*pcm);
    return result;
}

Result<std::vector<std::int16_t>> decode_packed_pcm(std::span<const std::byte> bytes, std::size_t first_frame,
                                                    std::size_t frame_count) {
    const auto available = (bytes.size() / 3U) * 2U;
    if (first_frame > available || frame_count > available - first_frame)
        return std::unexpected(parse_error(ErrorCode::container_truncated, "TX16W packed PCM range is truncated", {}));
    std::vector<std::int16_t> result;
    result.reserve(frame_count);
    for (std::size_t index = first_frame; index < first_frame + frame_count; ++index) {
        const auto offset = (index / 2U) * 3U;
        const auto middle = std::to_integer<std::uint16_t>(bytes[offset + 1U]);
        const auto high = std::to_integer<std::uint32_t>(bytes[offset + (index % 2U == 0U ? 0U : 2U)]);
        const auto low = index % 2U == 0U ? middle >> 4U : middle & 0x0fU;
        result.push_back(expand_pcm(static_cast<std::uint16_t>((high << 4U) | low)));
    }
    return result;
}

Result<NativeSetup> decode_setup_file(std::span<const std::byte> setup_bytes, std::string setup_name) {
    if (const auto required = require_file(setup_bytes, setup_size, "TX16W Setup", setup_name); !required)
        return std::unexpected{required.error()};

    const auto layout = native_layout(setup_bytes, setup_name);
    if (!layout)
        return std::unexpected{layout.error()};

    NativeSetup result;
    result.name = std::move(setup_name);
    result.layout = layout->layout;
    result.write_protected = layout->write_protected;
    for (std::size_t slot = 0U; slot < wave_reference_count; ++slot) {
        const auto base = layout->layout == NativeSetupLayout::version_0200 ? 0xf9U : 0xf7U;
        const auto record = setup_bytes.subspan(base + slot * wave_reference_stride, wave_reference_stride);
        const auto symbol = record.first(8);
        if (std::ranges::all_of(symbol, [](auto b) { return b == std::byte{' '}; }) &&
            std::ranges::all_of(record.last(8), [](auto b) { return b == std::byte{}; })) {
            result.empty_wave_slots.set(slot);
            continue;
        }
        const auto end = std::ranges::find(symbol, std::byte{});
        if (!std::all_of(symbol.begin(), end, [](auto b) { return b >= std::byte{0x20} && b <= std::byte{0x7e}; }) ||
            !std::all_of(end, symbol.end(), [](auto b) { return b == std::byte{} || b == std::byte{' '}; }))
            continue; // A damaged name must not resolve to a file matching only its printable prefix.
        auto name = fixed_text(record, 0U, 8U, "TX16W Wave reference name");
        if (!name)
            return std::unexpected{name.error()};
        if (!name->empty())
            result.waves.push_back({static_cast<std::uint8_t>(slot), std::move(*name)});
    }
    return result;
}

bool Performance::stereo_octave_layers(std::optional<NativeSetupLayout> setup_layout) const {
    const auto &left = voices[0];
    const auto &right = voices[8];
    const bool octave = (left.transpose == 0 && (right.transpose == 12 || right.transpose == -12)) ||
                        (left.transpose == 12 && right.transpose == 12);
    if (!octave || setup_layout != NativeSetupLayout::legacy || bank_layout != setup_layout ||
        native_multiple_output_switch != 0U || native_header != std::array<std::uint8_t, 2>{} ||
        (native_controls != std::array<std::uint8_t, 6>{35, 0, 0, 1, 0, 0} &&
         native_controls != std::array<std::uint8_t, 6>{35, 0, 1, 1, 0, 0}) ||
        left.audio_output != 1U || right.audio_output != 2U || left.voice_slot != right.voice_slot ||
        left.detune < -7 || left.detune > 7 || right.detune < -7 || right.detune > 7)
        return false;

    const auto group = [&](std::size_t offset) {
        const auto slots = std::span{voices}.subspan(offset, 8U);
        if (!std::ranges::all_of(slots, [&](const auto &v) {
                return v.alternative_group == offset / 8U && v.receive_channel == 16U && v.volume == 99U &&
                       v.voice_slot < 32U;
            }))
            return false;
        return std::ranges::all_of(slots.subspan(1U), [&](const auto &v) {
            return v.audio_output == 3U && v.detune == 0 && v.transpose == 0 && v.voice_slot == slots[1].voice_slot;
        });
    };
    return group(0U) && group(8U);
}

std::pair<std::size_t, std::size_t>
Performance::assignment_layout(std::optional<NativeSetupLayout> setup_layout) const {
    const std::span<const PerformanceVoice> raw{voices};
    if (setup_layout == NativeSetupLayout::version_0200 && bank_layout == setup_layout &&
        native_header == std::array<std::uint8_t, 2>{} &&
        native_controls == std::array<std::uint8_t, 6>{35, 0, 1, 1, 0, 0} && native_multiple_output_switch == 0U) {
        // Version-0200 single-group linked layout uses the first slot's explicit channel and transpose.
        // Its omni-marked followers supply polyphony, not more layers.
        const auto neutral_link = [](const PerformanceVoice &v) {
            return v.alternative_group == 0U && v.audio_output == 3U && v.volume == 99U && v.detune == 0 &&
                   v.voice_slot < 32U;
        };
        const auto &lead = raw.front();
        if (neutral_link(lead) && lead.receive_channel < 16U && (lead.transpose == 0 || lead.transpose == 12) &&
            std::ranges::all_of(
                raw.subspan(1U),
                [&](const auto &v) {
                    return neutral_link(v) && v.receive_channel == 16U && v.transpose == 0 &&
                           v.voice_slot == raw[1].voice_slot;
                }))
            return {1U, 1U};
    }
    if (setup_layout != NativeSetupLayout::legacy || bank_layout != NativeSetupLayout::legacy)
        return {raw.size(), 1U};

    if (stereo_octave_layers(setup_layout))
        return {2U, 8U};

    const auto unused = std::ranges::find(raw, 0xffU, &PerformanceVoice::alternative_group);
    if (unused != raw.begin() && unused != raw.end()) {
        const auto count = static_cast<std::size_t>(unused - raw.begin());
        // Legacy banks can retain Voice parameters in the inactive tail.
        if (std::ranges::all_of(raw.first(count), [](const auto &v) { return v.alternative_group < 16U; }) &&
            std::ranges::all_of(raw.subspan(count), [](const auto &v) { return v.alternative_group == 0xffU; }))
            return {count, 1U};
    }

    // In this legacy shape slots 2..16 extend the leader's polyphony. Their saved Voice is not a layer.
    const auto centered_link = [](const PerformanceVoice &v) {
        return v.alternative_group == 0U && v.receive_channel == 16U && v.audio_output == 3U && v.volume == 99U &&
               v.detune == 0 && v.voice_slot < 32U;
    };
    const auto &leader = raw.front();
    const bool leader_transpose =
        leader.transpose == 0 ||
        ((leader.transpose == -12 || leader.transpose == 12) && native_multiple_output_switch == 0U &&
         native_controls == std::array<std::uint8_t, 6>{35, 0, 0, 1, 0, 0});
    if (native_header == std::array<std::uint8_t, 2>{} && native_controls[4] == 0U && native_controls[5] == 0U &&
        centered_link(leader) && leader_transpose && std::ranges::all_of(raw.subspan(1U), [&](const auto &v) {
            return centered_link(v) && v.transpose == 0 && v.voice_slot == raw[1].voice_slot;
        }))
        return {1U, 1U};

    // Centered two-group legacy layout: slots 1 and 9 own different Voices.
    if (native_header == std::array<std::uint8_t, 2>{} && native_controls[4] == 0U && native_controls[5] == 0U &&
        native_multiple_output_switch == 0U && raw[0].voice_slot != raw[8].voice_slot) {
        const auto &first = raw[0];
        const auto &second = raw[8];
        const bool one_octave_up =
            ((first.transpose == 12 && second.transpose == 0) || (first.transpose == 0 && second.transpose == 12)) &&
            first.volume == 99U && second.volume == 99U &&
            native_controls == std::array<std::uint8_t, 6>{35, 0, 0, 1, 0, 0};
        const auto group = [&](std::size_t offset) {
            const auto parts = raw.subspan(offset, 8U);
            const auto &lead = parts.front();
            if (lead.volume == 0U || lead.volume > 99U || !std::ranges::all_of(parts, [&](const auto &v) {
                    return v.alternative_group == offset / 8U && v.receive_channel == 16U && v.audio_output == 3U &&
                           v.detune == 0 && (v.transpose == 0 || (one_octave_up && &v == &lead)) && v.voice_slot < 32U;
                }))
                return false;
            return std::ranges::all_of(parts.subspan(1U), [&](const auto &v) {
                return v.volume == 99U && v.voice_slot == parts[1].voice_slot;
            });
        };
        if (group(0U) && group(8U))
            return {2U, 8U};
    }
    return {raw.size(), 1U};
}

Result<std::vector<Performance>> decode_performance_file(std::span<const std::byte> performance_bytes,
                                                         std::string source_name) {
    if (const auto required =
            require_file(performance_bytes, performance_file_size, "TX16W Performance file", source_name);
        !required)
        return std::unexpected(required.error());
    std::vector<Performance> result;
    const auto layout = native_layout(performance_bytes, source_name);
    for (std::size_t slot = 0U; slot < voice_count; ++slot) {
        const auto base = record_header_size + slot * voice_stride;
        auto name = fixed_text(performance_bytes, base + 0x78U, 20U, "TX16W Performance name");
        if (!name)
            return std::unexpected{name.error()};
        if (name->empty())
            continue;
        Performance performance;
        if (layout)
            performance.bank_layout = layout->layout;
        performance.slot = static_cast<std::uint8_t>(slot);
        performance.name = std::move(*name);
        performance.native_header = {std::to_integer<std::uint8_t>(performance_bytes[base]),
                                     std::to_integer<std::uint8_t>(performance_bytes[base + 1U])};
        for (std::size_t index = 0U; index < performance.voices.size(); ++index) {
            performance.voices[index] = {
                std::to_integer<std::uint8_t>(performance_bytes[base + 2U + index]),
                std::to_integer<std::uint8_t>(performance_bytes[base + 18U + index]),
                std::to_integer<std::uint8_t>(performance_bytes[base + 34U + index]),
                std::to_integer<std::uint8_t>(performance_bytes[base + 50U + index]),
                std::to_integer<std::uint8_t>(performance_bytes[base + 66U + index]),
                static_cast<std::int8_t>(std::to_integer<std::uint8_t>(performance_bytes[base + 82U + index])),
                static_cast<std::int8_t>(std::to_integer<std::uint8_t>(performance_bytes[base + 98U + index]))};
        }
        for (std::size_t index = 0U; index < performance.native_controls.size(); ++index)
            performance.native_controls[index] = std::to_integer<std::uint8_t>(performance_bytes[base + 114U + index]);
        performance.native_multiple_output_switch = std::to_integer<std::uint8_t>(performance_bytes[base + 140U]);
        result.push_back(std::move(performance));
    }
    return result;
}

Result<VoiceFile> decode_voice_file(std::span<const std::byte> voice_bytes, std::string source_name) {
    if (const auto required = require_file(voice_bytes, voice_file_size, "TX16W Voice/Timbre file", source_name);
        !required)
        return std::unexpected(required.error());
    const auto layout = native_layout(voice_bytes, source_name);
    if (!layout)
        return std::unexpected(layout.error());
    const auto extended = layout->layout == NativeSetupLayout::version_0200;
    if (extended && voice_bytes.size() < 15360U)
        return std::unexpected(
            parse_error(ErrorCode::container_truncated, "Truncated version-0200 Voice file", source_name));
    const auto timbre_count = extended ? 128U : 64U;
    VoiceFile result;
    std::array<bool, 128> referenced_timbres{};
    const auto timbre_at = [&](std::size_t slot, std::string name) {
        const auto base = timbre_table_offset + slot * timbre_stride;
        const auto field = [&](std::size_t offset) {
            return std::to_integer<std::uint8_t>(voice_bytes[base + offset]);
        };
        const auto tune_word = static_cast<std::uint16_t>((field(10) << 8U) | field(11));
        Timbre timbre{static_cast<std::uint8_t>(slot),
                      std::move(name),
                      field(0),
                      field(1),
                      field(26),
                      field(27),
                      std::bit_cast<std::int16_t>(tune_word),
                      {field(12), field(13), field(14), field(15), field(16), field(17)},
                      {field(28), field(29), field(30), field(31), field(32), field(33)},
                      {field(5), field(6), field(7)},
                      field(2)};
        if (extended) {
            timbre.native_velocity_bias_mode = field(9);
            auto &record = timbre.native_playback_extension.emplace();
            const auto extra =
                voice_bytes.subspan(extended_timbre_playback_offset + slot * record.size(), record.size());
            std::ranges::transform(extra, record.begin(), [](auto b) { return std::to_integer<std::uint8_t>(b); });
        }
        return timbre;
    };
    const auto spaces = [](std::span<const std::byte> name) {
        return std::ranges::all_of(name, [](auto b) { return b == std::byte{' '}; });
    };
    constexpr std::size_t voice_name_offset = 0x86U, voice_name_width = 10U, roots_per_voice = 64U;
    const auto root_bank_offset = timbre_table_offset + timbre_count * timbre_stride;
    const auto root_bank = [&](std::size_t slot) {
        return voice_bytes.subspan(root_bank_offset + slot * roots_per_voice, roots_per_voice);
    };
    const auto region_pitch = [&](std::size_t slot, std::size_t region) {
        const auto root = root_bank(slot).subspan(region * 2U, 2U);
        return static_cast<std::uint16_t>((std::to_integer<unsigned>(root[0]) << 8U) |
                                          std::to_integer<unsigned>(root[1]));
    };
    const auto extended_copy_of_named_voice = [&](std::size_t slot) {
        const auto raw = voice_bytes.subspan(record_header_size + slot * voice_stride, voice_stride);
        for (std::size_t other = 0U; other < voice_count; ++other) {
            const auto candidate = voice_bytes.subspan(record_header_size + other * voice_stride, voice_stride);
            const auto candidate_name = candidate.subspan(voice_name_offset, voice_name_width);
            if (!spaces(candidate_name) &&
                std::ranges::all_of(candidate_name,
                                    [](auto b) { return b >= std::byte{0x20} && b <= std::byte{0x7e}; }) &&
                std::ranges::equal(raw.first(voice_name_offset), candidate.first(voice_name_offset)) &&
                std::ranges::equal(raw.subspan(voice_name_offset + voice_name_width),
                                   candidate.subspan(voice_name_offset + voice_name_width)) &&
                std::ranges::equal(root_bank(slot), root_bank(other)))
                return true;
        }
        return false;
    };
    for (std::size_t slot = 0U; slot < voice_count; ++slot) {
        const auto base = record_header_size + slot * voice_stride;
        auto name = fixed_text(voice_bytes, base + voice_name_offset, voice_name_width, "TX16W Voice name");
        if (!name)
            return std::unexpected{name.error()};
        if (name->empty()) {
            if (!spaces(voice_bytes.subspan(base + voice_name_offset, voice_name_width)) ||
                (extended && !extended_copy_of_named_voice(slot)))
                continue;
            VoiceFile::BlankVoice candidate{
                {static_cast<std::uint8_t>(slot), "Unnamed Voice " + std::to_string(slot + 1U), {}},
                {},
                layout->layout};
            // A legacy candidate is the initialized full-range pair. An extended
            // copy may contain several consecutive, disjoint, unfaded regions.
            bool reached_end = false;
            bool valid = true;
            for (std::size_t region = 0U; region < 32U; ++region) {
                const auto offset = base + region * 4U;
                const auto low = std::to_integer<std::uint8_t>(voice_bytes[offset + 1U]);
                if (low == 0xffU) {
                    reached_end = true;
                    continue;
                }
                const auto high = std::to_integer<std::uint8_t>(voice_bytes[offset + 2U]);
                const auto timbre_slot = std::to_integer<std::uint8_t>(voice_bytes[offset]);
                auto &regions = candidate.voice.regions;
                if (reached_end || timbre_slot >= timbre_count || low > high ||
                    voice_bytes[offset + 3U] != std::byte{} ||
                    (!regions.empty() && low <= regions.back().high_key_number)) {
                    valid = false;
                    break;
                }
                const auto timbre_base = timbre_table_offset + timbre_slot * timbre_stride;
                if ((!extended && (region != 0U || low != 0x10U || high != 0x8eU ||
                                   !spaces(voice_bytes.subspan(timbre_base + 46U, 10U)))) ||
                    std::ranges::none_of(voice_bytes.subspan(timbre_base, 46U),
                                         [](auto b) { return b != std::byte{}; })) {
                    valid = false;
                    break;
                }
                auto timbre_name = fixed_text(voice_bytes, timbre_base + 46U, 10U, "TX16W Timbre name");
                if (!timbre_name)
                    return std::unexpected(timbre_name.error());
                auto timbre = timbre_at(timbre_slot, std::move(*timbre_name));
                if (timbre.wave_slot >= wave_reference_count) {
                    valid = false;
                    break;
                }
                VoiceRegion split{timbre_slot, low, high, 0U};
                if (extended)
                    split.original_pitch = region_pitch(slot, region);
                regions.push_back(split);
                if (std::ranges::find(candidate.timbres, timbre_slot, &Timbre::slot) == candidate.timbres.end())
                    candidate.timbres.push_back(std::move(timbre));
            }
            if (valid && !candidate.voice.regions.empty())
                result.blank_voices.push_back(std::move(candidate));
            continue;
        }
        Voice voice{static_cast<std::uint8_t>(slot), std::move(*name), {}};
        for (std::size_t region = 0U; region < 32U; ++region) {
            const auto offset = base + region * 4U;
            const auto low_key_number = std::to_integer<std::uint8_t>(voice_bytes[offset + 1U]);
            const auto high_key_number = std::to_integer<std::uint8_t>(voice_bytes[offset + 2U]);
            if (low_key_number == 0xffU)
                continue;
            const auto timbre_slot = std::to_integer<std::uint8_t>(voice_bytes[offset]);
            if (low_key_number > high_key_number) {
                return std::unexpected{parse_error(ErrorCode::object_malformed,
                                                   "TX16W Voice contains an invalid Timbre slot or key range")};
            }
            VoiceRegion split{timbre_slot, low_key_number, high_key_number,
                              std::to_integer<std::uint8_t>(voice_bytes[offset + 3U])};
            if (extended)
                split.original_pitch = region_pitch(slot, region);
            voice.regions.push_back(split);
            if (timbre_slot < timbre_count)
                referenced_timbres[timbre_slot] = true;
        }
        result.voices.push_back(std::move(voice));
    }
    for (std::size_t slot = 0U; slot < timbre_count; ++slot) {
        const auto base = timbre_table_offset + slot * timbre_stride;
        auto name = fixed_text(voice_bytes, base + 46U, 10U, "TX16W Timbre name");
        if (!name)
            return std::unexpected{name.error()};
        // Native Voices can reference populated Timbres whose display names are blank.
        // Empty table entries must still remain unresolved rather than becoming objects.
        const auto populated =
            std::ranges::any_of(voice_bytes.subspan(base, 46U), [](std::byte value) { return value != std::byte{}; });
        if (name->empty() && (!referenced_timbres[slot] || !populated))
            continue;
        auto timbre = timbre_at(slot, std::move(*name));
        if (timbre.wave_slot >= wave_reference_count) {
            return std::unexpected{
                parse_error(ErrorCode::object_malformed, "TX16W Timbre contains an invalid Wave slot")};
        }
        result.timbres.push_back(std::move(timbre));
    }
    return result;
}

Result<NativeSetup> decode_native_setup(std::span<const std::byte> setup_bytes, std::span<const std::byte> voice_bytes,
                                        std::span<const std::byte> performance_bytes, std::string setup_name) {
    auto setup = decode_setup_file(setup_bytes, setup_name);
    if (!setup)
        return std::unexpected(setup.error());
    auto voices = decode_voice_file(voice_bytes, setup_name);
    if (!voices)
        return std::unexpected(voices.error());
    setup->voices = std::move(voices->voices);
    setup->timbres = std::move(voices->timbres);
    if (!performance_bytes.empty()) {
        auto performances = decode_performance_file(performance_bytes, setup_name);
        if (!performances)
            return std::unexpected(performances.error());
        setup->performances = std::move(*performances);
    }
    if (setup->layout == NativeSetupLayout::legacy)
        for (auto &candidate : voices->blank_voices) {
            if (candidate.layout != setup->layout ||
                !std::ranges::all_of(
                    candidate.timbres,
                    [&](const auto &timbre) { return setup->empty_wave_slots.test(timbre.wave_slot); }) ||
                !std::ranges::any_of(setup->performances, [&](const Performance &performance) {
                    const auto assignments = performance.assignment_candidates(setup->layout);
                    return performance.bank_layout == NativeSetupLayout::legacy &&
                           std::ranges::find(assignments, candidate.voice.slot, &PerformanceVoice::voice_slot) !=
                               assignments.end();
                }))
                continue;
            for (auto &timbre : candidate.timbres)
                if (std::ranges::find(setup->timbres, timbre.slot, &Timbre::slot) == setup->timbres.end())
                    setup->timbres.push_back(std::move(timbre));
            setup->voices.push_back(std::move(candidate.voice));
        }
    return setup;
}

} // namespace axk::tx16w
