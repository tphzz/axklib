#pragma once

#include "typhoon_instruments.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace axk::conversion::typhoon_to_a_series {

inline bool supports_dry_entry_routing(const typhoon::Document &doc, const typhoon::Item &item) {
    constexpr std::array<std::uint8_t, 4> performance{0, 255, 4, 0}, group_output{3, 0, 0, 7};
    return !item.additional_instrument_settings && item.performance_parameters == performance &&
           std::ranges::all_of(item.parts, [&](const typhoon::Part &part) {
               const auto &r = part.routing;
               const auto &target = item.references.at(part.reference).target;
               const auto *voice = target ? doc.find(*target) : nullptr;
               // In this dry context Ind/To do not determine the main stereo lane.
               return r[0] >= 1 && r[0] <= 3 && r[1] == 0 && r[2] <= r[3] && r[3] <= 7 && r[4] == 2 && r[5] == 0 &&
                      voice && !voice->additional_instrument_settings && !voice->regions.empty() &&
                      std::ranges::all_of(voice->regions, [&](const typhoon::Region &region) {
                          return std::ranges::equal(group_output, std::span{region.trigger_and_output}.last<4>()) &&
                                 region.modulation_understood &&
                                 std::ranges::none_of(region.modulation, [](const auto &row) {
                                     return row.target == 3 && row.active(); // Dynamic Pan.
                                 });
                      });
           });
}

inline void set_dry_entry_routing(const typhoon::Part &part, ProgramAssignmentSpec &assignment) {
    if (part.routing[0] == 3)
        return;
    // Native Left/Right routing has the same active-lane gain as centered Mono.
    assignment.parameters.pan_offset = part.routing[0] == 1 ? std::int8_t{-63} : std::int8_t{63};
    assignment.parameters.output1_level_offset =
        std::int8_t{-20}; // Effective Level 107 offsets the A-series hard-pan boost.
    if (part.channel == 255)
        assignment.parameters.receive = ProgramReceiveInherit{};
}

using RoutingBankCopies = std::map<std::pair<std::string, std::size_t>, std::string>;

template <typename AvailableName>
void separate_routed_targets(ProgramSpec &program, a_series::authoring::Bundle &bundle, Report &report,
                             RoutingBankCopies &copies, AvailableName &&name) {
    Ids routed;
    for (const auto &row : program.assignments)
        if (row.parameters.pan_offset)
            routed.insert(row.target_name);
    std::map<std::string, std::size_t, std::less<>> uses;
    for (auto &row : program.assignments) {
        if (!routed.contains(row.target_name))
            continue;
        const auto occurrence = ++uses[row.target_name];
        if (occurrence == 1)
            continue;
        auto [it, inserted] = copies.try_emplace({row.target_name, occurrence});
        if (inserted) {
            const auto record = [&](std::string_view kind, const std::string &copy, const std::string &original) {
                auto cloned_action = *std::ranges::find_if(
                    report.actions, [&](const auto &action) { return action.kind == kind && action.name == original; });
                cloned_action.name = copy;
                report.actions.push_back(std::move(cloned_action));
            };
            // Do not assign a Sample to two Banks. Copy descriptors only; each still points to the same Wave Data.
            const auto prefix = std::to_string(occurrence) + " ";
            auto bank = *std::ranges::find(bundle.sample_banks, row.target_name, &SampleBankSpec::name);
            bank.name = name(prefix + bank.name, true);
            for (auto &member : bank.member_samples) {
                auto sample = *std::ranges::find(bundle.samples, member, &SampleSpec::name);
                sample.name = name(prefix + member, false);
                record("sample", sample.name, member);
                member = sample.name;
                bundle.samples.push_back(std::move(sample));
            }
            record("sample-bank", bank.name, row.target_name);
            it->second = bank.name;
            bundle.sample_banks.push_back(std::move(bank));
        }
        row.target_name = it->second;
    }
}

inline void report_program(Report &report, const ProgramSpec &program, const std::string &id) {
    auto &action = report.actions.emplace_back("program", program.name, id);
    action.details.push_back({"Program slot", std::to_string(program.number)});
    for (const auto &assignment : program.assignments) {
        action.details.push_back({"Assigned Sample Bank", assignment.target_name});
        const auto &params = assignment.parameters;
        if (params.level_offset)
            action.details.push_back(
                {"Bank level offset", std::format("{}: {:+}", assignment.target_name, *params.level_offset)});
        if (params.key_low)
            action.details.push_back(
                {"Bank key limits / shift", std::format("{}: {}..{}, {:+}", assignment.target_name, *params.key_low,
                                                        *params.key_high, *params.key_shift)});
        if (params.fine_tune_offset)
            action.details.push_back(
                {"Bank fine tune offset", std::format("{}: {:+}", assignment.target_name, *params.fine_tune_offset)});
        if (params.pan_offset)
            action.details.push_back(
                {"Bank dry stereo routing",
                 std::format("{}: {}, Output 1 {:+}", assignment.target_name, *params.pan_offset < 0 ? "Left" : "Right",
                             *params.output1_level_offset)});
    }
}

} // namespace axk::conversion::typhoon_to_a_series
