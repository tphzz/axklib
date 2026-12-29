#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif

namespace {

std::optional<std::string> get_env(const char *name) {
#if defined(_WIN32)
    char *buf = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&buf, &len, name) != 0 || buf == nullptr)
        return std::nullopt;
    std::string value{buf};
    std::free(buf);
    return value;
#else
    const char *raw = std::getenv(name);
    if (raw == nullptr)
        return std::nullopt;
    return std::string{raw};
#endif
}

int run_fake_cwm(int argc, char **argv) {
    const std::string version = get_env("AXK_FAKE_CWM_VERSION").value_or("22.2.0");
    const std::string source_list = get_env("AXK_FAKE_CWM_SOURCES").value_or("sfz, sf2, nki, aseries, customfuture");
    const std::string dest_list = get_env("AXK_FAKE_CWM_DESTS").value_or("sfz, sf2, decentsampler, aseries, futurefmt");

    std::string source_fmt;
    std::string dest_fmt;
    std::optional<std::string> library_name;
    bool machine_progress = get_env("CWM_MACHINE_PROGRESS").value_or("") == "1";
    std::vector<std::string> params;
    std::vector<std::string> positional;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        if (arg == "--version" || arg == "-V") {
            if (get_env("AXK_FAKE_CWM_BAD_VERSION").value_or("") == "1") {
                std::cout << "NotConvertWithMoss 1.0\n";
                return 0;
            }
            std::cout << "ConvertWithMoss " << version << "\n";
            return 0;
        }
        if (arg == "-P" || arg == "--machine-progress") {
            machine_progress = true;
            continue;
        }
        if (arg == "-s" && i + 1 < argc) {
            source_fmt = argv[++i];
            continue;
        }
        if (arg == "-d" && i + 1 < argc) {
            dest_fmt = argv[++i];
            continue;
        }
        if (arg == "-p" && i + 1 < argc) {
            params.emplace_back(argv[++i]);
            continue;
        }
        if (arg == "-l" && i + 1 < argc) {
            library_name = argv[++i];
            continue;
        }
        positional.emplace_back(arg);
    }

    if (source_fmt == "__axklib_format_query__") {
        std::cerr << "Invalid value for source format: " << source_fmt << "\n";
        std::cerr << "Allowed values are: [" << source_list << "]\n";
        return 0; // Mirrors real ConvertWithMoss 22.2.0 exit-code-0 quirk.
    }
    if (dest_fmt == "__axklib_format_query__") {
        std::cerr << "Invalid value for destination format: " << dest_fmt << "\n";
        std::cerr << "Allowed values are: [" << dest_list << "]\n";
        return 0;
    }

    if (const auto sleep_text = get_env("AXK_FAKE_CWM_SLEEP_MS"); sleep_text && !sleep_text->empty()) {
        const int ms = std::stoi(*sleep_text);
        if (machine_progress) {
            std::cerr << "CWM_PROGRESS pct=10 phase=convert detail=sleeping\n" << std::flush;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{ms});
    }

    if (get_env("AXK_FAKE_CWM_FAIL_SILENT_EXIT0").value_or("") == "1") {
        std::cerr << "Unknown output format: broken\n" << std::flush;
        return 0;
    }

    if (positional.size() < 2U) {
        std::cerr << "Missing source or destination folder\n";
        return 1;
    }

    const std::filesystem::path dest_dir{positional.back()};
    std::error_code ec;
    std::filesystem::create_directories(dest_dir, ec);

    if (dest_fmt == "aseries" && get_env("AXK_FAKE_CWM_REQUIRE_LIBRARY").value_or("") == "1" && !library_name) {
        std::cerr << "Missing required -l library name\n" << std::flush;
        return 1;
    }

    if (machine_progress) {
        std::cerr << "CWM_PROGRESS pct=0 phase=start detail=" << positional.front() << "\n" << std::flush;
    }
    std::cout << "Analyzing: " << positional.front() << "\n" << std::flush;
    if (library_name) {
        std::cout << "Writing library: " << *library_name << "\n" << std::flush;
    }
    if (machine_progress) {
        std::cerr << "CWM_PROGRESS pct=50 phase=convert detail=converting\n" << std::flush;
    }

    if (dest_fmt == "aseries") {
        if (const auto fixture = get_env("AXK_FAKE_CWM_IMPORT_HDS"); fixture && !fixture->empty()) {
            const std::filesystem::path src_hds{*fixture};
            const std::filesystem::path out_hds = dest_dir / src_hds.filename();
            std::filesystem::copy_file(src_hds, out_hds, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) {
                std::cerr << "Failed to copy fixture HDS: " << ec.message() << "\n";
                return 1;
            }
        }
    } else if (get_env("AXK_FAKE_CWM_WRAP_IN_STEM_DIR").value_or("") == "1") {
        // Mirror real ConvertWithMoss 22.2.0: write output under <dest>/<input_stem>/<program>/ with default umask.
        const std::filesystem::path input_path{positional.front()};
        const auto stem_dir = dest_dir / input_path.stem();
        const auto prog_dir = stem_dir / "Pgm 001";
        std::filesystem::create_directories(prog_dir, ec);
        if (ec) {
            std::cerr << "Failed to create wrapped export directory: " << ec.message() << "\n";
            return 1;
        }
        std::filesystem::permissions(stem_dir,
                                     std::filesystem::perms::owner_all | std::filesystem::perms::group_read |
                                         std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
                                         std::filesystem::perms::others_exec,
                                     std::filesystem::perm_options::replace, ec);
        if (ec) {
            std::cerr << "Failed to set wrapped export directory permissions: " << ec.message() << "\n";
            return 1;
        }
        std::ofstream out(prog_dir / ("Pgm 001." + dest_fmt), std::ios::binary);
        out << "source=" << source_fmt << "\ndest=" << dest_fmt << "\nwrapped=1\n";
        if (!out) {
            std::cerr << "Failed to write wrapped export output file\n";
            return 1;
        }
    } else {
        std::ofstream out(dest_dir / ("exported." + dest_fmt), std::ios::binary);
        out << "source=" << source_fmt << "\ndest=" << dest_fmt << "\ninputs=" << (positional.size() - 1U) << "\n";
    }

    if (machine_progress) {
        std::cerr << "CWM_PROGRESS pct=100 phase=done detail=\n" << std::flush;
    }
    std::cout << "ConvertWithMoss " << version << "\nFinished.\n";
    return 0;
}

} // namespace

