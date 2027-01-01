#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "axklib/formats/typhoon/wave.hpp"
#include "axklib/native/registry.hpp"

namespace axk::typhoon {
struct Reference {
    std::string type, name, disk;
    std::uint32_t version{};
    std::optional<std::string> target{};
    bool ambiguous{};
};
enum class TriggerMode : std::int8_t { normal = -2, one_shot = -1, glide = 0, release = 1 };
struct GroupAmplitudeEnvelope {
    std::uint8_t level1_attenuation{}, level2_attenuation{}, attack_rate{}, decay1_rate{}, decay2_rate{},
        release_rate{};
};
struct GroupFilter {
    static constexpr std::uint8_t bypass = 0xFF;
    std::uint8_t slot{bypass}, axis{}, dyn{}, fix{};
    [[nodiscard]] bool assigned() const noexcept { return slot != bypass; }
};
struct GroupModulationRow {
    std::uint8_t source{}, target{};
    std::uint8_t flags{}, qualifier{}, amount_high{}, amount_low{};
    [[nodiscard]] bool frozen() const noexcept { return (flags & 1U) != 0; }
    [[nodiscard]] bool active() const noexcept { return amount_high != 0 || amount_low != 0; }
    bool operator==(const GroupModulationRow &) const = default;
};
struct Region {
    std::size_t reference{};
    std::uint8_t midi_low{}, midi_high{}, velocity_low{}, velocity_high{}, raw_key_scaling{};
    TriggerMode trigger{TriggerMode::normal};
    std::int8_t coarse_semitones{}, fine_steps{}; // Group pitch; 1024 fine steps per octave.
    std::uint8_t raw_group_volume{};              // 0 is loudest.
    GroupAmplitudeEnvelope aeg{};
    std::int8_t velocity_sensitivity{};
    std::uint8_t velocity_endpoint{};
    std::vector<GroupModulationRow> modulation{};
    bool modulation_understood{true};
    std::array<std::uint8_t, 6> lfo1{};
    GroupFilter filter{};
    std::array<std::uint8_t, 8> trigger_and_output{};
    bool plain_wave_split{};
};
struct Part {
    std::size_t reference{};
    std::uint8_t channel{}, volume_attenuation{}, native_key_low{}, native_key_high{};
    std::int8_t transpose{}, fine_steps{};
    std::array<std::uint8_t, 6> routing{};
};
struct Item {
    native::SourceLocation location;
    std::string id, type, name, disk;
    std::uint32_t version{};
    std::optional<Wave> wave;
    std::vector<Reference> references;
    std::vector<Region> regions{};
    std::vector<Part> parts{};
    std::string mapping_error{};
    bool has_split_table{};
    std::string occurrence{};
    std::optional<std::array<std::uint8_t, 4>> performance_parameters{};
    bool additional_instrument_settings{};
};
class Document final : public native::Document {
  public:
    [[nodiscard]] static Result<std::shared_ptr<const Document>> open(std::shared_ptr<const native::SourceSet> sources,
                                                                      const CancellationToken &token = {},
                                                                      std::span<const std::string> member_ids = {});
    const native::DocumentSummary &summary() const noexcept override { return summary_; }
    const native::Catalog &catalog() const noexcept override { return catalog_; }
    const std::shared_ptr<const native::SourceSet> &sources() const noexcept override { return sources_; }
    [[nodiscard]] const Item *find(std::string_view id) const;
    [[nodiscard]] Result<std::vector<std::int16_t>> pcm(std::string_view id, std::uint32_t first, std::uint32_t count,
                                                        const CancellationToken &token = {}) const;

  private:
    native::DocumentSummary summary_;
    native::Catalog catalog_;
    std::shared_ptr<const native::SourceSet> sources_;
    std::map<std::string, Item, std::less<>> items_;
};
[[nodiscard]] native::FormatProvider provider();
// A native item needs both its DOS type and the matching IFF identification.
[[nodiscard]] std::string_view item_kind(std::string_view filename, std::span<const std::byte> prefix);
} // namespace axk::typhoon
