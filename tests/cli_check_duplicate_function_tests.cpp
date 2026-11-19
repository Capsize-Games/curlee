// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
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
    result.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    result.out = captured_out.str();
    result.err = captured_err.str();
    return result;
}

static void expect_contains(
    const std::string& haystack,
    const std::string& needle,
    const std::string& what
)
{
    if (haystack.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle + "'\n---\n" + haystack + "\n---");
    }
}

static void expect_empty(const std::string& s, const std::string& what)
{
    if (!s.empty())
    {
        fail("expected " + what + " to be empty\n---\n" + s + "\n---");
    }
}

static void write_file(const fs::path& path, const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string() + ": " + ec.message());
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

static void check_duplicate_imported_enum()
{
    const auto pid = static_cast<unsigned long>(::getpid());
    const fs::path dir = fs::temp_directory_path() /
                         ("curlee_cli_dup_enum_" + std::to_string(pid));
    write_file(
        dir / "entry.curlee",
        "import a;\nimport b;\n\nfn main() -> Int {\n  return 0;\n}\n");
    write_file(dir / "a.curlee",
               "enum Dup {\n  X;\n}\nenum Solo {\n  Y;\n}\n");
    write_file(dir / "b.curlee", "enum Dup {\n  Z;\n}\n");

    const auto run =
        run_cli_capture({"curlee", "check", (dir / "entry.curlee").string()});
    if (run.rc != 1)
    {
        fail("expected error exit code for duplicate imported enum");
    }
    expect_empty(run.out, "stdout");
    expect_contains(run.err, "duplicate enum across modules: 'Dup'", "stderr");
}

static void check_duplicate_imported_struct()
{
    const auto pid = static_cast<unsigned long>(::getpid());
    const fs::path dir = fs::temp_directory_path() /
                         ("curlee_cli_dup_struct_" + std::to_string(pid));
    write_file(
        dir / "entry.curlee",
        "import a;\nimport b;\n\nfn main() -> Int {\n  return 0;\n}\n");
    write_file(dir / "a.curlee", "struct Dup {\n  x: Int;\n}\n");
    write_file(dir / "b.curlee", "struct Dup {\n  y: Int;\n}\n");

    const auto run = run_cli_capture(
        {"curlee", "check", (dir / "entry.curlee").string()});
    if (run.rc != 1)
    {
        fail("expected error exit code for duplicate imported struct");
    }
    expect_empty(run.out, "stdout");
    expect_contains(run.err, "duplicate struct across modules: 'Dup'",
                    "stderr");
}

static void check_duplicate_imported_static()
{
    const auto pid = static_cast<unsigned long>(::getpid());
    const fs::path dir = fs::temp_directory_path() /
                         ("curlee_cli_dup_static_" + std::to_string(pid));
    write_file(
        dir / "entry.curlee",
        "import a;\nimport b;\n\nfn main() -> Int {\n  return 0;\n}\n");
    write_file(dir / "a.curlee", "static s: Int = 1;\n");
    write_file(dir / "b.curlee", "static s: Int = 2;\n");

    const auto run =
        run_cli_capture({"curlee", "check", (dir / "entry.curlee").string()});
    if (run.rc != 1)
    {
        fail("expected error exit code for duplicate imported static");
    }
    expect_empty(run.out, "stdout");
    expect_contains(run.err, "duplicate static across modules: 's'", "stderr");
}

static void check_duplicate_imported_const()
{
    const auto pid = static_cast<unsigned long>(::getpid());
    const fs::path dir = fs::temp_directory_path() /
                         ("curlee_cli_dup_const_" + std::to_string(pid));
    write_file(
        dir / "entry.curlee",
        "import a;\nimport b;\n\nfn main() -> Int {\n  return 0;\n}\n");
    write_file(dir / "a.curlee", "const DUP: Int = 1;\n");
    write_file(dir / "b.curlee", "const DUP: Int = 2;\n");

    const auto run =
        run_cli_capture({"curlee", "check", (dir / "entry.curlee").string()});
    if (run.rc != 1)
    {
        fail("expected error exit code for duplicate imported const");
    }
    expect_empty(run.out, "stdout");
    expect_contains(run.err, "duplicate const across modules: 'DUP'",
                    "stderr");
}

static void check_define_imported_const_collision()
{
    const auto pid = static_cast<unsigned long>(::getpid());
    const fs::path dir = fs::temp_directory_path() /
                         ("curlee_cli_define_const_" + std::to_string(pid));
    write_file(dir / "a.curlee", "const BUF: Int = 8;\n");
    write_file(
        dir / "entry.curlee",
        "import a;\n\nfn main() -> Int {\n  return 0;\n}\n");

    const auto run = run_cli_capture({
        "curlee", "check", "--define", "BUF=16",
        (dir / "entry.curlee").string()});
    if (run.rc != 1)
    {
        fail("expected error exit code for --define "
             "colliding with imported const");
    }
    expect_empty(run.out, "stdout");
    expect_contains(run.err, "const 'BUF' collides with a --define", "stderr");
}

