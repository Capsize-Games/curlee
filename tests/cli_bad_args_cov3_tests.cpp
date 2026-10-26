// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for CLI build/check option edges: the over-deep import
// chain limit, the extern-boundary note, bare-hex --define values,
// "--" ending option parsing, and --target / --define= forms.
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

static fs::path find_repo_relative(const fs::path& relative)
{
    fs::path dir = fs::current_path();
    for (int i = 0; i < 8; ++i)
    {
        const fs::path candidate = dir / relative;
        if (fs::exists(candidate))
        {
            return candidate;
        }
        if (!dir.has_parent_path())
        {
            break;
        }
        dir = dir.parent_path();
    }
    fail("unable to locate repo-relative path: " + relative.string());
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

static void check_import_depth_limit()
{
    // check: an import chain deeper than the module depth limit fails
    // closed instead of recursing unboundedly.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_depth");
        fs::remove_all(dir);
        constexpr int kChainLength = 70;
        for (int i = 0; i < kChainLength; ++i)
        {
            std::string body;
            if (i + 1 < kChainLength)
            {
                body += "import m" + std::to_string(i + 1) + ";\n";
            }
            body += "fn f" + std::to_string(i) + "() -> Int {\n";
            body += "  return " + std::to_string(i) + ";\n";
            body += "}\n";
            write_text_file(dir / ("m" + std::to_string(i) + ".curlee"),
                            body);
        }
        write_text_file(dir / "main.curlee",
                        "import m0;\n"
                        "fn main() -> Int {\n"
                        "  return m0.f0();\n"
                        "}\n");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", (dir / "main.curlee").string()}, out,
            err);
        if (rc != 1)
        {
            fail("expected check to fail for an over-deep import chain");
        }
        expect_contains(err, "import graph too deep", "stderr");
        fs::remove_all(dir);
    }
}

static void check_extern_boundary_note()
{
    // check: the extern-boundary note is non-fatal (the command still
    // succeeds) and renders on stderr.
    {
        const fs::path fixture =
            find_repo_relative(fs::path("tests") / "fixtures" /
                               "check_extern_assumed.curlee");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", fixture.string()}, out, err);
        if (rc != 0)
        {
            fail("expected check to pass for the extern notice fixture");
        }
        expect_contains(err, "contract assumed, not verified", "stderr");
    }
}

static void check_build_dashdash_and_bare_hex_define()
{
    // build --define: a value that is only a hex prefix is rejected.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define", "FOO=0x", "x.curlee"}, out,
            err);
        if (rc != 2)
        {
            fail("expected usage exit for a bare-hex-prefix define");
        }
        expect_contains(err, "invalid --define", "stderr");
    }

    // build: "--" ends option parsing so a positional file follows.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_dashdash");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "fn main() -> Int {\n"
                        "  return 1 + 2;\n"
                        "}\n");
        const fs::path out_c = dir / "out.c";
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "-o", out_c.string(), "--",
             (dir / "main.curlee").string()},
            out, err);
        if (rc != 0)
        {
            fail("expected build after -- to succeed; stderr: " + err);
        }
        if (!fs::exists(out_c))
        {
            fail("expected build after -- to write its output file");
        }
        fs::remove_all(dir);
    }
}

static void check_build_target_forms()
{
    // build: missing value after --target.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target"},
                                       out, err);
        if (rc != 2)
        {
            fail("expected usage exit for bare --target");
        }
        expect_contains(err, "expected target after --target", "stderr");
    }

    // build: empty --target= is rejected; a well-formed --target=
    // selects the freestanding target.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--target=", "x.curlee"}, out, err);
        if (rc != 2)
        {
            fail("expected usage exit for empty --target=");
        }
        expect_contains(err, "expected target after --target=",
                        "stderr");
    }
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_targeteq");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "fn main() -> Int {\n"
                        "  return 1 + 2;\n"
                        "}\n");
        const fs::path out_c = dir / "out.c";
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--target=freestanding-c", "-o",
             out_c.string(), (dir / "main.curlee").string()},
            out, err);
        if (rc != 0)
        {
            fail("expected build with --target= to succeed: " + err);
        }
        if (!fs::exists(out_c))
        {
            fail("expected --target= build to write its output file");
        }
        fs::remove_all(dir);
    }
}

static void check_build_define_eq_forms()
{
    // build: an invalid --define= value is rejected; a valid one is
    // accepted and folded into the build.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define=BADDEF", "x.curlee"}, out,
            err);
        if (rc != 2)
        {
            fail("expected usage exit for an invalid --define= value");
        }
        expect_contains(err, "invalid --define", "stderr");
    }
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_defineeq");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "fn main() -> Int {\n"
                        "  let buf: [U8; BUF] = [0; BUF];\n"
                        "  return 1;\n"
                        "}\n");
        const fs::path out_c = dir / "out.c";
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--define=BUF=16", "-o", out_c.string(),
             (dir / "main.curlee").string()},
            out, err);
        if (rc != 0)
        {
            fail("expected build with --define= to succeed: " + err);
        }
        if (!fs::exists(out_c))
        {
            fail("expected --define= build to write its output file");
        }
        fs::remove_all(dir);
    }
}

int main()
{
    unsetenv("CURLEE_STDLIB_ROOT");

    check_import_depth_limit();
    check_extern_boundary_note();
    check_build_dashdash_and_bare_hex_define();
    check_build_target_forms();
    check_build_define_eq_forms();

    std::cout << "OK\n";
    return 0;
}
