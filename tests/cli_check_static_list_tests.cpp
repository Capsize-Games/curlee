// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// A list-initialised `static` array is mutable (issue #318): only
// `const` arrays are immutable, so a store into one checks, takes
// effect at runtime, and leaves no stale initial-value facts behind.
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
    result.rc = curlee::cli::run(static_cast<int>(argv.size()),
                                 argv.data());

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
        fail("cannot create directories for " + path.string());
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        fail("cannot open file: " + path.string());
    }
    f << contents;
}

static fs::path test_dir(const std::string& name)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    return fs::temp_directory_path() /
           ("curlee_cli_static_list_" + name + "_" +
            std::to_string(pid));
}

static CapturedRun check_program(const std::string& name,
                                 const std::string& src)
{
    const fs::path dir = test_dir(name);
    write_file(dir / "t.curlee", src);
    return run_cli_capture({"curlee", "check",
                            (dir / "t.curlee").string()});
}

static CapturedRun run_program(const std::string& name,
                               const std::string& src)
{
    const fs::path dir = test_dir(name);
    write_file(dir / "t.curlee", src);
    return run_cli_capture({"curlee", "run",
                            (dir / "t.curlee").string()});
}

static void check_static_list_store()
{
    const std::string src = "static t: [Int; 2] = [1, 2];\n"
                            "fn set() -> Unit { t[0] = 5; return; }\n"
                            "fn main() -> Int { set(); return t[0]; }\n";
    const auto checked = check_program("static_list_write", src);
    if (checked.rc != 0)
    {
        fail("store into list-initialised static rejected:\n" +
             checked.err);
    }
    const auto ran = run_program("static_list_write_run", src);
    expect_contains(ran.out, "result 5", "stdout");
}

static void check_no_stale_initial_fact()
{
    const auto checked = check_program(
        "static_list_no_stale_fact",
        "static t: [Int; 2] = [1, 2];\n"
        "fn set() -> Unit { t[0] = 5; return; }\n"
        "fn get() -> Int [\n"
        "  ensures result == 1;\n"
        "] {\n"
        "  set();\n"
        "  return t[0];\n"
        "}\n"
        "fn main() -> Int { return get(); }\n");
    if (checked.rc == 0)
    {
        fail("initial value of a written static stayed provable");
    }
    expect_contains(checked.err, "ensures clause not satisfied",
                    "stderr");
}

int main()
{
    check_static_list_store();
    check_no_stale_initial_fact();
    std::cout << "OK\n";
    return 0;
}
