// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for CLI --define value validation and module const
// collisions: digit-leading names, uppercase-hex and leading-zero
// values, 0b-prefixed values, duplicate consts across modules, entry
// const shadows, module-level main definitions, and bad module
// ingests.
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

static const std::string define_usage =
    "error: invalid --define (expected NAME=VALUE with NAME "
    "[A-Za-z_][A-Za-z0-9_]* and a non-negative integer VALUE): ";

static void check_define_value_shapes()
{
    // build: --define with a digit-leading name.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define", "9foo=1", "x.curlee"},
            out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for digit-leading "
                 "--define name");
        }
        expect_contains(err, define_usage + "9foo=1", "stderr");
    }

    // build: --define with an uppercase hex value parses past validation.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define", "N=0X1F",
             "definitely_missing.curlee"},
            out, err);
        if (rc != 1)
        {
            fail("expected file-open failure for uppercase-hex --define");
        }
        expect_contains(err, "error: failed to open file", "stderr");
    }

    // build: --define with a leading-zero decimal value parses as decimal.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define", "N=0123",
             "definitely_missing.curlee"},
            out, err);
        if (rc != 1)
        {
            fail("expected file-open failure for leading-zero --define");
        }
        expect_contains(err, "error: failed to open file", "stderr");
    }

    // build: --define with a 0b prefix is not hex: decimal parse fails.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define", "N=0b10", "x.curlee"},
            out, err);
        if (rc != 2)
        {
            fail("expected usage exit code for 0b-prefixed --define "
                 "value");
        }
        expect_contains(err, define_usage + "N=0b10", "stderr");
    }
}

static void check_module_dup_const()
{
    // check: scalar consts exported by two imported modules collide.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_dupconst");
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
            {"curlee", "check", (dir / "main.curlee").string()}, out,
            err);
        if (rc != 1)
        {
            fail("expected check to fail for a duplicate const");
        }
        expect_contains(err, "duplicate const across modules: 'K'",
                        "stderr");
        expect_contains(err, "first declared in", "stderr");
        expect_contains(err, "also declared in", "stderr");
        fs::remove_all(dir);
    }
}

static void check_entry_const_shadow()
{
    // check: the entry file's own const collides with a module const.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_entrydup");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "import lib.a;\n"
                        "const K: Int = 9;\n"
                        "fn main() -> Int {\n"
                        "  return K + lib.a.one();\n"
                        "}\n");
        write_text_file(dir / "lib" / "a.curlee",
                        "const K: Int = 1;\n"
                        "fn one() -> Int {\n"
                        "  return K;\n"
                        "}\n");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", (dir / "main.curlee").string()}, out,
            err);
        if (rc != 1)
        {
            fail("expected check to fail for an entry const shadow");
        }
        expect_contains(err, "duplicate const across modules: 'K'",
                        "stderr");
        fs::remove_all(dir);
    }
}

static void check_module_main_and_ingest()
{
    // check: an imported module must not define 'main'.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_modmain");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "import lib.a;\n"
                        "fn main() -> Int {\n"
                        "  return lib.a.one();\n"
                        "}\n");
        write_text_file(dir / "lib" / "a.curlee",
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n"
                        "fn one() -> Int {\n"
                        "  return 1;\n"
                        "}\n");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", (dir / "main.curlee").string()}, out,
            err);
        if (rc != 1)
        {
            fail("expected check to fail for a module-level main");
        }
        expect_contains(err, "imported modules must not define 'main'",
                        "stderr");
        fs::remove_all(dir);
    }

    // check: an ingest failure inside an imported module is reported
    // against that module.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_modingest");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "import lib.a;\n"
                        "fn main() -> Int {\n"
                        "  return 0;\n"
                        "}\n");
        write_text_file(dir / "lib" / "a.curlee",
                        "static w: [U8; 4] = ingest(\"nope.npy\");\n"
                        "fn get(i: Int) -> U8 {\n"
                        "  return w[i];\n"
                        "}\n");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", (dir / "main.curlee").string()}, out,
            err);
        if (rc != 1)
        {
            fail("expected check to fail for a bad module ingest");
        }
        expect_contains(err, "ingest: cannot open 'nope.npy'",
                        "stderr");
        fs::remove_all(dir);
    }
}

int main()
{
    unsetenv("CURLEE_STDLIB_ROOT");

    check_define_value_shapes();
    check_module_dup_const();
    check_entry_const_shadow();
    check_module_main_and_ingest();

    std::cout << "OK\n";
    return 0;
}
