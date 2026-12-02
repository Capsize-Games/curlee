// SPDX-License-Identifier: Apache-2.0
// CLI coverage for --max-memory (issue #379): flag parsing plus an
// end-to-end over-budget run through the real CLI.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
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

static int run_cli_capture(std::vector<std::string> argv_storage, std::string& out,
                           std::string& err)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_out = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (auto& s : argv_storage)
    {
        argv.push_back(s.data());
    }

    const int rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static void expect_usage_error(const std::vector<std::string>& args,
                               const std::string& needle, const char* what)
{
    std::string out;
    std::string err;
    const int rc = run_cli_capture(args, out, err);
    if (rc != 2)
    {
        fail(std::string("expected usage exit code for ") + what);
    }
    if (err.find(needle) == std::string::npos)
    {
        fail(std::string("expected stderr to mention '") + needle +
             "' for " + what + "; stderr=" + err);
    }
}

int main()
{
    const fs::path run_success =
        find_repo_relative(fs::path("tests") / "fixtures" / "run_success.curlee");
    const fs::path run_array_vm = find_repo_relative(
        fs::path("tests") / "fixtures" / "run_array_vm.curlee");

    // A trivial program succeeds under the default budget.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "run", run_success.string()}, out, err);
        if (rc != 0)
        {
            fail("expected run to succeed under the default budget; stderr=" + err);
        }
        if (out.find("curlee run: result") == std::string::npos)
        {
            fail("expected stdout to contain run result");
        }
    }

    // An explicit generous budget also succeeds.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "run", "--max-memory", "1000000", run_success.string()}, out, err);
        if (rc != 0)
        {
            fail("expected run to succeed with a generous budget; stderr=" + err);
        }
    }

    // A tiny budget fails the array program with an out-of-memory error.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "run", "--max-memory", "16", run_array_vm.string()}, out, err);
        if (rc == 0)
        {
            fail("expected run to fail under a tiny memory budget");
        }
        if (err.find("out of memory") == std::string::npos)
        {
            fail("expected stderr to mention 'out of memory'; stderr=" + err);
        }
    }

    // The `=` form behaves the same.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "run", "--max-memory=16", run_array_vm.string()}, out, err);
        if (rc == 0)
        {
            fail("expected run to fail under --max-memory=16");
        }
        if (err.find("out of memory") == std::string::npos)
        {
            fail("expected stderr to mention 'out of memory'; stderr=" + err);
        }
    }

    // Flag parsing errors mirror --fuel diagnostics.
    expect_usage_error({"curlee", "run", "--max-memory"},
                       "error: expected integer after --max-memory",
                       "a missing --max-memory value");
    expect_usage_error({"curlee", "run", "--max-memory", "abc", run_success.string()},
                       "error: expected non-negative integer for --max-memory",
                       "an invalid --max-memory value");
    expect_usage_error({"curlee", "run", "--max-memory=12x", run_success.string()},
                       "error: expected non-negative integer for --max-memory=",
                       "a partially-valid --max-memory= value");

    std::cout << "OK\n";
    return 0;
}
