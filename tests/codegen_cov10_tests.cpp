// SPDX-License-Identifier: Apache-2.0
#include <curlee/cli/cli.h>
#include <curlee/codegen/codegen.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include "../src/codegen/codegen_helpers.h"
#include <cstdlib>
#include <chrono>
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

static int run_cli(const std::vector<std::string>& argv_storage,
                   std::string& out,
                   std::string& err)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args = argv_storage;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }

    const int rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static void check_cli_gap_build_shapes_p3()
{
    const fs::path dir = fs::temp_directory_path() /
        "curlee_gap_build_shapes_cov10";
    fs::remove_all(dir);
    fs::create_directories(dir / "lib");
    // A nested same-path-different-alias import is kept, not deduplicated.
    {
        {
            std::ofstream source(dir / "lib" / "c.curlee", std::ios::binary);
            source << "fn val() -> Int {\n  return 7;\n}\n";
        }
        {
            std::ofstream source(dir / "lib" / "a.curlee", std::ios::binary);
            source << "import lib.c as cc;\nfn f() -> Int {\n  return 1;\n}\n";
        }
        {
            std::ofstream source(dir / "alias_main.curlee", std::ios::binary);
            source << "import lib.c;\nimport lib.a;\nfn main() -> Int {\n"
                      "  return lib.a.f() + lib.c.val();\n}\n";
        }
        std::string out;
        std::string err;
        const int rc =
            run_cli({"curlee", "check",
                     (dir / "alias_main.curlee").string()}, out,
                               err);
        if (rc != 0)
        {
            fail("expected the aliased-import check to succeed; "
                 "stderr=" +
                 err);
        }
    }

    fs::remove_all(dir);
}

int main()
{
    check_cli_gap_build_shapes_p3();
    std::cout << "codegen_cov10_tests: all passed\n";
    return 0;
}
