// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// A store into an unsigned array element (`U8`/`U16`/`U32`/`U64`) is a
// proof obligation: `0 <= v` (and, except for U64, `v <= max`). This
// covers the ticket's own two confirming programs: an unconstrained Int
// stored into a `[U8; N]` element, and the same shape proven in range.
// U64's own special case (no upper bound at all) is in
// cli_check_narrowing_u64_tests.cpp, kept separate to stay under the
// project's file-size limit. The sign/width cross-check against the VM
// and compiled C lives in scripts/verify_narrowing.sh; unproven-in-a-loop
// shapes are in cli_check_narrowing_strict_loops_tests.cpp.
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
           ("curlee_cli_narrowing_" + name + "_" + std::to_string(pid));
}

// The ticket's motivating example: storing an unconstrained `Int` into a
// `[U8; N]` element used to truncate silently at runtime with no proof
// obligation. `+ 0` forces the read-back to widen to `Int` (U8 widens,
// issue #274) so the function can return it.
static const char* kU8Unconstrained =
    "fn f(v: Int) -> Int {\n"
    "  let t: [U8; 4] = [0; 4];\n"
    "  t[0] = v;\n"
    "  return t[0] + 0;\n"
    "}\n"
    "fn main() -> Int { return f(300); }\n";

// The same shape with the store guarded by a proven range: the verifier
// and the runtime now agree, and no runtime guard is needed at all since
// the store is proven, not merely unproven-in-a-loop.
static const char* kU8ProvenInRange =
    "fn f(v: Int) -> Int\n"
    "  [ requires 0 <= v && v <= 255; ]\n"
    "{\n"
    "  let t: [U8; 4] = [0; 4];\n"
    "  t[0] = v;\n"
    "  return t[0] + 0;\n"
    "}\n"
    "fn main() -> Int { return f(200); }\n";

int main()
{
    // `check` fails: the U8 store is not proven in `0..255`.
    {
        const fs::path dir = test_dir("u8_wrong");
        write_file(dir / "t.curlee", kU8Unconstrained);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 1)
        {
            fail("expected check to fail for an unconstrained U8 store");
        }
        expect_contains(checked.err,
                        "narrowing store out of range for 't' (U8, max 255)",
                        "stderr");
    }

    // `check` passes for the range-guarded store; `run` agrees on the
    // stored value; `build` emits no runtime guard (fully proven, no
    // loop involved).
    {
        const fs::path dir = test_dir("u8_right");
        write_file(dir / "t.curlee", kU8ProvenInRange);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 0)
        {
            fail("expected check to pass for a range-proven U8 store:\n" +
                checked.err);
        }

        const auto ran =
            run_cli_capture({"curlee", "run", (dir / "t.curlee").string()});
        if (ran.rc != 0)
        {
            fail("expected run to succeed for a range-proven U8 store:\n" +
                ran.err);
        }
        expect_contains(ran.out, "result 200", "stdout");

        const auto built = run_cli_capture(
            {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
        if (built.rc != 0)
        {
            fail("expected build to succeed for a range-proven U8 store:\n" +
                built.err);
        }
        expect_not_contains(built.out, "curlee_bounds_guard", "generated C");
        expect_not_contains(built.out, "curlee_panic", "generated C");
    }

    return 0;
}
