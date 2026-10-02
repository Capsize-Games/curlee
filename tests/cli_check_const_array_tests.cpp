// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// List literals `[e0, e1, ..., eN]` for `let` arrays and for immutable
// module-level `const` arrays: the literal's length must equal the
// declared length, naming both on a mismatch; a `let` element may be
// any expression, a `const` element must be a compile-time constant;
// and a store into a `const` array is a hard error. Scalar `const`
// folding is covered separately in cli_check_const_scalar_tests.cpp;
// the NES-palette-scale end-to-end case (VM/compiled-C agreement) is in
// cli_check_const_nes_palette_tests.cpp.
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
           ("curlee_cli_const_array_" + name + "_" + std::to_string(pid));
}

static CapturedRun check_program(const std::string& name, const std::string& src)
{
    const fs::path dir = test_dir(name);
    write_file(dir / "t.curlee", src);
    return run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
}

static CapturedRun run_program(const std::string& name, const std::string& src)
{
    const fs::path dir = test_dir(name);
    write_file(dir / "t.curlee", src);
    return run_cli_capture({"curlee", "run", (dir / "t.curlee").string()});
}

int main()
{
    // `let a: [Int; 3] = [1, 2, 3];`, elements may be arbitrary
    // expressions.
    {
        const auto checked = check_program("let_list",
                                           "fn main() -> Int {\n"
                                           "  let x: Int = 2;\n"
                                           "  let a: [Int; 3] = [1, x, 3];\n"
                                           "  return a[1];\n"
                                           "}\n");
        if (checked.rc != 0)
        {
            fail("expected a let list literal to check:\n" + checked.err);
        }
        const auto ran = run_program("let_list_run",
                                     "fn main() -> Int {\n"
                                     "  let x: Int = 2;\n"
                                     "  let a: [Int; 3] = [1, x, 3];\n"
                                     "  return a[1];\n"
                                     "}\n");
        expect_contains(ran.out, "result 2", "stdout");
    }

    // A length mismatch names both lengths.
    {
        const auto checked = check_program("let_mismatch",
                                           "fn main() -> Int {\n"
                                           "  let a: [Int; 5] = [1, 2, 3];\n"
                                           "  return a[0];\n"
                                           "}\n");
        if (checked.rc == 0)
        {
            fail("expected a list-literal length mismatch to be rejected");
        }
        expect_contains(checked.err, "[Int; 5]", "stderr");
        expect_contains(checked.err, "[Int; 3]", "stderr");
    }

    // `const NES: [U8; 192] = [ ... ];`, and reading it back.
    {
        const auto checked = check_program("const_list",
                                           "const TBL: [Int; 3] = [10, 20, 30];\n"
                                           "fn main() -> Int {\n"
                                           "  return TBL[1];\n"
                                           "}\n");
        if (checked.rc != 0)
        {
            fail("expected a const list literal to check:\n" + checked.err);
        }
        const auto ran = run_program("const_list_run",
                                     "const TBL: [Int; 3] = [10, 20, 30];\n"
                                     "fn main() -> Int {\n"
                                     "  return TBL[1];\n"
                                     "}\n");
        expect_contains(ran.out, "result 20", "stdout");
    }

    // A `const` array's elements must be compile-time constants.
    {
        const auto checked = check_program("const_non_constant",
                                           "fn f() -> Int { return 5; }\n"
                                           "const TBL: [Int; 2] = [1, f()];\n"
                                           "fn main() -> Int { return TBL[0]; }\n");
        if (checked.rc == 0)
        {
            fail("expected a non-constant const-array element to be "
                "rejected");
        }
        expect_contains(checked.err, "constant", "stderr");
    }

    // Writing to a `const` array is an error.
    {
        const auto checked = check_program("const_write",
                                           "const TBL: [Int; 3] = [10, 20, 30];\n"
                                           "fn f() -> Int {\n"
                                           "  TBL[0] = 5;\n"
                                           "  return 0;\n"
                                           "}\n");
        if (checked.rc == 0)
        {
            fail("expected a store into a const array to be rejected");
        }
        expect_contains(checked.err, "immutable", "stderr");
    }

    return 0;
}
