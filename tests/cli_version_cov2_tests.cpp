// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for the short help flag: `curlee build -h` prints usage
// on stdout and exits 0.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void check_build_short_help_flag()
{
    // `curlee build -h` is the short help flag: usage on stdout,
    // exit 0.
    {
        std::ostringstream help_captured;
        auto* help_buf = std::cout.rdbuf(help_captured.rdbuf());

        std::vector<std::string> help_argv_storage =
            {"curlee", "build", "-h"};
        std::vector<char*> help_argv;
        help_argv.reserve(help_argv_storage.size());
        for (auto& s : help_argv_storage)
        {
            help_argv.push_back(s.data());
        }

        const int help_rc = curlee::cli::run(
            static_cast<int>(help_argv.size()), help_argv.data());
        std::cout.rdbuf(help_buf);

        if (help_rc != 0)
        {
            fail("expected build -h to exit 0");
        }
        if (help_captured.str().find("curlee build") ==
            std::string::npos)
        {
            fail("expected build usage from build -h");
        }
    }
}

int main()
{
    check_build_short_help_flag();
    std::cout << "OK\n";
    return 0;
}
