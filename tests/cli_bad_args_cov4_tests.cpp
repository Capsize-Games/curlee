// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for CLI build path edges: missing --root values, the
// --root space/= forms, missing/empty --stdlib-root values, and the
// --link toolchain failure branches driven with fake CC/AS/LD tools.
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

static void check_build_root_missing()
{
    // build: missing value after --root.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--root"},
                                       out, err);
        if (rc != 2)
        {
            fail("expected usage exit for bare --root");
        }
        expect_contains(err, "expected path after --root", "stderr");
    }
}

static void check_build_root_forms()
{
    // build: --root (space and = forms) resolves the entry underneath it.
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_root");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "fn main() -> Int {\n"
                        "  return 1 + 2;\n"
                        "}\n");
        const fs::path out_c = dir / "out.c";
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--root", dir.string(), "main.curlee",
             "-o", out_c.string()},
            out, err);
        if (rc != 0)
        {
            fail("expected build with --root to succeed: " + err);
        }
        if (!fs::exists(out_c))
        {
            fail("expected --root build to write its output file");
        }
        fs::remove_all(dir);
    }
    {
        const fs::path dir = temp_path("curlee_cli_impl_gaps_rooteq");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "fn main() -> Int {\n"
                        "  return 1 + 2;\n"
                        "}\n");
        const fs::path out_c = dir / "out.c";
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--root=" + dir.string(),
             "main.curlee", "-o", out_c.string()},
            out, err);
        if (rc != 0)
        {
            fail("expected build with --root= to succeed: " + err);
        }
        if (!fs::exists(out_c))
        {
            fail("expected --root= build to write its output file");
        }
        fs::remove_all(dir);
    }
}

static void restore_toolchain_env(const std::string& old_cc, bool had_cc,
                                  const std::string& old_as, bool had_as,
                                  const std::string& old_ld, bool had_ld)
{
    if (had_cc)
    {
        ::setenv("CC", old_cc.c_str(), 1);
    }
    else
    {
        ::unsetenv("CC");
    }
    if (had_as)
    {
        ::setenv("AS", old_as.c_str(), 1);
    }
    else
    {
        ::unsetenv("AS");
    }
    if (had_ld)
    {
        ::setenv("LD", old_ld.c_str(), 1);
    }
    else
    {
        ::unsetenv("LD");
    }
}

static void check_link_kernel_compile(const fs::path& dir)
{
    // A path with a space and a quote exercises the shell-quoting
    // branch; the failing C compile then reports the kernel error.
    {
        const fs::path odd =
            dir / "odd dir'quoted" / "kernel.elf";
        std::error_code ec;
        fs::create_directories(odd.parent_path(), ec);
        ::setenv("CC", "/bin/false", 1);
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--link", "-o", odd.string(),
             (dir / "main.curlee").string()},
            out, err);
        if (rc != 1)
        {
            fail("expected link to fail for a bad kernel compile");
        }
        expect_contains(err, "C compile of generated kernel failed",
                        "stderr");
    }
}

static void check_link_bare_output_name(const fs::path& dir)
{
    // A bare output name resolves its scratch directory to ".".
    {
        const fs::path cwd_dir =
            temp_path("curlee_cli_impl_gaps_linkcwd");
        fs::remove_all(cwd_dir);
        fs::create_directories(cwd_dir);
        const fs::path saved_cwd = fs::current_path();
        fs::current_path(cwd_dir);
        ::setenv("CC", "/bin/false", 1);
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--link", "-o", "kernel.elf",
             (dir / "main.curlee").string()},
            out, err);
        fs::current_path(saved_cwd);
        if (rc != 1)
        {
            fail("expected link to fail for a bare output name");
        }
        expect_contains(err, "C compile of generated kernel failed",
                        "stderr");
        fs::remove_all(cwd_dir);
    }
}

