// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Guards the vendored-Z3 FetchContent fallback (GitHub issue #247):
// the pin must track a known upstream tag, the clone must stay
// shallow so configure does not fetch all of Z3's history, and no
// stale Z3 option may linger after an upstream rename/removal.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static std::string slurp(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        fail("cannot open " + path.string());
    }
    std::ostringstream body;
    body << in.rdbuf();
    return body.str();
}

static void expect_has(const std::string& body,
                       const std::string& needle,
                       const std::string& what)
{
    if (body.find(needle) == std::string::npos)
    {
        fail("expected " + what + " (missing: " + needle + ")");
    }
}

static void expect_absent(const std::string& body,
                          const std::string& needle,
                          const std::string& what)
{
    if (body.find(needle) != std::string::npos)
    {
        fail("expected no " + what + " (found: " + needle + ")");
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: vendored_z3_pin_tests <source-dir>\n";
        return 2;
    }
    const std::string body = slurp(fs::path(argv[1]) / "CMakeLists.txt");

    // Happy path: the live vendored declaration.
    expect_has(body, "GIT_TAG z3-5.4.1", "vendored Z3 pin");
    expect_has(body, "GIT_SHALLOW TRUE", "shallow vendored clone");
    expect_has(body, "Z3_INCLUDE_GIT_HASH OFF", "git-hash probe opt-out");
    expect_has(body,
               "Z3_INCLUDE_GIT_DESCRIBE OFF",
               "git-describe probe opt-out");
    expect_has(body,
               "FetchContent_MakeAvailable(z3)",
               "vendored Z3 materialization");
    expect_has(body, "Z3::Z3", "Z3::Z3 consumer alias");

    // Sad path guards: stale pins and options must not come back.
    expect_absent(body, "z3-4.12.5", "retired 4.12.5 pin");
    expect_absent(body, "z3-5.1.0", "superseded 5.1.0 pin");
    expect_absent(body,
                  "Z3_BUILD_DOTNET_BINDINGS",
                  "option removed upstream in Z3 5.x");
    expect_absent(body,
                  "Z3_BUILD_JAVA_BINDINGS",
                  "option removed upstream in Z3 5.x");

    std::cout << "OK\n";
    return 0;
}
