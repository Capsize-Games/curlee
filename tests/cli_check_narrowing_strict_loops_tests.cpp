// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// `curlee check --strict-loops` / `curlee build`'s runtime narrowing
// guard for U8: a loop-carried value stored into an unsigned array
// element with no invariant is not proven in range for every iteration,
// exactly like cli_check_strict_loops_tests.cpp's array-bounds case — but
// for the narrowing-store obligation instead. The index is a
// compile-time literal (`t[0]`) in every program here so the
// array-bounds obligation (already covered by
// cli_check_strict_loops_tests.cpp) never fires alongside it, keeping
// each diagnostic isolated to the one obligation under test. U64's own
// shape (curlee_nonneg_guard instead of curlee_bounds_guard) is in
// cli_check_narrowing_strict_loops_u64_tests.cpp, kept separate to stay
// under the project's file-size limit.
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
           ("curlee_cli_narrowing_loops_" + name + "_" + std::to_string(pid));
}

// A loop-carried `v` with no invariant: the single-pass check only sees
// `v == 0` at loop entry (in range), so it is not a general proof that
// `v` stays in `0..255` on every later iteration.
static const char* kU8LoopUnguarded =
    "fn main() -> Int {\n"
    "  let t: [U8; 8] = [0; 8];\n"
    "  let i: Int = 0;\n"
    "  let v: Int = 0;\n"
    "  while (i < 8) { t[0] = v; v = v + 1; i = i + 1; }\n"
    "  return 0;\n"
    "}\n";

// The same loop with an invariant tying `v` to `i`: the store is proven
// sound for every iteration and needs no runtime guard.
static const char* kU8LoopInvariant =
    "fn main() -> Int {\n"
    "  let t: [U8; 8] = [0; 8];\n"
    "  let i: Int = 0;\n"
    "  let v: Int = 0;\n"
    "  while (i < 8)\n"
    "    [ invariant i >= 0 && i <= 8 && v == i;\n"
    "      decreases 8 - i; ]\n"
    "  {\n"
    "    t[0] = v;\n"
    "    v = v + 1;\n"
    "    i = i + 1;\n"
    "  }\n"
    "  return 0;\n"
    "}\n";

int main()
{
    // `check` (default): the unguarded loop-carried U8 store still
    // passes. --strict-loops rejects it, naming the exact store.
    {
        const fs::path dir = test_dir("u8_write");
        write_file(dir / "t.curlee", kU8LoopUnguarded);

        const auto plain =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (plain.rc != 0)
        {
            fail("expected plain check to pass for the unguarded U8 "
                "loop store:\n" +
                plain.err);
        }

        const auto strict = run_cli_capture(
            {"curlee", "check", "--strict-loops",
            (dir / "t.curlee").string()});
        if (strict.rc != 1)
        {
            fail("expected --strict-loops to fail for the unguarded U8 "
                "loop store");
        }
        expect_contains(
            strict.err,
            "narrowing store is not proven in range for every loop "
            "iteration",
            "stderr");
        expect_contains(strict.err, "t[0]", "stderr");
    }

    // A correct invariant needs no strict-loops rejection.
    {
        const fs::path dir = test_dir("u8_invariant");
        write_file(dir / "t.curlee", kU8LoopInvariant);

        const auto strict = run_cli_capture(
            {"curlee", "check", "--strict-loops",
            (dir / "t.curlee").string()});
        if (strict.rc != 0)
        {
            fail("expected --strict-loops to pass for the "
                "invariant-covered U8 loop store:\n" +
                strict.err);
        }
    }

    // `build`: the unguarded U8 loop store gets a runtime range guard
    // before the store; the invariant-covered version gets none.
    {
        const fs::path dir = test_dir("u8_build_write");
        write_file(dir / "t.curlee", kU8LoopUnguarded);

        const auto built = run_cli_capture(
            {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
        if (built.rc != 0)
        {
            fail("expected build to succeed for the unguarded U8 loop "
                "store:\n" +
                built.err);
        }
        expect_contains(built.out, "curlee_bounds_guard(v, 256,",
                        "generated C");
        const auto guard_pos = built.out.find("curlee_bounds_guard(v, 256,");
        const auto store_pos = built.out.find("t[0] = curlee_bounds_guard");
        if (guard_pos == std::string::npos || store_pos == std::string::npos)
        {
            fail("expected the guard to wrap the stored value in "
                "generated C:\n" +
                built.out);
        }
    }
    {
        const fs::path dir = test_dir("u8_build_invariant");
        write_file(dir / "t.curlee", kU8LoopInvariant);

        const auto built = run_cli_capture(
            {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
        if (built.rc != 0)
        {
            fail("expected build to succeed for the invariant-covered "
                "U8 loop store:\n" +
                built.err);
        }
        expect_not_contains(built.out, "curlee_bounds_guard", "generated C");
        expect_not_contains(built.out, "curlee_panic", "generated C");
    }

    return 0;
}
