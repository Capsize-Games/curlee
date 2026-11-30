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

static int run_cli(const std::vector<std::string>& argv_storage,
                   std::string& out, std::string& err)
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
    const int rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());
    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);
    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static void write_all(const std::filesystem::path& path,
                      const std::string& contents)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        throw std::runtime_error(
            "failed to open file for writing: " + path.string());
    }
    out << contents;
}

static std::string slurp(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        throw std::runtime_error("failed to open file: " +
                                 path.string());
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

static void expect_fail_contains(
    const std::vector<std::string>& argv_storage,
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
        fail("expected stderr to contain '" +
             std::string(needle) + "' for " + what +
             "\nactual stderr: " + err);
    }
}

namespace fs = std::filesystem;

struct Fixture
{
    fs::path dir;
    fs::path pkg_hello;
    fs::path pkg_math;
    fs::path entry;
    fs::path lock_path;
};

static Fixture make_fixture()
{
    Fixture fx;
    fx.dir = fs::temp_directory_path() / "curlee_cli_package_tests";
    fs::remove_all(fx.dir);
    fs::create_directories(fx.dir);
    fx.pkg_hello = fx.dir / "pkgs" / "hello";
    fx.pkg_math = fx.dir / "pkgs" / "mathx";
    write_all(fx.pkg_hello / "curlee.package",
              "CURLEE_PACKAGE_V1\nformat_version=1\n"
              "name=hello\nversion=1.0.0\n");
    write_all(fx.pkg_hello / "greet.curlee",
              "fn greet() -> Int {\n  return 40;\n}\n");
    write_all(fx.pkg_math / "curlee.package",
              "CURLEE_PACKAGE_V1\nformat_version=1\n"
              "name=mathx\nversion=0.2.1\n");
    write_all(fx.pkg_math / "calc.curlee",
              "fn two() -> Int {\n  return 2;\n}\n");
    fx.entry = fx.dir / "app" / "main.curlee";
    write_all(fx.entry,
              "import pkg.hello.greet;\nimport pkg.mathx.calc;\n\n"
              "fn main() -> Int {\n  return pkg.hello.greet.greet() "
              "+ pkg.mathx.calc.two();\n}\n");
    fx.lock_path = fx.dir / "app" / "deps.lock";
    return fx;
}

static void test_verify_check_run(const Fixture& fx)
{
    std::string out;
    std::string err;
    int rc = run_cli({"curlee", "package", "verify",
                      fx.pkg_hello.string()},
                     out, err);
    if (rc != 0)
    {
        fail("expected package verify to succeed; stderr: " + err);
    }
    if (out.find("hello@1.0.0") == std::string::npos)
    {
        fail("expected package verify to print name@version, got: " +
             out);
    }
    rc = run_cli({"curlee", "check", "--package",
                  fx.pkg_hello.string(), "--package",
                  fx.pkg_math.string(), fx.entry.string()},
                 out, err);
    if (rc != 0)
    {
        fail("expected check with packages to succeed; stderr: " +
             err);
    }
    rc = run_cli({"curlee", "run",
                  "--package=" + fx.pkg_hello.string(), "--package",
                  fx.pkg_math.string(), fx.entry.string()},
                 out, err);
    if (rc != 0)
    {
        fail("expected run with packages to succeed; stderr: " + err);
    }
}

static void test_deps_lock(const Fixture& fx)
{
    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "deps", "lock", "--package",
                            fx.pkg_hello.string(), "--package",
                            fx.pkg_math.string(), fx.entry.string(),
                            fx.lock_path.string()},
                           out, err);
    if (rc != 0)
    {
        fail("expected deps lock with packages to succeed; "
             "stderr: " +
             err);
    }
    const std::string lock_body = slurp(fx.lock_path);
    if (lock_body.find("pkg/hello@1.0.0/greet:") ==
            std::string::npos ||
        lock_body.find("pkg/mathx@0.2.1/calc:") == std::string::npos)
    {
        fail("expected lockfile pkg pins, got: " + lock_body);
    }
    const int verify_rc = run_cli({"curlee", "deps", "verify",
                                   "--package", fx.pkg_hello.string(),
                                   "--package", fx.pkg_math.string(),
                                   fx.entry.string(),
                                   fx.lock_path.string()},
                                  out, err);
    if (verify_rc != 0)
    {
        fail("expected deps verify with packages to succeed; "
             "stderr: " +
             err);
    }
}

static void test_tamper_and_missing(const Fixture& fx)
{
    write_all(fx.pkg_hello / "greet.curlee",
              "fn greet() -> Int {\n  return 1;\n}\n");
    expect_fail_contains({"curlee", "deps", "verify", "--package",
                          fx.pkg_hello.string(), "--package",
                          fx.pkg_math.string(), fx.entry.string(),
                          fx.lock_path.string()},
                         "deps verify failed: imports mismatch",
                         "tampered packaged module");
    write_all(fx.pkg_hello / "greet.curlee",
              "fn greet() -> Int {\n  return 40;\n}\n");
    expect_fail_contains({"curlee", "check", fx.entry.string()},
                         "package not found: 'hello'",
                         "check without --package");
    expect_fail_contains({"curlee", "check", "--package",
                          fx.pkg_math.string(), fx.entry.string()},
                         "package not found: 'hello'",
                         "check with only the other package");
}

