// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// U8/U16/U32 widen implicitly to Int in a `let` initializer, an
// assignment, a call argument, a return value, and an array index — the
// same widening arithmetic already gave these widths, now without
// needing an operator to trigger it. U64 is excluded (it does not fit
// Int) and stays a hard type mismatch in every one of these positions.
// Range-fact/no-guard behavior for the widened value is covered
// separately in cli_check_widening_range_facts_tests.cpp.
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
           ("curlee_cli_widening_" + name + "_" + std::to_string(pid));
}

static void expect_check_ok(const std::string& name, const std::string& src)
{
    const fs::path dir = test_dir(name);
    write_file(dir / "t.curlee", src);
    const auto checked =
        run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
    if (checked.rc != 0)
    {
        fail("expected check to pass for '" + name + "':\n" + checked.err);
    }
}

static void expect_check_fails(const std::string& name, const std::string& src)
{
    const fs::path dir = test_dir(name);
    write_file(dir / "t.curlee", src);
    const auto checked =
        run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
    if (checked.rc == 0)
    {
        fail("expected check to fail for '" + name + "'");
    }
}

int main()
{
    // `let` initializer: a U8 array-element read widens to a plain `Int`
    // binding with no conversion call.
    expect_check_ok("let", "fn main() -> Int {\n"
                          "  let t: [U8; 4] = [0; 4];\n"
                          "  let v: Int = t[2];\n"
                          "  return v;\n"
                          "}\n");

    // Assignment: the same widening for an existing `Int` binding.
    expect_check_ok("assign", "fn main() -> Int {\n"
                             "  let t: [U8; 4] = [0; 4];\n"
                             "  let v: Int = 0;\n"
                             "  v = t[2];\n"
                             "  return v;\n"
                             "}\n");

    // Return: `return t[3];` from an `Int`-returning function.
    expect_check_ok("return", "fn f() -> Int {\n"
                             "  let a: [U8; 4] = [0; 4];\n"
                             "  return a[3];\n"
                             "}\n"
                             "fn main() -> Int { return f(); }\n");

    // Call argument: a U8-typed array-read argument for an Int parameter.
    expect_check_ok("argument", "fn f(v: Int) -> Int { return v; }\n"
                               "fn main() -> Int {\n"
                               "  let t: [U8; 4] = [0; 4];\n"
                               "  return f(t[0]);\n"
                               "}\n");

    // Array index: `q[t[i]]` with no arithmetic to force widening.
    expect_check_ok("index", "fn main() -> Int {\n"
                            "  let t: [U8; 8] = [0; 8];\n"
                            "  let q: [Int; 256] = [0; 256];\n"
                            "  let i: Int = 0;\n"
                            "  return q[t[i]];\n"
                            "}\n");

    // U64 does not widen: every one of the five positions above still
    // rejects a U64 value.
    expect_check_fails("u64_let", "fn main() -> Int {\n"
                                 "  let u: U64 = 5;\n"
                                 "  let v: Int = u;\n"
                                 "  return 0;\n"
                                 "}\n");
    expect_check_fails("u64_assign", "fn main() -> Int {\n"
                                    "  let u: U64 = 5;\n"
                                    "  let v: Int = 0;\n"
                                    "  v = u;\n"
                                    "  return v;\n"
                                    "}\n");
    expect_check_fails("u64_return", "fn f() -> Int {\n"
                                    "  let u: U64 = 5;\n"
                                    "  return u;\n"
                                    "}\n"
                                    "fn main() -> Int { return f(); }\n");
    expect_check_fails("u64_argument", "fn f(v: Int) -> Int { return v; }\n"
                                      "fn main() -> Int {\n"
                                      "  let u: U64 = 5;\n"
                                      "  return f(u);\n"
                                      "}\n");
    expect_check_fails("u64_index", "fn main() -> Int {\n"
                                   "  let u: U64 = 0;\n"
                                   "  let q: [Int; 4] = [0; 4];\n"
                                   "  return q[u];\n"
                                   "}\n");

    return 0;
}
