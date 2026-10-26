// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Integer `/`/`%` never trap (issue #326): a zero divisor or the
// `INT64_MIN / -1` overflow is a clean runtime error on the VM and a
// `curlee_divmod_guard` panic in emitted C — never SIGFPE — while
// ordinary divisions keep truncating toward zero.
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
           ("curlee_cli_divmod_guard_" + name + "_" +
            std::to_string(pid));
}

static std::string write_program(const std::string& name,
                                 const std::string& src)
{
    const fs::path dir = test_dir(name);
    const fs::path file = dir / "t.curlee";
    write_file(file, src);
    return file.string();
}

static void expect_run_error(const std::string& name,
                             const std::string& src,
                             const std::string& diag)
{
    const std::string file = write_program(name, src);
    const auto ran = run_cli_capture({"curlee", "run", file});
    if (ran.rc == 0)
    {
        fail("expected run to fail for " + name + ": " + ran.out);
    }
    expect_contains(ran.err, diag, "stderr");
}

static void check_overflow_cases()
{
    const std::string div_src = "fn main() -> Int {\n"
                                "  let m: Int = -9223372036854775807 - 1;\n"
                                "  return m / -1;\n"
                                "}\n";
    expect_run_error("div_overflow", div_src,
                     "integer division overflow");
    const std::string mod_src = "fn main() -> Int {\n"
                                "  let m: Int = -9223372036854775807 - 1;\n"
                                "  return m % -1;\n"
                                "}\n";
    expect_run_error("mod_overflow", mod_src,
                     "integer modulo overflow");
}

static void check_zero_cases()
{
    const std::string div_src = "fn f(x: Int) -> Int { return 10 / x; }\n"
                                "fn main() -> Int { return f(0); }\n";
    expect_run_error("div_zero", div_src, "divide by zero");
    const std::string mod_src = "fn f(x: Int) -> Int { return 10 % x; }\n"
                                "fn main() -> Int { return f(0); }\n";
    expect_run_error("mod_zero", mod_src, "modulo by zero");
}

static void check_truncating_cases()
{
    const std::string src = "fn main() -> Int {\n"
                            "  return (100 / 7) * 10 + (100 % 7);\n"
                            "}\n";
    const std::string file = write_program("trunc", src);
    const auto ran = run_cli_capture({"curlee", "run", file});
    if (ran.rc != 0)
    {
        fail("run failed for truncating division:\n" + ran.err);
    }
    expect_contains(ran.out, "result 142", "stdout");
}

static void check_build_guards()
{
    const std::string src = "fn f(x: Int) -> Int { return 10 / x; }\n"
                            "fn main() -> Int { return f(2); }\n";
    const std::string file = write_program("guard_text", src);
    const fs::path out = fs::path(file).parent_path() / "out.c";
    const auto built = run_cli_capture(
        {"curlee", "build", file, "-o", out.string()});
    if (built.rc != 0)
    {
        fail("build failed for guarded division:\n" + built.err);
    }
    std::ifstream in(out, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    expect_contains(buffer.str(), "curlee_divmod_guard",
                    "emitted C");
    expect_contains(buffer.str(), "INT64_MIN", "emitted C");
}

int main()
{
    check_overflow_cases();
    check_zero_cases();
    check_truncating_cases();
    check_build_guards();
    std::cout << "OK\n";
    return 0;
}
