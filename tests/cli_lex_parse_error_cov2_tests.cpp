// SPDX-License-Identifier: Apache-2.0
//
// Coverage for run/check argument validation: the gfx.window grant
// hint, the missing-main diagnostic, malformed --fuel values, and
// malformed --define values.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

[[noreturn]] static void die(std::string_view message)
{
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

struct RunResult
{
    int code = 0;
    std::string out;
    std::string err;
};

static fs::path write_fixture(unsigned long pid,
                              std::string_view stem,
                              std::string_view source_text)
{
    const fs::path parent = fs::temp_directory_path() / "curlee_cli_tests_cli_lex_parse_error_cov2";
    std::error_code ec;
    fs::create_directories(parent, ec);
    if (ec)
    {
        die("failed to create temp directory");
    }

    const fs::path file =
        parent / (std::string(stem) + "_" + std::to_string(pid) + ".curlee");
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        die("failed to open fixture file");
    }
    output << source_text;
    if (!output.good())
    {
        die("failed to write fixture file");
    }
    return file;
}

static RunResult invoke(std::initializer_list<std::string> args_in)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;
    std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args(args_in);
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (std::string& arg : args)
    {
        argv.push_back(arg.data());
    }

    RunResult run;
    run.code =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    run.out = captured_out.str();
    run.err = captured_err.str();
    return run;
}

static void require_contains(const std::string& text,
                             std::string_view needle)
{
    if (text.find(needle) != std::string::npos)
    {
        return;
    }
    die("expected output to contain required text");
}

static void require_empty(const std::string& text,
                          std::string_view label)
{
    if (text.empty())
    {
        return;
    }
    die("expected empty " + std::string(label));
}

static void check_graphics_window_grant_hint(unsigned long pid)
{
    // run: `--graphics window` without the gfx.window capability is
    // rejected before any backend starts, naming the grant flag.
    {
        const fs::path path = write_fixture(
            pid,
            "graphics_window_no_cap",
            "fn main() -> Int {\n  return 0;\n}\n");
        const RunResult run =
            invoke({"curlee", "run", "--graphics", "window",
                    path.string()});
        if (run.code == 0)
        {
            die("expected error exit code for ungranted gfx.window");
        }
        require_empty(run.out, "stdout");
        require_contains(run.err, "capability not granted: gfx.window");
        require_contains(run.err, "--cap gfx.window");
    }
}

static void check_missing_main_and_bad_options(unsigned long pid)
{
    // run: a file without `main` fails with the entry-point diagnostic.
    {
        const fs::path path = write_fixture(
            pid,
            "run_no_main",
            "fn foo() -> Int {\n  return 1;\n}\n");
        const RunResult run = invoke({"curlee", "run", path.string()});
        if (run.code == 0)
        {
            die("expected error exit code for missing main");
        }
        require_empty(run.out, "stdout");
        require_contains(run.err, "no entry function 'main' found");
    }

    // run: a malformed --fuel value is rejected with usage.
    {
        const fs::path path = write_fixture(
            pid,
            "run_bad_fuel",
            "fn main() -> Int {\n  return 0;\n}\n");
        const RunResult run =
            invoke({"curlee", "run", "--fuel", "10x", path.string()});
        if (run.code == 0)
        {
            die("expected error exit code for malformed --fuel");
        }
        require_contains(run.err,
                         "expected non-negative integer for --fuel");
    }

    // check: malformed --define values are rejected before verification.
    {
        const fs::path path = write_fixture(
            pid,
            "check_bad_define",
            "fn main() -> Int {\n  return 0;\n}\n");
        for (const char* raw : {"9x=1", "=1", "N=", "N=0x"})
        {
            const RunResult run = invoke(
                {"curlee", "check", "--define", raw, path.string()});
            if (run.code == 0)
            {
                die(std::string("expected error for --define ") + raw);
            }
            require_contains(run.err, "invalid --define");
        }
    }
}

int main()
{
    const auto pid = static_cast<unsigned long>(::getpid());
    check_graphics_window_grant_hint(pid);
    check_missing_main_and_bad_options(pid);
    std::cout << "OK\n";
    return 0;
}
