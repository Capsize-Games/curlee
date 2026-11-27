// SPDX-License-Identifier: Apache-2.0
//
// The top-level `examples/` programs are the ones the README and docs
// point new users at, so they must keep passing `curlee check` and
// `curlee run` — the `llm-few-shot/` teaching set has its own harness
// (curlee_llm_few_shot_tests), but nothing exercised these files. The
// two `linear_*` files are illustrative and not executable yet (their
// headers say so): they use syntax the language does not have, so
// `check` must keep rejecting them rather than silently accepting a
// program no stage can execute.
// Usage: curlee_examples_tests <examples dir>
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

static int run_cli(const std::vector<std::string>& args_in, std::string& out,
                   std::string& err)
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
    const int rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static void expect_check_ok(const fs::path& file)
{
    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "check", file.string()}, out, err);
    if (rc != 0)
    {
        fail("check failed for " + file.string() + ":\n" + err);
    }
}

static void expect_run_ok(const fs::path& file)
{
    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "run", file.string()}, out, err);
    if (rc != 0)
    {
        fail("run failed for " + file.string() + ":\n" + err);
    }
}

static void expect_check_fails(const fs::path& file)
{
    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "check", file.string()}, out, err);
    if (rc == 0)
    {
        fail("expected check to reject " + file.string());
    }
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        fail("usage: curlee_examples_tests <examples dir>");
    }
    const fs::path dir{argv[1]};

    // Runnable examples: verified, then executed on the VM.
    for (const char* name :
         {"enum_variant_ops.curlee", "mvp_run_control_flow.curlee",
          "mvp_run_int.curlee", "pilot_budget_gate.curlee"})
    {
        const fs::path file = dir / name;
        if (!fs::is_regular_file(file))
        {
            fail("missing example: " + file.string());
        }
        expect_check_ok(file);
        expect_run_ok(file);
    }

    // Illustrative, not executable yet (see each file's header).
    for (const char* name :
         {"linear_capability.curlee", "linear_ownership.curlee"})
    {
        const fs::path file = dir / name;
        if (!fs::is_regular_file(file))
        {
            fail("missing example: " + file.string());
        }
        expect_check_fails(file);
    }

    std::cout << "OK\n";
    return 0;
}
