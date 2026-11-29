// SPDX-License-Identifier: Apache-2.0
//
// `curlee check --strict-overflow=<warn|error>` project mode (issue #355):
// every function is checked as if marked `strict_overflow`, with each
// operation whose 64-bit overflow cannot be disproved reported without
// failing (`warn`) or failing the check (`error`). The default gate is
// unchanged, and marked functions keep the hard error in every mode.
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
           ("curlee_cli_strict_overflow_" + name + "_" + std::to_string(pid));
}

static const char* kOverflowMessage =
    "possible integer overflow relies on unbounded arithmetic";

// Unbounded addition: accepted by the default gate (unbounded model),
// reported by the project mode.
static const char* kUnboundedAdd =
    "fn add(a: Int, b: Int) -> Int { return a + b; }\n"
    "fn main() -> Int { return add(1, 2); }\n";

// Every executed arithmetic shape the project mode checks: unary minus,
// `+`, `-`, `*`, `/`, `%` and lossless-shift `<<`.
static const char* kAllOps = "fn f(x: Int) -> Int {\n"
                             "  let a: Int = -x;\n"
                             "  let b: Int = x + x;\n"
                             "  let c: Int = x - 1;\n"
                             "  let d: Int = x * 2;\n"
                             "  let e: Int = x / 2;\n"
                             "  let g: Int = x % 7;\n"
                             "  let h: Int = x << 1;\n"
                             "  return b + c + d + e + g + a + h;\n"
                             "}\n"
                             "fn main() -> Int { return f(10); }\n";

// A discarded value still executes, so its arithmetic carries the same
// obligation under the project mode.
static const char* kDiscardedExpr = "fn f(x: Int) -> Int {\n"
                                    "  x + 1;\n"
                                    "  return x;\n"
                                    "}\n"
                                    "fn main() -> Int { return f(1); }\n";

// Proven-safe arithmetic: literals need no facts, and the bounded
// parameter cannot overflow, so no reliance is reported in any mode.
static const char* kProvenSafeLiterals =
    "fn main() -> Int { return 1 + 2; }\n";

static const char* kProvenSafeBounded =
    "fn f(x: Int) -> Int [ requires x >= 0 && x <= 10; ] {\n"
    "  return x + 1;\n"
    "}\n"
    "fn main() -> Int { return f(3); }\n";

// A marked function keeps the hard error in every mode.
static const char* kMarkedStrict = "fn f(x: Int) -> Int [ strict_overflow; ]\n"
                                   "{ return x + 1; }\n"
                                   "fn main() -> Int { return f(1); }\n";

// A statement-position phys dereference still discharges its own bounds
// obligation exactly once in the default mode (issue #340, slice 1): the
// project walk must not double-report it, and a read carries no
// arithmetic reliance of its own.
static const char* kPhysReadStmt = "static sbuf: [U8; 16] = [0; 16];\n"
                                   "fn main(pm: cap phys.mem) -> Int {\n"
                                   "  unsafe {\n"
                                   "    let addr: Int = addr_of(sbuf);\n"
                                   "    phys_read_u8(addr);\n"
                                   "    return 0;\n"
                                   "  }\n"
                                   "}\n";

