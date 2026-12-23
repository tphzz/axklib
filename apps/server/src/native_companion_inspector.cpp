#include "native_companion_inspector.hpp"

#include <array>
#include <cstddef>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif

#include <nlohmann/json.hpp>

#include "axklib/filesystems/fat/view.hpp"
#include "axklib/formats/a_series/floppy_companions.hpp"
#include "axklib/formats/tx16w/dependencies.hpp"
#include "axklib/formats/typhoon/companions.hpp"
#include "axklib/io.hpp"
#include "axklib/media.hpp"
#include "axklib/native/source.hpp"

namespace axk::server {

// Private stdin protocol: one bounded JSON line of basenames and lengths,
// followed by the exact snapshots from the desktop's authorized open handles.
// No filesystem path, HTTP listener or server state is needed.
int inspect_native_companions() {
    try {
#ifdef _WIN32
        if (_setmode(_fileno(stdin), _O_BINARY) == -1) {
            return 2;
        }
#endif
        std::vector<char> line(2U * 1024U * 1024U);
        if (!std::cin.getline(line.data(), static_cast<std::streamsize>(line.size()))) {
            return 2;
        }
        const auto request = nlohmann::json::parse(line.data());
        const auto selected_count = request.at("selected").get<std::size_t>();
        const auto &files = request.at("files");
        if (!files.is_array() || selected_count == 0U || selected_count > native::SourceSet::maximum_members ||
            files.size() < selected_count || files.size() - selected_count > 1024U) {
            return 2;
        }
        std::vector<native::SourceMember> selected;
        std::vector<native::SourceMember> candidates;
        std::vector<std::size_t> candidate_indices;
        std::size_t candidate_bytes{};
        for (std::size_t index = 0; index < files.size(); ++index) {
            const auto &file = files.at(index);
            const auto name = file.at("name").get<std::string>();
            const auto size = file.at("size").get<std::size_t>();
            if (name.empty() || name.size() > 1024U || name.find_first_of("/\\") != std::string::npos ||
                size > 4U * 1024U * 1024U) {
                return 2;
            }
            if (index >= selected_count && (candidate_bytes += size) > 64U * 1024U * 1024U) {
                return 2;
            }
            std::vector<std::byte> bytes(size);
            if (!std::cin.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size))) {
                return 2;
            }
            auto reader = std::make_shared<MemoryReader>(std::move(bytes));
            auto root = filesystems::open_fat(reader, name);
            if (!root) {
                if (index < selected_count) {
                    return 2;
                }
                continue;
            }
            native::SourceMember member{std::to_string(index), name, std::move(reader), {std::move(*root)}};
            if (index < selected_count) {
                selected.push_back(std::move(member));
            } else {
                candidates.push_back(std::move(member));
                candidate_indices.push_back(index);
            }
        }
        auto set = native::SourceSet::create(selected);
        if (!set) {
            return 2;
        }
        {
            std::vector<FatImage> selected_fats;
            selected_fats.reserve(selected.size());
            bool all_a_series_catalog = !selected.empty();
            bool any_trusted_set = false;
            for (const auto &member : selected) {
                auto fat = FatImage::open(member.reader, member.label);
                if (!fat || (!fat->disk_identity().trusted_for_disk_set &&
                             fat->disk_identity().marker != FloppySetMarker::ordinary)) {
                    all_a_series_catalog = false;
                    break;
                }
                any_trusted_set = any_trusted_set || fat->disk_identity().trusted_for_disk_set;
                selected_fats.push_back(std::move(*fat));
            }
            if (all_a_series_catalog) {
                if (!any_trusted_set) {
                    std::cout << nlohmann::json{{"adopted", nlohmann::json::array()},
                                                {"ambiguous", nlohmann::json::array()}}
                                     .dump()
                              << '\n';
                    return 0;
                }
                std::vector<FatImage> candidate_fats;
                std::vector<std::size_t> candidate_original_indices;
                for (std::size_t i = 0; i < candidates.size(); ++i) {
                    auto fat = FatImage::open(candidates[i].reader, candidates[i].label);
                    if (!fat || !fat->disk_identity().trusted_for_disk_set)
                        continue;
                    candidate_fats.push_back(std::move(*fat));
                    candidate_original_indices.push_back(candidate_indices[i]);
                }
                auto group = axk::formats::a_series::resolve_floppy_companions(selected_fats, candidate_fats);
                if (!group)
                    return 2;
                std::vector<std::size_t> adopted;
                adopted.reserve(group->adopted_candidates.size());
                for (const auto index : group->adopted_candidates)
                    adopted.push_back(candidate_original_indices.at(index));
                std::cout << nlohmann::json{{"adopted", adopted}, {"ambiguous", group->ambiguous_requirements}}.dump()
                          << '\n';
                return 0;
            }
        }
        if (auto native_seed = typhoon::Document::open(*set)) {
            std::vector<std::shared_ptr<const typhoon::Document>> neighbors;
            for (const auto &member : candidates) {
                const auto one = native::SourceSet::create({member});
                const auto doc = one ? typhoon::Document::open(*one) : std::unexpected(one.error());
                neighbors.push_back(doc ? *doc : nullptr);
            }
            const auto group = typhoon::find_companions(**native_seed, neighbors);
            if (!group)
                return 2;
            std::vector<std::size_t> adopted;
            for (const auto i : group->candidates)
                adopted.push_back(static_cast<std::size_t>(std::stoul(candidates.at(i).id)));
            std::cout << nlohmann::json{{"adopted", adopted}, {"ambiguous", group->ambiguous}}.dump() << '\n';
            return 0;
        }
        auto seed = tx16w::Document::open(*set);
        if (!seed) {
            return 2;
        }
        std::vector<std::shared_ptr<const tx16w::Document>> documents;
        std::vector<native::SourceMember> recognized;
        for (auto &member : candidates) {
            auto one = native::SourceSet::create({member});
            if (one)
                if (auto doc = tx16w::Document::open(*one)) {
                    recognized.push_back(std::move(member));
                    documents.push_back(std::move(*doc));
                }
        }
        auto group = tx16w::detail::resolve_companions(**seed, selected, recognized, documents);
        if (!group) {
            return 2;
        }
        std::vector<std::size_t> adopted;
        for (const auto &id : group->member_ids) {
            adopted.push_back(static_cast<std::size_t>(std::stoul(id)));
        }
        std::cout << nlohmann::json{{"adopted", adopted}, {"ambiguous", group->ambiguous_requirements}}.dump() << '\n';
        return 0;
    } catch (...) {
        return 2;
    }
}
} // namespace axk::server
