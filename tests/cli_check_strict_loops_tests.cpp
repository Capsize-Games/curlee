// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// `curlee check --strict-loops` / `curlee build`'s runtime bounds guard:
// the write-access shapes, plus a correctly-invariant loop that needs
// neither. Read-access, nested-loop and loop-CONDITION shapes are in
// cli_check_strict_loops_condition_tests.cpp (kept separate to stay under
// the project's file-size limit).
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

static CapturedRun run_cli_capture(const std::vector<std::string>& args_in)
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
    result.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    result.out = captured_out.str();
    result.err = captured_err.str();
    return result;
}

static void expect_contains(const std::string& haystack,
                            const std::string& needle, const std::string& what)
{
    if (haystack.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle + "'\n---\n" +
            haystack + "\n---");
    }
}

static void expect_not_contains(const std::string& haystack,
                                const std::string& needle,
                                const std::string& what)
{
    if (haystack.find(needle) != std::string::npos)
    {
        fail("expected " + what + " NOT to contain '" + needle + "'\n---\n" +
            haystack + "\n---");
    }
}

static void write_file(const fs::path& path, const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string() + ": " +
            ec.message());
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
           ("curlee_cli_strict_loops_" + name + "_" + std::to_string(pid));
}

// The ticket's motivating example: a `while` loop with no invariant, whose
// condition (`i < 100`) outruns the array's length (8). `check` accepts it
// (the single-pass check only sees the loop-entry state), but the write
// `q[i] = 1;` is not proven sound for every iteration.
static const char* kUnguardedLoop =
    "fn main() -> Int {\n"
    "  let q: [Int; 8] = [0; 8];\n"
    "  let i: Int = 0;\n"
    "  while (i < 100) { q[i] = 1; i = i + 1; }\n"
    "  return 0;\n"
    "}\n";

// The same loop with a correct, bounded invariant: the write is proven sound
// for every iteration and needs no runtime guard.
static const char* kInvariantLoop =
    "fn main() -> Int {\n"
    "  let q: [Int; 8] = [0; 8];\n"
    "  let i: Int = 0;\n"
    "  while (i < 8)\n"
    "    [ invariant i >= 0 && i <= 8;\n"
    "      decreases 8 - i; ]\n"
    "  {\n"
    "    q[i] = 1;\n"
    "    i = i + 1;\n"
    "  }\n"
    "  return 0;\n"
    "}\n";

int main()
{
    // `check` (default): the unguarded write loop still passes.
    // --strict-loops rejects it, naming the exact access.
    {
        const fs::path dir = test_dir("write");
        write_file(dir / "t.curlee", kUnguardedLoop);

        const auto plain =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (plain.rc != 0)
        {
            fail("expected plain check to pass for the unguarded write "
                "loop:\n" +
                plain.err);
        }

        const auto strict = run_cli_capture(
            {"curlee", "check", "--strict-loops",
            (dir / "t.curlee").string()});
        if (strict.rc != 1)
        {
            fail("expected --strict-loops to fail for the unguarded write "
                "loop");
        }
        expect_contains(strict.err,
                        "not proven in bounds for every loop iteration",
                        "stderr");
        expect_contains(strict.err, "q[i]", "stderr");
    }

    // A correct invariant needs no strict-loops rejection.
    {
        const fs::path dir = test_dir("invariant");
        write_file(dir / "t.curlee", kInvariantLoop);

        const auto strict = run_cli_capture(
            {"curlee", "check", "--strict-loops",
            (dir / "t.curlee").string()});
        if (strict.rc != 0)
        {
            fail("expected --strict-loops to pass for the "
                "invariant-covered loop:\n" +
                strict.err);
        }
    }

    // `build`: the unguarded write gets a runtime guard before the store;
    // the invariant-covered version gets none.
    {
        const fs::path dir = test_dir("build_write");
        write_file(dir / "t.curlee", kUnguardedLoop);

        const auto built = run_cli_capture(
            {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
        if (built.rc != 0)
        {
            fail("expected build to succeed for the unguarded write "
                "loop:\n" +
                built.err);
        }
        expect_contains(built.out, "curlee_bounds_guard(i,", "generated C");
        const auto guard_pos = built.out.find("curlee_bounds_guard(i,");
        const auto store_pos = built.out.find("] = 1;");
        if (guard_pos == std::string::npos || store_pos == std::string::npos ||
            guard_pos >= store_pos)
        {
            fail("expected the guard to appear before the store in "
                "generated C:\n" +
                built.out);
        }
    }
    {
        const fs::path dir = test_dir("build_invariant");
        write_file(dir / "t.curlee", kInvariantLoop);

        const auto built = run_cli_capture(
            {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
        if (built.rc != 0)
        {
            fail("expected build to succeed for the invariant-covered "
                "loop:\n" +
                built.err);
        }
        expect_not_contains(built.out, "curlee_bounds_guard", "generated C");
        expect_not_contains(built.out, "curlee_panic", "generated C");
    }

    return 0;
}
