// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "simulation_cli.hpp"

#include <iostream>
#include <string_view>

int main(int argc, char** argv)
{
    if (argc > 1 && std::string_view(argv[1]) == "simulate") {
        return run_simulation_cli({argv + 2, static_cast<std::size_t>(argc - 2)});
    }
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << "Local numerical runtime. See s7runtime simulate --help.\n";
        return 0;
    }
    std::cerr << "Usage: s7runtime simulate --help\n";
    return 1;
}