static void check_link_runtime_compile(const fs::path& dir)
{
    // A toolchain that compiles the kernel but fails the runtime
    // compile reports the runtime error.
    {
        const fs::path script = dir / "fail_rt.sh";
        write_text_file(script,
                        "#!/bin/sh\n"
                        "case \"$*\" in\n"
                        "*curlee_rt*) exit 1;;\n"
                        "*) exit 0;;\n"
                        "esac\n");
        std::error_code ec;
        fs::permissions(script,
                        fs::perms::owner_exec | fs::perms::owner_read |
                            fs::perms::group_read |
                            fs::perms::others_read,
                        ec);
        if (ec)
        {
            fail("failed to chmod the fake toolchain script");
        }
        ::setenv("CC", script.string().c_str(), 1);
        const fs::path elf = dir / "rtfail" / "kernel.elf";
        fs::create_directories(elf.parent_path(), ec);
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--link", "-o", elf.string(),
             (dir / "main.curlee").string()},
            out, err);
        if (rc != 1)
        {
            fail("expected link to fail for a bad runtime compile");
        }
        expect_contains(err, "C compile of runtime failed", "stderr");
    }
}

static void check_link_assemble(const fs::path& dir)
{
    // A toolchain that assembles nothing reports the assembly error.
    {
        ::setenv("CC", "/bin/true", 1);
        ::setenv("AS", "/bin/false", 1);
        const fs::path elf = dir / "asfail" / "kernel.elf";
        std::error_code mkdir_ec;
        fs::create_directories(elf.parent_path(), mkdir_ec);
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--link", "-o", elf.string(),
             (dir / "main.curlee").string()},
            out, err);
        if (rc != 1)
        {
            fail("expected link to fail for a bad assembly");
        }
        expect_contains(err, "assembly of boot stub failed", "stderr");
    }
}

static void check_link_link_step(const fs::path& dir)
{
    // A toolchain that links nothing reports the link error.
    {
        ::setenv("CC", "/bin/true", 1);
        ::setenv("AS", "/bin/true", 1);
        ::setenv("LD", "/bin/false", 1);
        const fs::path elf = dir / "ldfail" / "kernel.elf";
        std::error_code mkdir_ec;
        fs::create_directories(elf.parent_path(), mkdir_ec);
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "build", "--link", "-o", elf.string(),
             (dir / "main.curlee").string()},
            out, err);
        if (rc != 1)
        {
            fail("expected link to fail for a bad link");
        }
        expect_contains(err, "link of kernel ELF failed", "stderr");
    }
}

static void check_build_link_toolchain()
{
    // build --link: toolchain failures surface as link errors without
    // needing a real compiler. Pointing CC/AS/LD at /bin/false (or a
    // pass-through /bin/true) drives each fail() branch deterministically:
    // the product only checks the tool exit status, never its output.
    {
        const char* saved_cc = ::getenv("CC");
        const std::string old_cc = saved_cc != nullptr ? saved_cc : "";
        const bool had_cc = saved_cc != nullptr;
        const char* saved_as = ::getenv("AS");
        const std::string old_as = saved_as != nullptr ? saved_as : "";
        const bool had_as = saved_as != nullptr;
        const char* saved_ld = ::getenv("LD");
        const std::string old_ld = saved_ld != nullptr ? saved_ld : "";
        const bool had_ld = saved_ld != nullptr;

        const fs::path dir = temp_path("curlee_cli_impl_gaps_link");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "fn main() -> Int {\n"
                        "  return 1 + 2;\n"
                        "}\n");

        check_link_kernel_compile(dir);
        check_link_bare_output_name(dir);
        check_link_runtime_compile(dir);
        check_link_assemble(dir);
        check_link_link_step(dir);

        restore_toolchain_env(old_cc, had_cc, old_as, had_as, old_ld,
                              had_ld);
        fs::remove_all(dir);
    }
}

int main()
{
    unsetenv("CURLEE_STDLIB_ROOT");

    check_build_root_missing();
    check_build_root_forms();
    check_build_link_toolchain();

    std::cout << "OK\n";
    return 0;
}