int main()
{
    // Default gate: the unbounded addition passes with no report.
    {
        const fs::path dir = test_dir("default");
        write_file(dir / "t.curlee", kUnboundedAdd);

        const auto plain =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (plain.rc != 0)
        {
            fail("expected plain check to pass for unbounded addition:\n" +
                 plain.err);
        }
        expect_not_contains(plain.err, kOverflowMessage, "stderr");
    }

    // Warn mode reports the span without failing (`=` form).
    {
        const fs::path dir = test_dir("warn");
        write_file(dir / "t.curlee", kUnboundedAdd);

        const auto warned =
            run_cli_capture({"curlee", "check", "--strict-overflow=warn",
                             (dir / "t.curlee").string()});
        if (warned.rc != 0)
        {
            fail("expected --strict-overflow=warn to pass:\n" + warned.err);
        }
        expect_contains(warned.err, kOverflowMessage, "stderr");
        expect_contains(warned.err, "return a + b;", "stderr");
    }

    // Error mode fails on the same report (`=` form).
    {
        const fs::path dir = test_dir("error");
        write_file(dir / "t.curlee", kUnboundedAdd);

        const auto failed =
            run_cli_capture({"curlee", "check", "--strict-overflow=error",
                             (dir / "t.curlee").string()});
        if (failed.rc != 1)
        {
            fail("expected --strict-overflow=error to fail");
        }
        expect_contains(failed.err, kOverflowMessage, "stderr");
        expect_contains(failed.err, "return a + b;", "stderr");
    }

    // Separate-argument forms behave the same.
    {
        const fs::path dir = test_dir("separate");
        write_file(dir / "t.curlee", kUnboundedAdd);

        const auto warned =
            run_cli_capture({"curlee", "check", "--strict-overflow", "warn",
                             (dir / "t.curlee").string()});
        if (warned.rc != 0)
        {
            fail("expected separate-argument warn to pass:\n" + warned.err);
        }
        expect_contains(warned.err, kOverflowMessage, "stderr");

        const auto failed =
            run_cli_capture({"curlee", "check", "--strict-overflow", "error",
                             (dir / "t.curlee").string()});
        if (failed.rc != 1)
        {
            fail("expected separate-argument error to fail");
        }
        expect_contains(failed.err, kOverflowMessage, "stderr");
    }

    // Every arithmetic shape is checked under the project mode.
    {
        const fs::path dir = test_dir("allops");
        write_file(dir / "t.curlee", kAllOps);

        const auto plain =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (plain.rc != 0)
        {
            fail("expected plain check to pass for all-ops:\n" + plain.err);
        }

        const auto warned =
            run_cli_capture({"curlee", "check", "--strict-overflow=warn",
                             (dir / "t.curlee").string()});
        if (warned.rc != 0)
        {
            fail("expected warn to pass for all-ops:\n" + warned.err);
        }
        expect_contains(warned.err, kOverflowMessage, "stderr");

        const auto failed =
            run_cli_capture({"curlee", "check", "--strict-overflow=error",
                             (dir / "t.curlee").string()});
        if (failed.rc != 1)
        {
            fail("expected error to fail for all-ops");
        }
        expect_contains(failed.err, kOverflowMessage, "stderr");
    }

    // Discarded expressions carry obligations under the project mode.
    {
        const fs::path dir = test_dir("discarded");
        write_file(dir / "t.curlee", kDiscardedExpr);

        const auto warned =
            run_cli_capture({"curlee", "check", "--strict-overflow=warn",
                             (dir / "t.curlee").string()});
        if (warned.rc != 0)
        {
            fail("expected warn to pass for the discarded expression:\n" +
                 warned.err);
        }
        expect_contains(warned.err, kOverflowMessage, "stderr");
        expect_contains(warned.err, "x + 1;", "stderr");
    }

    // Proven-safe arithmetic reports nothing in any mode: once with no
    // facts at all (literals), once with facts that disprove the
    // overflow (bounded parameter).
    for (const auto* program : {kProvenSafeLiterals, kProvenSafeBounded})
    {
        const fs::path dir = test_dir("safe");
        write_file(dir / "t.curlee", program);

        const auto warned =
            run_cli_capture({"curlee", "check", "--strict-overflow=warn",
                             (dir / "t.curlee").string()});
        if (warned.rc != 0)
        {
            fail("expected warn to pass for proven-safe arithmetic:\n" +
                 warned.err);
        }
        expect_not_contains(warned.err, kOverflowMessage, "stderr");

        const auto failed =
            run_cli_capture({"curlee", "check", "--strict-overflow=error",
                             (dir / "t.curlee").string()});
        if (failed.rc != 0)
        {
            fail("expected error to pass for proven-safe arithmetic:\n" +
                 failed.err);
        }
        expect_not_contains(failed.err, kOverflowMessage, "stderr");
    }

    // A statement-position phys read still discharges exactly once in
    // the default mode, and carries no arithmetic reliance under the
    // project mode either.
    {
        const fs::path dir = test_dir("physread");
        write_file(dir / "t.curlee", kPhysReadStmt);

        const auto plain =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (plain.rc != 0)
        {
            fail("expected plain check to pass for the phys read "
                 "statement:\n" +
                 plain.err);
        }
        expect_not_contains(plain.err, kOverflowMessage, "stderr");

        for (const char* flag :
             {"--strict-overflow=warn", "--strict-overflow=error"})
        {
            const auto gated = run_cli_capture(
                {"curlee", "check", flag, (dir / "t.curlee").string()});
            if (gated.rc != 0)
            {
                fail(std::string("expected ") + flag +
                     " to pass for the phys read statement:\n" + gated.err);
            }
            expect_not_contains(gated.err, kOverflowMessage, "stderr");
        }
    }

    // A marked function keeps the hard error with and without the flag.
    {
        const fs::path dir = test_dir("marked");
        write_file(dir / "t.curlee", kMarkedStrict);

        const auto plain =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (plain.rc != 1)
        {
            fail("expected plain check to fail for the marked function");
        }
        expect_contains(plain.err,
                        "possible integer overflow in 'strict_overflow' "
                        "function",
                        "stderr");

        const auto warned =
            run_cli_capture({"curlee", "check", "--strict-overflow=warn",
                             (dir / "t.curlee").string()});
        if (warned.rc != 1)
        {
            fail("expected warn to still fail for the marked function");
        }
        expect_contains(warned.err,
                        "possible integer overflow in 'strict_overflow' "
                        "function",
                        "stderr");
    }

    // Bad flag values are usage errors.
    {
        const fs::path dir = test_dir("badargs");
        write_file(dir / "t.curlee", kUnboundedAdd);

        const auto bad_value =
            run_cli_capture({"curlee", "check", "--strict-overflow=bogus",
                             (dir / "t.curlee").string()});
        if (bad_value.rc != 2)
        {
            fail("expected =bogus to be a usage error");
        }
        expect_contains(bad_value.err, "expected warn or error", "stderr");

        const auto missing =
            run_cli_capture({"curlee", "check", "--strict-overflow",
                             (dir / "t.curlee").string()});
        if (missing.rc != 2)
        {
            fail("expected a missing value to be a usage error");
        }
        expect_contains(missing.err, "expected warn or error", "stderr");

        const auto bad_separate =
            run_cli_capture({"curlee", "check", "--strict-overflow", "bogus",
                             (dir / "t.curlee").string()});
        if (bad_separate.rc != 2)
        {
            fail("expected a bad separate value to be a usage error");
        }
        expect_contains(bad_separate.err, "expected warn or error", "stderr");

        const auto missing_end =
            run_cli_capture({"curlee", "check", "--strict-overflow"});
        if (missing_end.rc != 2)
        {
            fail("expected a trailing flag with no value to be a usage "
                 "error");
        }
        expect_contains(missing_end.err, "expected warn or error", "stderr");
    }

    return 0;
}
