// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// U64's narrowing-store obligation checks `v >= 0` only — never an upper
// bound. Split out from cli_check_narrowing_tests.cpp (U8's obligation)
// to stay under the project's file-size limit.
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
           ("curlee_cli_narrowing_u64_" + name + "_" + std::to_string(pid));
}

// U64's obligation checks `v >= 0` only (no upper bound is ever provable
// for Z3's unbounded Int), so an unconstrained Int is rejected purely on
// the non-negativity half of the obligation.
static const char* kU64Unconstrained =
    "fn f(v: Int) -> Int {\n"
    "  let t: [U64; 4] = [0; 4];\n"
    "  t[0] = v;\n"
    "  return 0;\n"
    "}\n"
    "fn main() -> Int { return f(5); }\n";

// A U64 store proven non-negative passes with no upper-bound obligation
// attempted at all — accepting a value that could never fit U32 (used
// here only to prove the *proof*, not the print path, accepts it; U64
// has no arithmetic/print path at all — issue #277).
static const char* kU64NonnegProven =
    "fn f(v: Int) -> Int\n"
    "  [ requires 0 <= v; ]\n"
    "{\n"
    "  let t: [U64; 4] = [0; 4];\n"
    "  t[0] = v;\n"
    "  return 0;\n"
    "}\n"
    "fn main() -> Int { return f(9000000000000000000); }\n";

int main()
{
    // `check` fails: the U64 store is not proven non-negative.
    {
        const fs::path dir = test_dir("wrong");
        write_file(dir / "t.curlee", kU64Unconstrained);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 1)
        {
            fail("expected check to fail for an unconstrained U64 store");
        }
        expect_contains(
            checked.err,
            "narrowing store out of range for 't' (U64, must be non-negative)",
            "stderr");
    }

    // `check` passes once non-negativity is proven; no upper bound is
    // ever attempted, so an otherwise-unrepresentable-as-U32 value is
    // accepted; `build` emits no runtime guard (fully proven, no loop).
    {
        const fs::path dir = test_dir("right");
        write_file(dir / "t.curlee", kU64NonnegProven);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for a nonneg-proven U64 store:\n" +
                checked.err);
        }

        const auto built = run_cli_capture(
            {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
        if (built.rc != 0)
        {
            fail("expected build to succeed for a nonneg-proven U64 "
                "store:\n" +
                built.err);
        }
        expect_not_contains(built.out, "curlee_nonneg_guard", "generated C");
        expect_not_contains(built.out, "curlee_panic", "generated C");
    }

    return 0;
}
