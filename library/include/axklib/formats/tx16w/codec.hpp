#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "axklib/error.hpp"
#include "axklib/export.hpp"
#include "axklib/io.hpp"

namespace axk {

namespace tx16w {

enum class Profile : std::uint8_t { yamaha_native, yamaha_native_with_auxiliary_files };
enum class SampleRateSource : std::uint8_t { explicit_header, length_markers, defaulted_33333 };
enum class NativeSetupLayout : std::uint8_t { legacy, version_0200 };
enum class FilterEntry : std::uint8_t { not_supplied, reference, non_reference, unresolved };
using FilterEntries = std::array<FilterEntry, 4>;

struct WaveHeader {
    std::string name;
    std::uint32_t sample_rate{};
    std::uint32_t attack_frames{};
    std::uint32_t repeat_frames{};
    bool looped{};
    SampleRateSource sample_rate_source{SampleRateSource::explicit_header};
    std::uint8_t native_rate_code{};
    std::uint8_t native_attack_rate_marker{};
    std::uint8_t native_repeat_rate_marker{};
    std::optional<std::uint8_t> native_slot;

    friend bool operator==(const WaveHeader &, const WaveHeader &) = default;
};

struct Wave : WaveHeader {
    std::vector<std::int16_t> pcm;
    std::string source_member;
};

struct WaveReference {
    std::uint8_t slot{};
    std::string name;
};

struct VoiceRegion {
    std::uint8_t timbre_slot{};
    std::uint8_t low_key_number{};
    std::uint8_t high_key_number{};
    std::uint8_t fade{};
    std::optional<std::uint16_t> original_pitch{};
};

struct Voice {
    std::uint8_t slot{};
    std::string name;
    std::vector<VoiceRegion> regions;
};

struct TimbreAmplitudeEnvelope {
    std::uint8_t level1{99}, level2{99}, attack_rate{99}, decay1_rate{99}, decay2_rate{99}, release_rate{99};
};

struct Timbre {
    std::uint8_t slot{};
    std::string name;
    std::uint8_t wave_slot{};
    std::uint8_t root_key_number{};
    std::uint8_t volume{99}, velocity_curve_switch{};
    std::int16_t tune{}; // Signed pitch offset in 1/1024 octave units.
    TimbreAmplitudeEnvelope aeg{};
    // Breakpoint, level and depth for each of the two native velocity segments.
    std::array<std::uint8_t, 6U> velocity_curve{};
    // Intrinsic Timbre LFO speed, pitch depth and amplitude depth (separate from the Performance LFO).
    std::array<std::uint8_t, 3U> native_lfo{};
    std::uint8_t filter_slot{};
    std::optional<std::array<std::uint8_t, 8U>> native_playback_extension{};
    std::uint8_t native_velocity_bias_mode{}; // Version-0200 Timbre byte +9.
};

struct PerformanceVoice {
    std::uint8_t receive_channel{};
    std::uint8_t voice_slot{};
    std::uint8_t alternative_group{};
    std::uint8_t audio_output{};
    std::uint8_t volume{};
    std::int8_t detune{};
    std::int8_t transpose{};
};

struct Performance {
    std::uint8_t slot{};
    std::string name;
    std::array<PerformanceVoice, 16U> voices{};
    std::array<std::uint8_t, 2U> native_header{};
    std::array<std::uint8_t, 6U> native_controls{};
    std::optional<NativeSetupLayout> bank_layout{};
    std::uint8_t native_multiple_output_switch{};
    [[nodiscard]] auto assignment_candidates(std::optional<NativeSetupLayout> setup_layout) const & {
        const auto [count, stride] = assignment_layout(setup_layout);
        return std::views::iota(std::size_t{}, count) |
               std::views::transform(
                   [slots = std::span{voices}, stride](std::size_t index) -> const PerformanceVoice & {
                       return slots[index * stride];
                   });
    }
    auto assignment_candidates(std::optional<NativeSetupLayout>) const && = delete;
    [[nodiscard]] AXK_API bool stereo_octave_layers(std::optional<NativeSetupLayout> setup_layout) const;
    [[nodiscard]] std::uint8_t lfo_pitch_modulation_depth() const noexcept { return native_controls[5]; }

  private:
    [[nodiscard]] AXK_API std::pair<std::size_t, std::size_t>
    assignment_layout(std::optional<NativeSetupLayout> setup_layout) const;
};

struct NativeSetup {
    std::string name;
    std::vector<WaveReference> waves;
    std::vector<Performance> performances;
    std::vector<Voice> voices;
    std::vector<Timbre> timbres;
    NativeSetupLayout layout{NativeSetupLayout::legacy};
    bool write_protected{};
    std::bitset<64> empty_wave_slots{};
    FilterEntries filter_entries{};
};

struct VoiceFile {
    std::vector<Voice> voices;
    std::vector<Timbre> timbres;
    // Blank names alone say nothing about playback. Admit these candidates
    // only when a same-layout Performance uses the Voice and every Wave is explicitly empty.
    struct BlankVoice {
        Voice voice;
        std::vector<Timbre> timbres;
        NativeSetupLayout layout;
    };
    std::vector<BlankVoice> blank_voices;
};

struct FileIdentity {
    char kind{};
    std::string set_key;
    std::string set_name;
    std::uint8_t native_slot{};
};

[[nodiscard]] AXK_API Result<Wave> decode_wave(std::span<const std::byte> bytes, std::string source_name = {});
[[nodiscard]] AXK_API Result<std::vector<std::int16_t>>
decode_packed_pcm(std::span<const std::byte> bytes, std::size_t first_frame, std::size_t frame_count);
[[nodiscard]] AXK_API Result<WaveHeader> decode_wave_header(std::span<const std::byte> header, std::uint64_t file_size,
                                                            std::string source_name = {});
[[nodiscard]] AXK_API std::optional<FileIdentity> identify_file(std::string_view name);
[[nodiscard]] AXK_API Result<NativeSetup> decode_setup_file(std::span<const std::byte> bytes,
                                                            std::string source_name = {});
[[nodiscard]] AXK_API Result<VoiceFile> decode_voice_file(std::span<const std::byte> bytes,
                                                          std::string source_name = {});
[[nodiscard]] AXK_API Result<std::vector<Performance>> decode_performance_file(std::span<const std::byte> bytes,
                                                                               std::string source_name = {});
[[nodiscard]] AXK_API Result<NativeSetup> decode_native_setup(std::span<const std::byte> setup_bytes,
                                                              std::span<const std::byte> voice_bytes,
                                                              std::span<const std::byte> performance_bytes,
                                                              std::string setup_name = {});

} // namespace tx16w
} // namespace axk