int main()
{
    // check: duplicate function name across imported modules.
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir =
            fs::temp_directory_path() / ("curlee_cli_dup_fn_" + std::to_string(pid));

        // Entry imports a and b; both define foo().
        write_file(
            dir / "entry.curlee",
            "import a;\nimport b;\n\nfn main() -> Int {\n  return 0;\n}\n"
        );

        write_file(dir / "a.curlee", "fn foo() -> Int {\n  return 1;\n}\n");
        write_file(dir / "b.curlee", "fn foo() -> Int {\n  return 2;\n}\n");

        const auto run = run_cli_capture({"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc != 1)
        {
            fail("expected error exit code for duplicate imported function");
        }

        expect_empty(run.out, "stdout");
        expect_contains(run.err, "error:", "stderr");
        expect_contains(run.err, "duplicate function across modules: 'foo'", "stderr");
        expect_contains(run.err, "conflict while importing", "stderr");
    }

    check_duplicate_imported_enum();

    check_duplicate_imported_struct();

    check_duplicate_imported_static();

    check_duplicate_imported_const();

    check_define_imported_const_collision();

    // check: an entry-level state declaration seeds the merge set (the
    // seen_states loop body runs) and the merged program still checks.
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir =
            fs::temp_directory_path() / ("curlee_cli_entry_state_" + std::to_string(pid));
        write_file(dir / "entry.curlee",
                   "import m;\nstate File { Open, Closed }\n\n"
                   "fn main() -> Int {\n  return 0;\n}\n");
        write_file(dir / "m.curlee", "fn helper() -> Int {\n  return 1;\n}\n");

        const auto run = run_cli_capture(
            {"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc != 0)
        {
            fail("expected check to pass with an entry-level state declaration:\n" + run.err);
        }
        expect_empty(run.out, "stdout");
    }

    // check: an entry-level multi-segment interface path builds a dotted
    // key while merging.
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir =
            fs::temp_directory_path() / ("curlee_cli_iface_path_" + std::to_string(pid));
        write_file(dir / "entry.curlee",
                   "import foo.bar;\ninterface foo.bar {\n  fn get() -> Int;\n}\n\n"
                   "fn main() -> Int {\n  return 0;\n}\n");
        write_file(dir / "foo" / "bar.curlee",
                   "fn get() -> Int {\n  return 7;\n}\n");

        const auto run = run_cli_capture(
            {"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc != 0)
        {
            fail("expected check to pass with a dotted interface path:\n" + run.err);
        }
        expect_empty(run.out, "stdout");
    }

    // check: duplicate state machine across imported modules.
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir =
            fs::temp_directory_path() / ("curlee_cli_dup_state_" + std::to_string(pid));
        write_file(dir / "entry.curlee",
                   "import s1;\nimport s2;\n\nfn main() -> Int {\n  return 0;\n}\n");
        write_file(dir / "s1.curlee",
                   "state File { Open, Closed }\nfn helper1() -> Int {\n  return 1;\n}\n");
        write_file(dir / "s2.curlee",
                   "state File { Open, Closed }\nfn helper2() -> Int {\n  return 2;\n}\n");

        const auto run = run_cli_capture(
            {"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc != 1)
        {
            fail("expected error exit code for duplicate imported state");
        }
        expect_empty(run.out, "stdout");
        expect_contains(run.err, "duplicate state across modules: 'File'", "stderr");
    }

    // check: duplicate interface across imported modules.
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir =
            fs::temp_directory_path() / ("curlee_cli_dup_iface_" + std::to_string(pid));
        write_file(dir / "entry.curlee",
                   "import a;\nimport b;\ninterface b {\n  fn f() -> Int;\n}\n\n"
                   "fn main() -> Int {\n  return 0;\n}\n");
        write_file(dir / "a.curlee",
                   "import b;\ninterface b {\n  fn f() -> Int;\n}\n"
                   "fn helper() -> Int {\n  return 1;\n}\n");
        write_file(dir / "b.curlee", "fn f() -> Int {\n  return 2;\n}\n");

        const auto run = run_cli_capture(
            {"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc != 1)
        {
            fail("expected error exit code for duplicate imported interface");
        }
        expect_empty(run.out, "stdout");
        expect_contains(run.err, "duplicate interface across modules: 'b'", "stderr");
    }

    // check: an imported module's equiv declarations merge into the entry
    // program and verify there.
    {
        const auto pid = static_cast<unsigned long>(::getpid());
        const fs::path dir =
            fs::temp_directory_path() / ("curlee_cli_merge_equiv_" + std::to_string(pid));
        write_file(dir / "entry.curlee",
                   "import m;\n\nfn main() -> Int {\n  return 0;\n}\n");
        write_file(dir / "m.curlee",
                   "fn old_sum(v: Int) -> Int {\n  return v;\n}\n"
                   "fn new_sum(v: Int) -> Int {\n  return v + 0;\n}\n"
                   "equiv new_sum == old_sum forall v: Int;\n");

        const auto run = run_cli_capture(
            {"curlee", "check", (dir / "entry.curlee").string()});
        if (run.rc != 0)
        {
            fail("expected check to pass with a merged equiv declaration:\n" + run.err);
        }
        expect_empty(run.out, "stdout");
    }

    return 0;
}
