// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for strict-loops-adjacent check shapes: a String `let`
// inside a loop body still passes plain `check`, and a mutual
// fuel-bounded recursion cycle fails with the bounded-fuel
// diagnostic.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

static CapturedRun
run_cli_capture(const std::vector<std::string>& args_in)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args = args_in;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }

    CapturedRun result;
    result.rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    result.out = captured_out.str();
    result.err = captured_err.str();
    return result;
}

static void expect_contains(const std::string& haystack,
                            const std::string& needle,
                            const std::string& what)
{
    if (haystack.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle +
             "'\n---\n" + haystack + "\n---");
    }
}

static void write_file(const fs::path& path,
                       const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string() +
             ": " + ec.message());
    }

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        fail("failed to open file: " + path.string());
    }

    f << contents;
    if (!f)
    {
        fail("failed to write file: " + path.string());
    }
}

static fs::path test_dir(const std::string& name)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    return fs::temp_directory_path() /
           ("curlee_cli_strict_loops_" + name + "_" +
            std::to_string(pid));
}

// A String `let` in a loop body: collecting the body's assigned names
// walks the String initializer through for_each_subexpr (ast_walk
// coverage for the leaf-node arm), and the value itself needs no solver
// carrier, so plain `check` still passes.
static const char* kStringInLoop =
    "fn main() -> Int {\n"
    "  let i: Int = 0;\n"
    "  while (i < 10) {\n"
    "    let s: String = \"hi\";\n"
    "    i = i + 1;\n"
    "  }\n"
    "  return i;\n"
    "}\n";

// Mutually recursive functions with fuel bounds: computing a's static
// cost walks the fuel graph a -> b -> a, and the root closes the cycle,
// so `check` reports the bounded-fuel recursion diagnostic.
static const char* kMutualFuelCycle =
    "fn a() -> Int [ fuel 100; ] {\n"
    "  return b();\n"
    "}\n"
    "fn b() -> Int [ fuel 100; ] {\n"
    "  return a();\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return 0;\n"
    "}\n";

static void check_string_let_in_loop()
{
    // A String `let` in the body still passes `check`.
    {
        const fs::path dir = test_dir("string_in_loop");
        write_file(dir / "t.curlee", kStringInLoop);

        const auto checked = run_cli_capture(
            {"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for the String-in-loop "
                 "program:\n" + checked.err);
        }
    }
}

static void check_mutual_fuel_cycle()
{
    // A mutual-recursion fuel cycle fails `check` with the bounded-fuel
    // recursion diagnostic.
    {
        const fs::path dir = test_dir("mutual_fuel_cycle");
        write_file(dir / "t.curlee", kMutualFuelCycle);

        const auto checked = run_cli_capture(
            {"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 1)
        {
            fail("expected check to fail for the mutual fuel cycle");
        }
        expect_contains(checked.err,
                        "recursive call: fuel cost is not bounded",
                        "stderr");
    }
}

int main()
{
    check_string_let_in_loop();
    check_mutual_fuel_cycle();
    std::cout << "OK\n";
    return 0;
}
