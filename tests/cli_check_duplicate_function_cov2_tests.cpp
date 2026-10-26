// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for duplicate-const detection: an entry const colliding
// with an imported const is rejected with both declaration sites.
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

static void expect_empty(const std::string& s, const std::string& what)
{
    if (!s.empty())
    {
        fail("expected " + what + " to be empty\n---\n" + s + "\n---");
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

static void check_entry_const_import_collision()
{
    // check: entry const colliding with an imported const.
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir = fs::temp_directory_path() /
                             ("curlee_cli_dup_local_const_" +
                              std::to_string(pid));

        write_file(dir / "a.curlee", "const DUP: Int = 2;\n");
        write_file(dir / "entry.curlee",
                   "import a;\n\nconst DUP: Int = 1;\n\n"
                   "fn main() -> Int {\n"
                   "  return 0;\n}\n");

        const auto run = run_cli_capture(
            {"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc != 1)
        {
            fail("expected error exit code for entry const "
                 "colliding with import");
        }

        expect_empty(run.out, "stdout");
        expect_contains(run.err,
                        "duplicate const across modules: 'DUP'",
                        "stderr");
        expect_contains(run.err, "first declared in", "stderr");
        expect_contains(run.err, "also declared in", "stderr");
    }
}

int main()
{
    check_entry_const_import_collision();
    std::cout << "OK\n";
    return 0;
}
