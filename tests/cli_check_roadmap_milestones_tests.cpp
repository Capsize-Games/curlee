// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

class CliTestFixture
{
  public:
    [[noreturn]] static void fail(std::string_view message)
    {
        std::cerr << "FAIL: " << message << "\n";
        std::exit(1);
    }

    static CapturedRun run(std::initializer_list<std::string> args_list)
    {
        std::ostringstream captured_out;
        std::ostringstream captured_err;

        std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());

        std::vector<std::string> args(args_list);
        std::vector<char*> argv;
        argv.reserve(args.size());
        for (std::string& arg : args)
        {
            argv.push_back(arg.data());
        }

        CapturedRun result;
        result.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);

        result.out = captured_out.str();
        result.err = captured_err.str();
        return result;
    }

    static void write_file(const fs::path& path, std::string_view contents)
    {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        if (ec)
        {
            fail("failed to create directories for " + path.string());
        }

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file)
        {
            fail("failed to open file " + path.string());
        }
        file << contents;
        if (!file)
        {
            fail("failed to write file " + path.string());
        }
    }
};

int main()
{
    // #265 M6: a callee's `ensures` in an imported module enables the
    // entry module's later `requires` across the module boundary
    // (Post_A => Pre_B through the merged program).
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir =
            fs::temp_directory_path() / ("curlee_cli_compose_" + std::to_string(pid));

        CliTestFixture::write_file(
            dir / "vecwrap.curlee",
            "fn get_seven() -> Int [ ensures result == 7; ] {\n"
            "  return 7;\n"
            "}\n"
            "fn need_seven(v: Int) -> Int [ requires v == 7; ] {\n"
            "  return v;\n"
            "}\n");

        CliTestFixture::write_file(
            dir / "entry.curlee",
            "import vecwrap;\n\n"
            "fn main() -> Int {\n"
            "  let v: Int = vecwrap.get_seven();\n"
            "  return vecwrap.need_seven(v);\n"
            "}\n");

        const auto run = CliTestFixture::run(
            {"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc != 0)
        {
            CliTestFixture::fail("expected cross-module Post=>Pre chain to check clean, stderr: " +
                                 run.err);
        }
    }

    // #265 M6: the same chain with a broken link fails the build (the
    // callee's post-state does not imply the next callee's pre-state).
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir =
            fs::temp_directory_path() / ("curlee_cli_compose_bad_" + std::to_string(pid));

        CliTestFixture::write_file(
            dir / "vecwrap.curlee",
            "fn get_seven() -> Int [ ensures result == 7; ] {\n"
            "  return 7;\n"
            "}\n"
            "fn need_eight(v: Int) -> Int [ requires v == 8; ] {\n"
            "  return v;\n"
            "}\n");

        CliTestFixture::write_file(
            dir / "entry.curlee",
            "import vecwrap;\n\n"
            "fn main() -> Int {\n"
            "  let v: Int = vecwrap.get_seven();\n"
            "  return vecwrap.need_eight(v);\n"
            "}\n");

        const auto run = CliTestFixture::run(
            {"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc == 0)
        {
            CliTestFixture::fail("expected a broken Post=>Pre chain to fail check");
        }
        if (run.err.find("requires clause not satisfied") == std::string::npos)
        {
            CliTestFixture::fail("expected a requires-not-satisfied diagnostic, stderr: " +
                                 run.err);
        }
    }

    // #263 M4 + #265 M6: a `state` declaration in an imported module is
    // merged and enforced at the entry module's call sites.
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir =
            fs::temp_directory_path() / ("curlee_cli_state_mod_" + std::to_string(pid));

        CliTestFixture::write_file(
            dir / "res.curlee",
            "state File { Open, Closed }\n"
            "extern fn open_raw() -> File<Open>;\n"
            "extern fn use_open(f: File<Open>) -> Int [ requires state(f) == Open; ];\n");

        CliTestFixture::write_file(
            dir / "entry.curlee",
            "import res;\n\n"
            "fn main() -> Int {\n"
            "  let f: File<Open> = res.open_raw();\n"
            "  return res.use_open(f);\n"
            "}\n");

        const auto run = CliTestFixture::run(
            {"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc != 0)
        {
            CliTestFixture::fail("expected the merged state declaration to check clean, "
                                 "stderr: " +
                                 run.err);
        }
    }

    std::cout << "OK\n";
    return 0;
}
