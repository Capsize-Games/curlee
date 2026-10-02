// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// `/`/`%` truncate toward zero (C11 6.5.5), matching the VM and codegen —
// not Z3's own Euclidean div/mod. The sign-combination table cross-checking
// the verifier against the VM and compiled C lives in
// scripts/verify_trunc_divmod.sh; this file covers the ticket's own two
// programs plus a non-negative case that must stay provable.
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
           ("curlee_cli_trunc_divmod_" + name + "_" + std::to_string(pid));
}

// The ticket's motivating example: Z3's Euclidean `%` used to prove
// `v % 16 == 15` for `v == -1`, but the VM/codegen truncate, so `v % 16`
// is actually -1 at runtime. A proven contract that is false at runtime.
static const char* kWrongContract =
    "fn f(v: Int) -> Int\n"
    "  [ requires v == 0 - 1; ensures result == 15; ]\n"
    "{\n"
    "  return v % 16;\n"
    "}\n"
    "fn main() -> Int { return f(0 - 1); }\n";

// The same function with the contract stating the TRUNCATING result: the
// verifier and the runtime now agree.
static const char* kRightContract =
    "fn f(v: Int) -> Int\n"
    "  [ requires v == 0 - 1; ensures result == 0 - 1; ]\n"
    "{\n"
    "  return v % 16;\n"
    "}\n"
    "fn main() -> Int { return f(0 - 1); }\n";

// A non-negative-operand case: truncating and Euclidean modulo agree
// whenever both operands are non-negative, so this must stay provable
// exactly as before the fix (ticket requirement: "keep proofs about
// non-negative operands as provable as they are now").
static const char* kNonNegativeStillProvable =
    "fn f(a: Int, b: Int) -> Int\n"
    "  [ requires 0 <= a && 0 < b; ensures 0 <= result && result < b; ]\n"
    "{\n"
    "  return a % b;\n"
    "}\n"
    "fn main() -> Int { return f(17, 5); }\n";

int main()
{
    // `check` fails with a counterexample: the contract is false at runtime.
    {
        const fs::path dir = test_dir("wrong");
        write_file(dir / "t.curlee", kWrongContract);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 1)
        {
            fail("expected check to fail for the Euclidean-only contract");
        }
        expect_contains(checked.err, "ensures clause not satisfied", "stderr");
    }

    // `check` passes for the truncating-result contract, and `run` agrees.
    {
        const fs::path dir = test_dir("right");
        write_file(dir / "t.curlee", kRightContract);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for the truncating-result "
                "contract:\n" +
                checked.err);
        }

        const auto ran =
            run_cli_capture({"curlee", "run", (dir / "t.curlee").string()});
        if (ran.rc != 0)
        {
            fail("expected run to succeed for the truncating-result "
                "contract:\n" +
                ran.err);
        }
        expect_contains(ran.out, "result -1", "stdout");
    }

    // Non-negative operands: still provable (truncating == Euclidean here).
    {
        const fs::path dir = test_dir("nonneg");
        write_file(dir / "t.curlee", kNonNegativeStillProvable);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for the non-negative-operand "
                "case:\n" +
                checked.err);
        }
    }

    return 0;
}
