// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage for the CLI interface-merge region (cli_impl.ipp): every
// arm of the imported-interface loop, both outcomes each.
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

static CapturedRun run_cli_capture(
    const std::vector<std::string>& args_in)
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
    result.rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    result.out = captured_out.str();
    result.err = captured_err.str();
    return result;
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

static void expect_empty(const std::string& s, const std::string& what)
{
    if (!s.empty())
    {
        fail("expected " + what + " to be empty\n---\n" + s + "\n---");
    }
}

static void write_file(const fs::path& path,
                       const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create dirs: " + ec.message());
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

static fs::path case_dir(const std::string& tag)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    return fs::temp_directory_path() /
           ("curlee_cli_iface_cov_" + tag + "_" + std::to_string(pid));
}

// A single-segment interface declared by an imported module merges
// (no dot appended, push succeeds) and checks clean.
static void check_single_element_merges()
{
    const fs::path dir = case_dir("single");
    write_file(dir / "entry.curlee",
               "import svc;\nimport svcuser;\n\n"
               "fn main() -> Int {\n  return svc.get();\n}\n");
    write_file(dir / "svc.curlee",
               "fn get() -> Int {\n  return 3;\n}\n");
    write_file(dir / "svcuser.curlee",
               "import svc;\ninterface svc {\n"
               "  fn get() -> Int;\n}\n"
               "fn helper() -> Int {\n  return 1;\n}\n");
    const auto run = run_cli_capture(
        {"curlee", "check", (dir / "entry.curlee").string()});
    if (run.rc != 0)
    {
        fail("expected check to pass:\n" + run.err);
    }
    expect_empty(run.out, "stdout");
}

// A multi-segment interface declared by an imported module merges
// (the dotted key is built with the '.' arm) and checks clean.
static void check_multi_element_merges()
{
    const fs::path dir = case_dir("multi");
    write_file(dir / "entry.curlee",
               "import mid;\nimport foo.bar;\n\n"
               "fn main() -> Int {\n  return 0;\n}\n");
    write_file(dir / "mid.curlee",
               "import foo.bar;\ninterface foo.bar {\n"
               "  fn get() -> Int;\n}\n"
               "fn helper() -> Int {\n  return 1;\n}\n");
    write_file(dir / "foo" / "bar.curlee",
               "fn get() -> Int {\n  return 7;\n}\n");
    const auto run = run_cli_capture(
        {"curlee", "check", (dir / "entry.curlee").string()});
    if (run.rc != 0)
    {
        fail("expected check to pass:\n" + run.err);
    }
    expect_empty(run.out, "stdout");
}

// A repeated interface path across entry and import is rejected.
static void check_duplicate_errors()
{
    const fs::path dir = case_dir("dup");
    write_file(dir / "entry.curlee",
               "import d1;\nimport d2;\nimport dupmod;\n"
               "interface dupmod {\n  fn f() -> Int;\n}\n\n"
               "fn main() -> Int {\n  return 0;\n}\n");
    write_file(dir / "d1.curlee",
               "import dupmod;\ninterface dupmod {\n"
               "  fn f() -> Int;\n}\n"
               "fn helper() -> Int {\n  return 1;\n}\n");
    write_file(dir / "d2.curlee",
               "fn helper2() -> Int {\n  return 2;\n}\n");
    write_file(dir / "dupmod.curlee",
               "fn f() -> Int {\n  return 3;\n}\n");
    const auto run = run_cli_capture(
        {"curlee", "check", (dir / "entry.curlee").string()});
    if (run.rc != 1)
    {
        fail("expected error exit code for duplicate interface");
    }
    expect_empty(run.out, "stdout");
    expect_contains(run.err, "duplicate interface across modules",
                    "stderr");
}

int main()
{
    check_single_element_merges();
    check_multi_element_merges();
    check_duplicate_errors();
    std::cout << "cli_cov_tests: all passed\n";
    return 0;
}
