// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// write_file_atomically: replacement, and on Windows the retry while another
// process briefly holds the target open (GitHub issue #30).
//
// With --utf8-argument <name>: a command-line argument outside the ANSI code
// page reaches main() as UTF-8 and names the same file through a narrow
// stream and std::filesystem, as on Linux (GitHub issue #29: on Windows this
// needs the executable's activeCodePage manifest).
#include "s7/platform.hpp"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
std::string read(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// "S7 тест ü 测试": Cyrillic, Latin-1 and CJK, never all in one ANSI code page.
constexpr char8_t expected_argument[] = u8"S7 \u0442\u0435\u0441\u0442 \u00fc \u6d4b\u8bd5";

int check_utf8_argument(const std::string& argument, const fs::path& work)
{
    const std::string expected(reinterpret_cast<const char*>(expected_argument));
    if (argument != expected) {
        std::cerr << "argument arrived as " << argument.size() << " bytes, not the UTF-8 of " << expected << "\n";
        return 1;
    }
    const auto directory = work / fs::path(argument);   // narrow-to-path conversion
    fs::create_directories(directory);
    std::ofstream(argument + "/" + argument + ".txt") << "narrow";   // narrow stream, relative to work
    std::size_t matches = 0;
    for (const auto& entry : fs::directory_iterator(directory))
        matches += entry.path().filename().u8string() == std::u8string(expected_argument) + u8".txt";
    if (matches != 1 || read(directory / fs::path(expected_argument).concat(".txt")) != "narrow") {
        std::cerr << "the narrow stream and std::filesystem named different files\n";
        return 1;
    }
    std::cout << "platform: UTF-8 arguments passed\n";
    return 0;
}
} // namespace

int main(int argc, char** argv)
{
    const auto work = fs::temp_directory_path() / ("s7core-platform-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(work);
    if (argc == 3 && std::string(argv[1]) == "--utf8-argument") {
        fs::current_path(work);
        const int status = check_utf8_argument(argv[2], work);
        fs::current_path(work.parent_path());
        fs::remove_all(work);
        return status;
    }
    const auto target = work / "state.json";
    s7::platform::write_file_atomically(target, "first");
    s7::platform::write_file_atomically(target, "second");
    assert(read(target) == "second" && !fs::exists(fs::path(target).concat(".tmp")));

#if defined(_WIN32)
    // An open handle without FILE_SHARE_DELETE refuses the replacement, as a
    // scanner's handle does. Released within the retry limit: success.
    const auto hold = [&] {
        return ::CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                             nullptr);
    };
    {
        const HANDLE held = hold();
        assert(held != INVALID_HANDLE_VALUE);
        std::jthread release([held] { std::this_thread::sleep_for(200ms); ::CloseHandle(held); });
        const auto begin = std::chrono::steady_clock::now();
        s7::platform::write_file_atomically(target, "third");
        assert(std::chrono::steady_clock::now() - begin >= 150ms);
        assert(read(target) == "third");
    }
    {   // Held past the limit: the error is reported and the temporary file removed.
        const HANDLE held = hold();
        assert(held != INVALID_HANDLE_VALUE);
        bool threw = false;
        try {
            s7::platform::write_file_atomically(target, "fourth");
        } catch (const std::system_error&) {
            threw = true;
        }
        ::CloseHandle(held);
        assert(threw && read(target) == "third" && !fs::exists(fs::path(target).concat(".tmp")));
    }
#endif
    fs::remove_all(work);
    std::cout << "platform: atomic replacement passed\n";
    return 0;
}