int main(int argc, char **argv) {
#if defined(_WIN32)
    (void)_setmode(_fileno(stdout), _O_BINARY);
    (void)_setmode(_fileno(stderr), _O_BINARY);
#endif
    if (get_env("AXK_FAKE_CWM_MODE").value_or("") == "1")
        return run_fake_cwm(argc, argv);

    if (argc >= 2) {
        const std::string_view cmd{argv[1]};
        if (cmd == "--echo-args") {
            for (int i = 2; i < argc; ++i)
                std::cout << argv[i] << "\n";
            return 0;
        }
        if (cmd == "--env" && argc >= 3) {
            const auto val = get_env(argv[2]);
            std::cout << (val ? *val : "<UNSET>") << "\n";
            return 0;
        }
        if (cmd == "--stderr-lines") {
            std::cerr << "CWM_PROGRESS pct=0 phase=start detail=begin\n" << std::flush;
            std::cerr << "CWM_PROGRESS pct=50 phase=sample detail=kick.wav\n" << std::flush;
            std::cerr << "CWM_PROGRESS pct=100 phase=done detail=\n" << std::flush;
            std::cout << "done\n";
            return 0;
        }
        if (cmd == "--flood" && argc >= 3) {
            const auto total = static_cast<std::size_t>(std::stoull(argv[2]));
            const std::string block(4096U, 'A');
            const std::string err_block(4096U, 'E');
            std::size_t written = 0;
            while (written < total) {
                const auto step = std::min(block.size(), total - written);
                std::cout.write(block.data(), static_cast<std::streamsize>(step));
                std::cerr.write(err_block.data(), static_cast<std::streamsize>(step));
                written += step;
            }
            return 0;
        }
        if (cmd == "--sleep-ms" && argc >= 3) {
            std::this_thread::sleep_for(std::chrono::milliseconds{std::stoi(argv[2])});
            std::cout << "awake\n";
            return 0;
        }
        if (cmd == "--exit-code" && argc >= 3) {
            return std::stoi(argv[2]);
        }
        if (cmd == "--cwd") {
            std::cout << std::filesystem::current_path().string() << "\n";
            return 0;
        }
    }
    return 2;
}
