// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for CLI --stdlib-root forms, empty check --define=, and
// JSON diagnostics rendering: escapable file names, duplicate-const
// notes, and strict-loops failures.
#include <cstdlib>
#include <curlee/bundle/bundle.h>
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

static int run_cli_capture(const std::vector<std::string>& argv_storage,
                           std::string& out, std::string& err)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_out = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args = argv_storage;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }

    const int rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static void expect_contains(const std::string& haystack,
                            const std::string& needle,
                            const std::string& what)
{
    if (haystack.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle +
             "'\n---\n" + haystack + "\n---");
    }
}

static fs::path temp_path(const std::string& name)
{
    return fs::temp_directory_path() / name;
}

static void write_text_file(const fs::path& path,
                            const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string());
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        fail("failed to open file for writing: " + path.string());
    }
    out << contents;
    if (!out)
    {
        fail("failed to write file: " + path.string());
    }
}

static void check_build_stdlib_root_missing_and_empty()
{
    // build: missing value after --stdlib-root.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--stdlib-root"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit for bare --stdlib-root");
        }
        expect_contains(err, "expected path after --stdlib-root",
                        "stderr");
    }

    // build: empty --stdlib-root= is rejected.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--stdlib-root=", "x.curlee"}, out,
            err);
        if (rc != 2)
        {
            fail("expected usage exit for empty --stdlib-root=");
        }
        expect_contains(err, "expected path after --stdlib-root=",
                        "stderr");
    }
}

static void check_build_stdlib_root_space_form()
{
    // build: --stdlib-root (space and = forms) resolves stdlib imports.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_stdlib");
        fs::remove_all(dir);
        write_text_file(dir / "stdlib" / "std" / "math.curlee",
                        "fn two() -> Int {\n"
                        "  return 2;\n"
                        "}\n");
        write_text_file(dir / "entry.curlee",
                        "import std.math;\n"
                        "fn main() -> Int {\n"
                        "  return std.math.two();\n"
                        "}\n");
        const fs::path out_c = dir / "out.c";
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--root", dir.string(), "--stdlib-root",
             (dir / "stdlib").string(), "entry.curlee", "-o",
             out_c.string()},
            out, err);
        if (rc != 0)
        {
            fail("expected build with --stdlib-root to succeed: " +
                 err);
        }
        if (!fs::exists(out_c))
        {
            fail("expected --stdlib-root build to write output");
        }
        fs::remove_all(dir);
    }
}

static void check_build_stdlib_root_eq_form()
{
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_stdlibeq");
        fs::remove_all(dir);
        write_text_file(dir / "stdlib" / "std" / "math.curlee",
                        "fn two() -> Int {\n"
                        "  return 2;\n"
                        "}\n");
        write_text_file(dir / "entry.curlee",
                        "import std.math;\n"
                        "fn main() -> Int {\n"
                        "  return std.math.two();\n"
                        "}\n");
        const fs::path out_c = dir / "out.c";
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--root=" + dir.string(),
             "--stdlib-root=" + (dir / "stdlib").string(),
             "entry.curlee", "-o", out_c.string()},
            out, err);
        if (rc != 0)
        {
            fail("expected build with --stdlib-root= to succeed: " +
                 err);
        }
        if (!fs::exists(out_c))
        {
            fail("expected --stdlib-root= build to write output");
        }
        fs::remove_all(dir);
    }
}

static void check_empty_check_define()
{
    // check: empty --define= is rejected with a usage error.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", "--define=", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit for empty check --define=");
        }
        expect_contains(err, "expected NAME=VALUE after --define=",
                        "stderr");
    }
}

static void check_json_escape_arms()
{
    // JSON diagnostics: a file name carrying every escapable character
    // exercises each json_escape arm; the spanned type error covers the
    // span-value arm.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_jsonesc");
        fs::remove_all(dir);
        fs::create_directories(dir);
        const fs::path weird =
            dir / "we\"ird\\back\ttab\nnl\rc.curlee";
        write_text_file(weird,
                        "fn main() -> Int {\n"
                        "  let x: Int = true;\n"
                        "  return x;\n"
                        "}\n");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", "--diag-format", "json",
             weird.string()},
            out, err);
        if (rc != 1)
        {
            fail("expected check to fail for the type error fixture");
        }
        expect_contains(err, "\\\"", "stderr");
        expect_contains(err, "\\\\", "stderr");
        expect_contains(err, "\\t", "stderr");
        expect_contains(err, "\\n", "stderr");
        expect_contains(err, "\\r", "stderr");
        expect_contains(err, "\"span\":{\"start\":", "stderr");
        fs::remove_all(dir);
    }
}

static void check_json_duplicate_const_notes()
{
    // JSON diagnostics: a duplicate const renders two notes (covering the
    // note separator and the span-less note arm) with "error" severity.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_jsondup");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "import lib.a;\n"
                        "import lib.b;\n"
                        "fn main() -> Int {\n"
                        "  return lib.a.one() + lib.b.two();\n"
                        "}\n");
        write_text_file(dir / "lib" / "a.curlee",
                        "const K: Int = 1;\n"
                        "fn one() -> Int {\n"
                        "  return K;\n"
                        "}\n");
        write_text_file(dir / "lib" / "b.curlee",
                        "const K: Int = 2;\n"
                        "fn two() -> Int {\n"
                        "  return K;\n"
                        "}\n");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", "--diag-format", "json",
             (dir / "main.curlee").string()},
            out, err);
        if (rc != 1)
        {
            fail("expected JSON check to fail for a duplicate const");
        }
        expect_contains(err, "\"severity\":\"error\"", "stderr");
        expect_contains(err, "duplicate const across modules", "stderr");
        expect_contains(err, "\"span\":null", "stderr");
        fs::remove_all(dir);
    }
}

static void check_json_strict_loops_failure()
{
    // JSON diagnostics: strict-loops failures render the array-access
    // diagnostic (and its hint note) as JSON.
    {
        const fs::path dir =
            temp_path("curlee_cli_impl_gaps_jsonstrict");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "fn main() -> Int {\n"
                        "  let q: [Int; 8] = [0; 8];\n"
                        "  let i: Int = 0;\n"
                        "  while (i < 100) { q[i] = 1; i = i + 1; }\n"
                        "  return 0;\n"
                        "}\n");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", "--strict-loops", "--diag-format",
             "json", (dir / "main.curlee").string()},
            out, err);
        if (rc != 1)
        {
            fail("expected strict-loops JSON check to fail");
        }
        expect_contains(err, "not proven in bounds", "stderr");
        expect_contains(err, "\"severity\":\"error\"", "stderr");
        fs::remove_all(dir);
    }
}

int main()
{
    unsetenv("CURLEE_STDLIB_ROOT");

    check_build_stdlib_root_missing_and_empty();
    check_build_stdlib_root_space_form();
    check_build_stdlib_root_eq_form();
    check_empty_check_define();
    check_json_escape_arms();
    check_json_duplicate_const_notes();
    check_json_strict_loops_failure();

    std::cout << "OK\n";
    return 0;
}
