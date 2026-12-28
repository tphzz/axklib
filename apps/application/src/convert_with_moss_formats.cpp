#include "axklib/application/convert_with_moss.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace axk::app {
namespace {

struct KnownFormatDisplay {
    std::string_view id;
    std::string_view label;
    std::string_view group;
};

// Non-restrictive display metadata for readability only.
// Any format ID returned by the CLI that is not listed here is automatically
// preserved verbatim under the "Other" group.
constexpr auto kKnownFormats = std::to_array<KnownFormatDisplay>({
    {"1010music", "1010music", "Samplers & Synths"},
    {"ableton", "Ableton Live (.adv/.adg)", "Software & Open"},
    {"akais700", "Akai S612 / X7000 / S700", "Akai"},
    {"aseries", "Yamaha A3000/A4000/A5000", "Yamaha"},
    {"battery", "Native Instruments Battery", "Native Instruments"},
    {"bento", "1010music Bento", "Samplers & Synths"},
    {"bitwig", "Bitwig Multisample", "Software & Open"},
    {"casiofz", "Casio FZ-1 / FZ-10M / FZ-20M", "Samplers & Synths"},
    {"cmi3", "Fairlight CMI III", "Samplers & Synths"},
    {"decentsampler", "DecentSampler (.dspreset)", "Software & Open"},
    {"deluge", "Synthstrom Deluge", "Samplers & Synths"},
    {"directwave", "FL Studio DirectWave", "Software & Open"},
    {"distingex", "Expert Sleepers Disting EX", "Samplers & Synths"},
    {"dls", "Downloadable Sounds (.dls)", "Software & Open"},
    {"dream94b", "DREAM 94B", "Samplers & Synths"},
    {"e4b", "E-mu E4 / EOS (.e4b)", "E-mu"},
    {"ei", "E-mu Emulator I", "E-mu"},
    {"eii", "E-mu Emulator II", "E-mu"},
    {"eiii", "E-mu Emulator III / ESI", "E-mu"},
    {"elektron", "Elektron", "Samplers & Synths"},
    {"emax", "E-mu Emax / Emax II", "E-mu"},
    {"emulti", "Elektron Multi-Sample", "Samplers & Synths"},
    {"ensoniq", "Ensoniq EPS / ASR", "Samplers & Synths"},
    {"ex5", "Yamaha EX5", "Yamaha"},
    {"exb", "Korg EXB / OASYS", "Korg"},
    {"exs24", "Apple Logic EXS24 / Sampler", "Software & Open"},
    {"gig", "GigaSampler (.gig)", "Software & Open"},
    {"iso", "CD-ROM ISO Image (.iso)", "Disk Images"},
    {"kmp", "Korg Triton / Kronos (.kmp/.ksf)", "Korg"},
    {"korgmultisample", "Korg Multi-Sample (.korgmultisample)", "Korg"},
    {"kurzweil", "Kurzweil K2000/K2500/K2600 (.krz)", "Kurzweil"},
    {"maschine", "Native Instruments Maschine", "Native Instruments"},
    {"mc707", "Roland MC-707 / MC-101", "Roland"},
    {"mesa", "Akai MESA", "Akai"},
    {"mirage", "Ensoniq Mirage", "Samplers & Synths"},
    {"mpc", "Akai MPC (.xpm)", "Akai"},
    {"mpc1000", "Akai MPC1000 / MPC2500 (.pgm)", "Akai"},
    {"mpc2000", "Akai MPC2000 / MPC2000XL", "Akai"},
    {"mpc60", "Akai MPC60", "Akai"},
    {"mv8000", "Roland MV-8000 / MV-8800", "Roland"},
    {"nki", "Native Instruments Kontakt (.nki)", "Native Instruments"},
    {"omnisphere", "Spectrasonics Omnisphere", "Software & Open"},
    {"opxy", "Teenage Engineering OP-XY", "Samplers & Synths"},
    {"pc3", "Kurzweil PC3 / Forte", "Kurzweil"},
    {"polyendtracker", "Polyend Tracker", "Samplers & Synths"},
    {"prophetx", "Sequential Prophet X", "Samplers & Synths"},
    {"qpat", "Waldorf Quantum / Iridium (.qpat)", "Samplers & Synths"},
    {"renoise", "Renoise (.xrni)", "Software & Open"},
    {"s1000", "Akai S1000 / S3000", "Akai"},
    {"s1xx", "Roland S-10 / S-50 / S-550", "Roland"},
    {"s2400", "Isla Instruments S2400", "Samplers & Synths"},
    {"s5000", "Akai S5000 / S6000 (.akp)", "Akai"},
    {"s5xx", "Roland S-50 / S-550 / W-30", "Roland"},
    {"s7xx", "Roland S-760 / S-770", "Roland"},
    {"s900", "Akai S900 / S950", "Akai"},
    {"samplefile", "WAV / AIFF / FLAC Sample Files", "Software & Open"},
    {"sf1", "SoundFont 1 (.sbk)", "Software & Open"},
    {"sf2", "SoundFont 2 (.sf2)", "Software & Open"},
    {"sfz", "SFZ (.sfz)", "Software & Open"},
    {"soundbox", "Audiomodern Soundbox", "Software & Open"},
    {"sp404mk2", "Roland SP-404MKII", "Roland"},
    {"su700", "Yamaha SU700", "Yamaha"},
    {"sxt", "Reason NN-XT (.sxt)", "Software & Open"},
    {"synclavierregen", "Synclavier Regen", "Samplers & Synths"},
    {"synclavierv", "Arturia Synclavier V", "Software & Open"},
    {"talsampler", "TAL-Sampler (.talsmpl)", "Software & Open"},
    {"thirdwave", "Groove Synthesis 3rd Wave", "Samplers & Synths"},
    {"tonverk", "Elektron Tonverk", "Samplers & Synths"},
    {"tx16wx", "TX16Wx (.txprog)", "Software & Open"},
    {"wav", "WAV Audio Files (.wav)", "Software & Open"},
    {"ysfc", "Yamaha Montage / MODX (.x7u/.x7l)", "Yamaha"},
    {"zbp", "Akai Z4 / Z8 / MPC4000 (.zbp)", "Akai"},
    {"zencore", "Roland ZEN-Core (.svz)", "Roland"},
});

std::string_view trim_ascii(std::string_view text) noexcept {
    while (!text.empty() &&
           (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n'))
        text.remove_prefix(1U);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n'))
        text.remove_suffix(1U);
    return text;
}

bool is_valid_format_token(std::string_view token) noexcept {
    if (token.empty() || token.size() > 64U)
        return false;
    return std::ranges::all_of(token, [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' ||
               ch == '-';
    });
}

} // namespace

std::string_view convert_with_moss_mode_name(ConvertWithMossMode mode) noexcept {
    switch (mode) {
    case ConvertWithMossMode::auto_detect:
        return "AUTO";
    case ConvertWithMossMode::custom:
        return "CUSTOM";
    case ConvertWithMossMode::disabled:
        return "DISABLED";
    }
    return "AUTO";
}

std::string_view convert_with_moss_status_name(ConvertWithMossStatus status) noexcept {
    switch (status) {
    case ConvertWithMossStatus::available:
        return "AVAILABLE";
    case ConvertWithMossStatus::unavailable:
        return "UNAVAILABLE";
    case ConvertWithMossStatus::unsupported_version:
        return "UNSUPPORTED_VERSION";
    case ConvertWithMossStatus::disabled:
        return "DISABLED";
    case ConvertWithMossStatus::error:
        return "ERROR";
    }
    return "UNAVAILABLE";
}

std::string_view convert_with_moss_detection_source_name(ConvertWithMossDetectionSource source) noexcept {
    switch (source) {
    case ConvertWithMossDetectionSource::auto_detected:
        return "AUTO";
    case ConvertWithMossDetectionSource::custom:
        return "CUSTOM";
    case ConvertWithMossDetectionSource::cli_override:
        return "CLI";
    case ConvertWithMossDetectionSource::none:
        return "NONE";
    }
    return "NONE";
}

std::optional<ConvertWithMossMode> parse_convert_with_moss_mode(std::string_view value) noexcept {
    if (value == "AUTO")
        return ConvertWithMossMode::auto_detect;
    if (value == "CUSTOM")
        return ConvertWithMossMode::custom;
    if (value == "DISABLED")
        return ConvertWithMossMode::disabled;
    return std::nullopt;
}

std::optional<std::string> parse_convert_with_moss_version(std::string_view output) {
    constexpr std::string_view prefix = "ConvertWithMoss ";
    std::size_t pos = 0;
    while (pos < output.size()) {
        const auto end = output.find('\n', pos);
        const auto line =
            trim_ascii(end == std::string_view::npos ? output.substr(pos) : output.substr(pos, end - pos));
        if (line.starts_with(prefix)) {
            const auto ver = trim_ascii(line.substr(prefix.size()));
            if (!ver.empty() && ver.size() <= 64U && (ver.front() >= '0' && ver.front() <= '9'))
                return std::string{ver};
        }
        if (end == std::string_view::npos)
            break;
        pos = end + 1U;
    }
    return std::nullopt;
}

bool is_convert_with_moss_version_supported(std::string_view version) noexcept {
    constexpr std::uint32_t kMinMajor = 22U;
    constexpr std::uint32_t kMinMinor = 2U;
    constexpr std::uint32_t kMinPatch = 0U;

    const auto trimmed = trim_ascii(version);
    if (trimmed.empty())
        return false;

    const auto parse_u32 = [](std::string_view &cursor, std::uint32_t &out) noexcept -> bool {
        if (cursor.empty() || cursor.front() < '0' || cursor.front() > '9')
            return false;
        std::size_t digits = 0U;
        while (digits < cursor.size() && cursor[digits] >= '0' && cursor[digits] <= '9')
            ++digits;
        std::uint32_t parsed = 0U;
        const auto [ptr, ec] = std::from_chars(cursor.data(), cursor.data() + digits, parsed);
        if (ec != std::errc{} || ptr != cursor.data() + digits)
            return false;
        cursor.remove_prefix(digits);
        out = parsed;
        return true;
    };

    std::string_view cursor = trimmed;
    std::uint32_t major = 0U;
    std::uint32_t minor = 0U;
    std::uint32_t patch = 0U;
    if (!parse_u32(cursor, major))
        return false;
    if (cursor.empty() || cursor.front() != '.')
        return false;
    cursor.remove_prefix(1U);
    if (!parse_u32(cursor, minor))
        return false;
    if (!cursor.empty() && cursor.front() == '.') {
        cursor.remove_prefix(1U);
        if (!parse_u32(cursor, patch))
            return false;
    }
    bool has_prerelease = false;
    if (!cursor.empty()) {
        if (cursor.front() == '-')
            has_prerelease = true;
        else if (cursor.front() != '+')
            return false;
    }

    if (major != kMinMajor)
        return major > kMinMajor;
    if (minor != kMinMinor)
        return minor > kMinMinor;
    if (patch != kMinPatch)
        return patch > kMinPatch;
    return !has_prerelease;
}

std::vector<std::string> parse_convert_with_moss_allowed_formats(std::string_view output) {
    constexpr std::string_view marker = "Allowed values are:";
    const auto marker_pos = output.find(marker);
    if (marker_pos == std::string_view::npos)
        return {};
    const auto open_bracket = output.find('[', marker_pos + marker.size());
    if (open_bracket == std::string_view::npos)
        return {};
    const auto close_bracket = output.find(']', open_bracket + 1U);
    if (close_bracket == std::string_view::npos)
        return {};

    const auto list_view = output.substr(open_bracket + 1U, close_bracket - open_bracket - 1U);
    std::set<std::string> unique_ids;
    std::size_t pos = 0;
    while (pos <= list_view.size()) {
        const auto comma = list_view.find(',', pos);
        const auto raw = comma == std::string_view::npos ? list_view.substr(pos) : list_view.substr(pos, comma - pos);
        const auto token = trim_ascii(raw);
        if (is_valid_format_token(token))
            unique_ids.emplace(token);
        if (comma == std::string_view::npos)
            break;
        pos = comma + 1U;
    }
    return std::vector<std::string>{unique_ids.begin(), unique_ids.end()};
}

std::optional<ConvertWithMossProgress> parse_convert_with_moss_progress_line(std::string_view line) {
    constexpr std::string_view prefix = "CWM_PROGRESS ";
    const auto trimmed = trim_ascii(line);
    if (!trimmed.starts_with(prefix))
        return std::nullopt;

    const auto rest = trimmed.substr(prefix.size());
    const auto pct_pos = rest.find("pct=");
    const auto phase_pos = rest.find(" phase=");
    const auto detail_pos = rest.find(" detail=");
    if (pct_pos != 0 || phase_pos == std::string_view::npos || detail_pos == std::string_view::npos ||
        detail_pos < phase_pos) {
        return std::nullopt;
    }

    const auto pct_text = rest.substr(4U, phase_pos - 4U);
    int parsed_pct = -1;
    const auto [ptr, ec] = std::from_chars(pct_text.data(), pct_text.data() + pct_text.size(), parsed_pct);
    if (ec != std::errc{} || ptr != pct_text.data() + pct_text.size())
        return std::nullopt;

    const int clamped_pct = std::clamp(parsed_pct, 0, 100);
    const auto phase = trim_ascii(rest.substr(phase_pos + 7U, detail_pos - (phase_pos + 7U)));
    if (phase.empty())
        return std::nullopt;
    const auto detail = trim_ascii(rest.substr(detail_pos + 8U));

    ConvertWithMossProgress progress;
    progress.percent = static_cast<std::uint8_t>(clamped_pct);
    progress.phase = std::string{phase};
    progress.detail = std::string{detail};
    return progress;
}

ConvertWithMossFormatDescriptor describe_convert_with_moss_format(std::string_view id) {
    for (const auto &entry : kKnownFormats) {
        if (entry.id == id)
            return ConvertWithMossFormatDescriptor{std::string{id}, std::string{entry.label}, std::string{entry.group}};
    }
    return ConvertWithMossFormatDescriptor{std::string{id}, std::string{id}, "Other"};
}

} // namespace axk::app