static void test_symlink_escape(const Fixture& fx)
{
    const fs::path outside = fx.dir / "outside.curlee";
    write_all(outside, "fn greet() -> Int {\n  return 99;\n}\n");
    const fs::path link = fx.pkg_hello / "escape.curlee";
    std::error_code ec;
    fs::create_symlink(outside, link, ec);
    if (!ec)
    {
        const fs::path escape_entry = fx.dir / "escape_main.curlee";
        write_all(escape_entry,
                  "import pkg.hello.escape;\n\n"
                  "fn main() -> Int {\n"
                  "  return pkg.hello.escape.greet();\n}\n");
        expect_fail_contains(
            {"curlee", "check", "--package", fx.pkg_hello.string(),
             escape_entry.string()},
            "invalid package import: 'pkg.hello.escape'",
            "symlink escape");
        fs::remove(link);
    }
}

static void test_many_packages_single_check()
{
    // Four package roots in one command: the later pushes reuse vector
    // capacity instead of reallocating, and the long heap-allocated
    // names exercise the string-copy arms.
    const fs::path dir =
        fs::temp_directory_path() / "curlee_cli_package_many_tests";
    fs::remove_all(dir);
    std::vector<std::string> package_args;
    std::string imports;
    std::string total;
    for (int i = 0; i < 4; ++i)
    {
        const std::string name = "extraordinarypackage" + std::to_string(i) +
                                 "withalongname";
        const std::string mod = "m" + std::to_string(i);
        const std::string fun = "f" + std::to_string(i);
        const fs::path pkg = dir / "pkgs" / name;
        write_all(pkg / "curlee.package",
                  "CURLEE_PACKAGE_V1\nformat_version=1\n"
                  "name=" +
                      name + "\nversion=1.0.0\n");
        write_all(pkg / (mod + ".curlee"),
                  "fn " + fun + "() -> Int {\n  return " +
                      std::to_string(i) + ";\n}\n");
        package_args.push_back("--package");
        package_args.push_back(pkg.string());
        imports += "import pkg." + name + "." + mod + ";\n";
        total += (i == 0 ? "" : " + ") + ("pkg." + name + "." + mod + "." +
                                          fun + "()");
    }
    const fs::path entry = dir / "app" / "main.curlee";
    write_all(entry, imports + "\nfn main() -> Int {\n  return " + total +
                         ";\n}\n");
    std::vector<std::string> argv = {"curlee", "check"};
    argv.insert(argv.end(), package_args.begin(), package_args.end());
    argv.push_back(entry.string());
    std::string out;
    std::string err;
    const int rc = run_cli(argv, out, err);
    fs::remove_all(dir);
    if (rc != 0)
    {
        fail("expected check with four packages to succeed; stderr: " +
             err);
    }
}

static void test_bad_manifests(const Fixture& fx)
{
    const fs::path evil = fx.dir / "pkgs" / "evil";
    write_all(evil / "curlee.package",
              "CURLEE_PACKAGE_V1\nformat_version=1\n"
              "name=../evil\nversion=1.0.0\n");
    write_all(evil / "x.curlee", "fn x() -> Int {\n  return 0;\n}\n");
    expect_fail_contains({"curlee", "package", "verify",
                          evil.string()},
                         "invalid package name",
                         "traversal package name");
    expect_fail_contains({"curlee", "check", "--package",
                          evil.string(), fx.entry.string()},
                         "invalid package name",
                         "check with traversal package");
    const fs::path badver = fx.dir / "pkgs" / "badver";
    write_all(badver / "curlee.package",
              "CURLEE_PACKAGE_V1\nformat_version=1\n"
              "name=badver\nversion=1.0\n");
    expect_fail_contains({"curlee", "package", "verify",
                          badver.string()},
                         "invalid package version",
                         "bad package version");
    const fs::path missing = fx.dir / "pkgs" / "missing";
    fs::create_directories(missing);
    expect_fail_contains({"curlee", "package", "verify",
                          missing.string()},
                         "failed to open package manifest",
                         "missing manifest");
}

int main()
{
    unsetenv("CURLEE_STDLIB_ROOT");
    const Fixture fx = make_fixture();
    test_verify_check_run(fx);
    test_deps_lock(fx);
    test_many_packages_single_check();
    test_tamper_and_missing(fx);
    test_symlink_escape(fx);
    test_bad_manifests(fx);
    fs::remove_all(fx.dir);
    return 0;
}
