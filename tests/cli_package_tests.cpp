// SPDX-License-Identifier: Apache-2.0
#include <curlee/cli/cli.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static int run_cli(const std::vector<std::string>& argv_storage, std::string& out,
                   std::string& err)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;
    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());
    std::vector<std::string> args = argv_storage;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }
    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());
    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);
    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static void write_all(const std::filesystem::path& path, const std::string& contents)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        throw std::runtime_error("failed to open file for writing: " + path.string());
    }
    out << contents;
}

static std::string slurp(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        throw std::runtime_error("failed to open file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

static void expect_fail_contains(const std::vector<std::string>& argv_storage,
                                 std::string_view needle, const std::string& what)
{
    std::string out;
    std::string err;
    const int rc = run_cli(argv_storage, out, err);
    if (rc == 0)
    {
        fail("expected failure: " + what);
    }
    if (err.find(needle) == std::string::npos)
    {
        fail("expected stderr to contain '" + std::string(needle) + "' for " + what +
             "\nactual stderr: " + err);
    }
}

int main()
{
    namespace fs = std::filesystem;
    unsetenv("CURLEE_STDLIB_ROOT");

    const fs::path dir = fs::temp_directory_path() / "curlee_cli_package_tests";
    fs::remove_all(dir);
    fs::create_directories(dir);

    // Two local packages plus a downstream project importing both by name.
    const fs::path pkg_hello = dir / "pkgs" / "hello";
    const fs::path pkg_math = dir / "pkgs" / "mathx";
    write_all(pkg_hello / "curlee.package",
              "CURLEE_PACKAGE_V1\nformat_version=1\nname=hello\nversion=1.0.0\n");
    write_all(pkg_hello / "greet.curlee", "fn greet() -> Int {\n  return 40;\n}\n");
    write_all(pkg_math / "curlee.package",
              "CURLEE_PACKAGE_V1\nformat_version=1\nname=mathx\nversion=0.2.1\n");
    write_all(pkg_math / "calc.curlee", "fn two() -> Int {\n  return 2;\n}\n");

    const fs::path entry = dir / "app" / "main.curlee";
    write_all(entry,
              "import pkg.hello.greet;\nimport pkg.mathx.calc;\n\n"
              "fn main() -> Int {\n  return pkg.hello.greet.greet() + pkg.mathx.calc.two();\n}\n");

    // Happy: package verify, check and run through --package.
    {
        std::string out;
        std::string err;
        int rc = run_cli({"curlee", "package", "verify", pkg_hello.string()}, out, err);
        if (rc != 0)
        {
            fail("expected package verify to succeed; stderr: " + err);
        }
        if (out.find("hello@1.0.0") == std::string::npos)
        {
            fail("expected package verify to print name@version, got: " + out);
        }
        rc = run_cli({"curlee", "check", "--package", pkg_hello.string(), "--package",
                      pkg_math.string(), entry.string()},
                     out, err);
        if (rc != 0)
        {
            fail("expected check with packages to succeed; stderr: " + err);
        }
        rc = run_cli({"curlee", "run", "--package=" + pkg_hello.string(), "--package",
                      pkg_math.string(), entry.string()},
                     out, err);
        if (rc != 0)
        {
            fail("expected run with packages to succeed; stderr: " + err);
        }
    }

    // Happy: deps lock pins packaged modules by name@version + content hash.
    const fs::path lock_path = dir / "app" / "deps.lock";
    {
        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "deps", "lock", "--package", pkg_hello.string(),
                                "--package", pkg_math.string(), entry.string(),
                                lock_path.string()},
                               out, err);
        if (rc != 0)
        {
            fail("expected deps lock with packages to succeed; stderr: " + err);
        }
        const std::string lock_body = slurp(lock_path);
        if (lock_body.find("pkg/hello@1.0.0/greet:") == std::string::npos ||
            lock_body.find("pkg/mathx@0.2.1/calc:") == std::string::npos)
        {
            fail("expected lockfile pkg pins, got: " + lock_body);
        }
        const int verify_rc = run_cli({"curlee", "deps", "verify", "--package",
                                       pkg_hello.string(), "--package", pkg_math.string(),
                                       entry.string(), lock_path.string()},
                                      out, err);
        if (verify_rc != 0)
        {
            fail("expected deps verify with packages to succeed; stderr: " + err);
        }
    }

    // Sad: hash mismatch after tampering with a packaged module fails closed.
    {
        write_all(pkg_hello / "greet.curlee", "fn greet() -> Int {\n  return 1;\n}\n");
        expect_fail_contains({"curlee", "deps", "verify", "--package", pkg_hello.string(),
                              "--package", pkg_math.string(), entry.string(),
                              lock_path.string()},
                             "deps verify failed: imports mismatch",
                             "tampered packaged module");
        write_all(pkg_hello / "greet.curlee", "fn greet() -> Int {\n  return 40;\n}\n");
    }

    // Sad: missing package fails closed with a package diagnostic.
    expect_fail_contains({"curlee", "check", entry.string()}, "package not found: 'hello'",
                         "check without --package");
    expect_fail_contains({"curlee", "check", "--package", pkg_math.string(), entry.string()},
                         "package not found: 'hello'", "check with only the other package");

    // Bad: a symlinked module file escaping the package directory is
    // rejected (canonical-path confinement, not just lexical).
    {
        const fs::path outside = dir / "outside.curlee";
        write_all(outside, "fn greet() -> Int {\n  return 99;\n}\n");
        const fs::path link = pkg_hello / "escape.curlee";
        std::error_code ec;
        fs::create_symlink(outside, link, ec);
        if (!ec)
        {
            const fs::path escape_entry = dir / "escape_main.curlee";
            write_all(escape_entry,
                      "import pkg.hello.escape;\n\n"
                      "fn main() -> Int {\n  return pkg.hello.escape.greet();\n}\n");
            expect_fail_contains(
                {"curlee", "check", "--package", pkg_hello.string(), escape_entry.string()},
                "invalid package import: 'pkg.hello.escape'", "symlink escape");
            fs::remove(link);
        }
    }

    // Bad: path traversal / invalid names in a manifest are rejected.
    {
        const fs::path evil = dir / "pkgs" / "evil";
        write_all(evil / "curlee.package",
                  "CURLEE_PACKAGE_V1\nformat_version=1\nname=../evil\nversion=1.0.0\n");
        write_all(evil / "x.curlee", "fn x() -> Int {\n  return 0;\n}\n");
        expect_fail_contains({"curlee", "package", "verify", evil.string()},
                             "invalid package name", "traversal package name");
        expect_fail_contains({"curlee", "check", "--package", evil.string(), entry.string()},
                             "invalid package name", "check with traversal package");

        const fs::path badver = dir / "pkgs" / "badver";
        write_all(badver / "curlee.package",
                  "CURLEE_PACKAGE_V1\nformat_version=1\nname=badver\nversion=1.0\n");
        expect_fail_contains({"curlee", "package", "verify", badver.string()},
                             "invalid package version", "bad package version");

        const fs::path missing = dir / "pkgs" / "missing";
        fs::create_directories(missing);
        expect_fail_contains({"curlee", "package", "verify", missing.string()},
                             "failed to open package manifest", "missing manifest");
    }

    fs::remove_all(dir);
    return 0;
}
