// SPDX-License-Identifier: Apache-2.0
//
// End-to-end CLI coverage for issue #390 (error handling and collections):
// `curlee check` over happy-path fixtures, fail-closed diagnostics for
// contracts/`?` positions/ghost/fuel, `curlee run` happy and runtime-error
// paths, and `curlee build` rejection on both C targets.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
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

static fs::path repo_root()
{
    fs::path dir = fs::current_path();
    for (int i = 0; i < 8; ++i)
    {
        if (fs::exists(dir / "stdlib" / "v1" / "std" / "math.curlee"))
        {
            return dir;
        }
        dir = dir.parent_path();
    }
    fail("could not locate repository root from " +
         fs::current_path().string());
    return dir;
}

static void with_repo_stdlib(const std::function<void()>& body)
{
    const fs::path stdlib_v1_root = repo_root() / "stdlib" / "v1";
    ::setenv("CURLEE_STDLIB_ROOT", stdlib_v1_root.string().c_str(), 1);
    body();
    ::unsetenv("CURLEE_STDLIB_ROOT");
}

static void check_passes(const std::string& fixture)
{
    const std::string path = std::string("tests/fixtures/") + fixture;
    const auto run = run_cli_capture({"curlee", "check", path});
    if (run.rc != 0)
    {
        fail("expected check to pass for " + fixture + ":\n" + run.err);
    }
}

static void check_fails_with(const std::string& fixture,
                             const std::string& needle)
{
    const std::string path = std::string("tests/fixtures/") + fixture;
    const auto run = run_cli_capture({"curlee", "check", path});
    if (run.rc != 1)
    {
        fail("expected check to fail for " + fixture + " (rc=" +
             std::to_string(run.rc) + "):\n" + run.err);
    }
    expect_contains(run.err, needle, fixture);
}

static void run_succeeds_with(const std::string& fixture,
                              const std::string& needle)
{
    const std::string path = std::string("tests/fixtures/") + fixture;
    const auto run = run_cli_capture({"curlee", "run", path});
    if (run.rc != 0)
    {
        fail("expected run to succeed for " + fixture + ":\n" + run.err);
    }
    expect_contains(run.out, needle, fixture);
}

static void run_fails_with(const std::string& fixture,
                           const std::string& needle)
{
    const std::string path = std::string("tests/fixtures/") + fixture;
    const auto run = run_cli_capture({"curlee", "run", path});
    if (run.rc != 1)
    {
        fail("expected run to fail for " + fixture + " (rc=" +
             std::to_string(run.rc) + "):\n" + run.out + run.err);
    }
    expect_contains(run.err, needle, fixture);
}

static void build_fails_with(const std::string& target,
                             const std::string& fixture,
                             const std::string& needle)
{
    const std::string path = std::string("tests/fixtures/") + fixture;
    const fs::path out =
        fs::temp_directory_path() /
        ("curlee_issue390_" + target + ".c");
    const auto run = run_cli_capture(
        {"curlee", "build", "--target", target, "-o", out.string(), path});
    if (run.rc != 1)
    {
        fail("expected build --target " + target + " to fail for " +
             fixture + " (rc=" + std::to_string(run.rc) + "):\n" + run.err);
    }
    expect_contains(run.err, needle, fixture);
}

int main()
{
    with_repo_stdlib(
        []()
        {
            check_passes("check_issue390_ok.curlee");
            check_passes("check_issue390_fuel_ok.curlee");
            check_fails_with("check_issue390_try_position.curlee",
                             "verification cannot model `?` in this position "
                             "(bind the result with `let` first)");
            check_fails_with("check_issue390_option_contract.curlee",
                             "unknown predicate name 'o'");
            check_fails_with("check_issue390_ghost_try.curlee",
                             "`?` is not supported in ghost functions");
            check_fails_with("check_issue390_fuel_low.curlee",
                             "fuel bound may be exceeded");
            check_fails_with("check_issue390_fuel_unknown.curlee",
                             "no fuel cost computable for callee 'mk'");
            run_succeeds_with("run_issue390_ok.curlee", "result 42");
            run_fails_with("run_issue390_unwrap_none.curlee",
                           "option unwrap on None");
            run_fails_with("run_issue390_map_missing.curlee",
                           "map key not found: 'missing'");
            run_fails_with("run_issue390_vec_oob.curlee",
                           "vec index out of bounds");
            run_fails_with("run_issue390_vec_capacity.curlee",
                           "vec capacity exceeded");
            run_fails_with("run_issue390_vec_oob.curlee",
                           "vec index out of bounds");
            run_fails_with("run_issue390_vec_capacity.curlee",
                           "vec capacity exceeded");
            build_fails_with("freestanding-c", "build_issue390_try.curlee",
                             "type 'Option' is not supported in freestanding "
                             "target");
            build_fails_with("hosted-c", "build_issue390_try.curlee",
                             "type 'Option' is not supported in hosted "
                             "target");
        });
    return 0;
}
