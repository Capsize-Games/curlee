// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// `curlee build`'s runtime narrowing guard for a loop-carried U64 store:
// curlee_nonneg_guard, not curlee_bounds_guard (U64's obligation has no
// upper bound to reuse curlee_bounds_guard's `len` trick for). Split out
// from cli_check_narrowing_strict_loops_tests.cpp (U8's shape) to stay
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
           ("curlee_cli_narrowing_loops_u64_" + name + "_" +
            std::to_string(pid));
}

// Same loop-carried shape as the U8 case, U64 element: a compile-time
// literal index (`t[0]`) keeps the array-bounds obligation out of it.
static const char* kU64LoopUnguarded =
    "fn main() -> Int {\n"
    "  let t: [U64; 8] = [0; 8];\n"
    "  let i: Int = 0;\n"
    "  let v: Int = 0;\n"
    "  while (i < 8) { t[0] = v; v = v + 1; i = i + 1; }\n"
    "  return 0;\n"
    "}\n";

int main()
{
    const fs::path dir = test_dir("write");
    write_file(dir / "t.curlee", kU64LoopUnguarded);

    const auto strict = run_cli_capture(
        {"curlee", "check", "--strict-loops", (dir / "t.curlee").string()});
    if (strict.rc != 1)
    {
        fail("expected --strict-loops to fail for the unguarded U64 "
            "loop store");
    }
    expect_contains(
        strict.err,
        "narrowing store is not proven in range for every loop iteration",
        "stderr");

    const auto built = run_cli_capture(
        {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
    if (built.rc != 0)
    {
        fail("expected build to succeed for the unguarded U64 loop "
            "store:\n" +
            built.err);
    }
    expect_contains(built.out, "curlee_nonneg_guard(v,", "generated C");
    expect_not_contains(built.out, "curlee_bounds_guard(v,", "generated C");

    return 0;
}
