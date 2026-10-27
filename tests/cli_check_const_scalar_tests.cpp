// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// `const NAME: T = <constant expression>;` at module level, for Int,
// Bool, U8, U16, and U32: the parser evaluates the expression once and
// folds every reference to it — in ordinary expressions, in a
// `[T; W * H]` array length, and in a `requires`/`ensures` contract —
// exactly the way a `--define` build constant already folds (this file
// closes the same "does not fold inside a contract" gap for `--define`
// too, since both reuse the identical fold site). A name clash between
// a `const` and a `--define` build constant is a hard error naming
// both. List-literal `const` arrays are covered separately in
// cli_check_const_array_tests.cpp.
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
           ("curlee_cli_const_scalar_" + name + "_" + std::to_string(pid));
}

static CapturedRun run_program(const std::string& name, const std::string& src,
                               const std::vector<std::string>& extra_args = {})
{
    const fs::path dir = test_dir(name);
    write_file(dir / "t.curlee", src);
    std::vector<std::string> args = {"curlee", "check"};
    for (const auto& a : extra_args)
    {
        args.push_back(a);
    }
    args.push_back((dir / "t.curlee").string());
    return run_cli_capture(args);
}

static void check_bool_and_unsigned_const_scalars()
{
    const auto bool_run = run_program("bool_consts",
                                     "const A: Bool = true;\n"
                                     "const B: Bool = A;\n"
                                     "fn main() -> Int {\n"
                                     "  if (A) { return 1; }\n"
                                     "  return 0;\n"
                                     "}\n");
    if (bool_run.rc != 0)
    {
        fail("expected bool consts to check:\n" + bool_run.err);
    }

    const auto unsigned_run = run_program("unsigned_max",
                                         "const A: U8 = 255;\n"
                                         "const B: U16 = 65535;\n"
                                         "const C: U32 = 4294967295;\n"
                                         "fn main() -> Int {\n"
                                         "  return A + B;\n"
                                         "}\n");
    if (unsigned_run.rc != 0)
    {
        fail("expected unsigned maxima to check:\n" + unsigned_run.err);
    }
}

static void check_unsigned_const_overflow()
{
    const auto u8_run = run_program(
        "u8_range",
        "const N: U8 = 256;\n"
        "fn main() -> Int { return 0; }\n");
    if (u8_run.rc == 0)
    {
        fail("expected U8 overflow to fail");
    }
    expect_contains(u8_run.err,
                    "const value 256 does not fit U8 (max 255)", "stderr");

    const auto u16_run = run_program(
        "u16_range",
        "const W: U16 = 70000;\n"
        "fn main() -> Int { return 0; }\n");
    if (u16_run.rc == 0)
    {
        fail("expected U16 overflow to fail");
    }
    expect_contains(u16_run.err,
                    "const value 70000 does not fit U16 (max 65535)",
                    "stderr");
}

static void check_unsupported_and_duplicate_const_scalars()
{
    const auto u64_run = run_program(
        "u64_kind",
        "const M: U64 = 1;\n"
        "fn main() -> Int { return 0; }\n");
    if (u64_run.rc == 0)
    {
        fail("expected U64 const to fail");
    }
    expect_contains(
        u64_run.err, "const scalars support Int, Bool, U8, U16 and U32 only",
        "stderr");

    const auto duplicate_run = run_program(
        "dup_const",
        "const D: Int = 1;\n"
        "const D: Int = 2;\n"
        "fn main() -> Int { return 0; }\n");
    if (duplicate_run.rc == 0)
    {
        fail("expected duplicate const to fail");
    }
    expect_contains(duplicate_run.err, "duplicate const 'D'", "stderr");
}

static int check_added_const_scalar_cases()
{
    check_bool_and_unsigned_const_scalars();
    check_unsigned_const_overflow();
    check_unsupported_and_duplicate_const_scalars();
    return 0;
}

int main()
{
    // Usable in a `[U8; W * H]` array length.
    {
        const auto r = run_program("array_length",
                                   "const W: Int = 4;\n"
                                   "const H: Int = 8;\n"
                                   "fn main() -> Int {\n"
                                   "  let buf: [U8; W * H] = [0; W * H];\n"
                                   "  return W + H;\n"
                                   "}\n");
        if (r.rc != 0)
        {
            fail("expected const-scalar array length to check:\n" + r.err);
        }
    }

    // A proof uses a const scalar's value.
    {
        const auto r = run_program("proof",
                                   "const MAX: Int = 100;\n"
                                   "fn clamp(x: Int) -> Int\n"
                                   "  [ ensures result <= MAX; ]\n"
                                   "{\n"
                                   "  if (x >= MAX) {\n"
                                   "    return MAX;\n"
                                   "  } else {\n"
                                   "    return x;\n"
                                   "  }\n"
                                   "}\n"
                                   "fn main() -> Int { return clamp(150); }\n");
        if (r.rc != 0)
        {
            fail("expected a proof using a const scalar to pass:\n" + r.err);
        }
    }

    // A name clash between `const` and `--define` names both.
    {
        const auto r = run_program("define_clash",
                                   "const FOO: Int = 5;\n"
                                   "fn main() -> Int { return FOO; }\n",
                                   {"--define", "FOO=10"});
        if (r.rc == 0)
        {
            fail("expected a const/--define name clash to be rejected");
        }
        expect_contains(r.err, "FOO", "stderr");
        expect_contains(r.err, "--define", "stderr");
    }

    // A `--define` name now also folds inside a contract (the same gap
    // this ticket closes for `const`, applied to the pre-existing
    // mechanism too).
    {
        const auto r = run_program("define_in_contract",
                                   "fn clamp(x: Int) -> Int\n"
                                   "  [ ensures result <= MAXV; ]\n"
                                   "{\n"
                                   "  if (x >= MAXV) {\n"
                                   "    return MAXV;\n"
                                   "  } else {\n"
                                   "    return x;\n"
                                   "  }\n"
                                   "}\n"
                                   "fn main() -> Int { return clamp(150); }\n",
                                   {"--define", "MAXV=100"});
        if (r.rc != 0)
        {
            fail("expected --define to fold inside a contract:\n" + r.err);
        }
    }

    return check_added_const_scalar_cases();
}
