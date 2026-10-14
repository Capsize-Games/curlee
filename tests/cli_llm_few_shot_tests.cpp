// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// The `examples/llm-few-shot/` teaching set keeps passing `curlee
// check` and `curlee check --strict-loops` (issue #325): agent workers
// copy these files as starter templates, so a broken one propagates.
// The two `15_`/`16_` programs are rejected by design and must keep
// failing; `10_extern_fn` has no VM support (checked only);
// `11_capability` runs with its capability granted; the rest also run.
// Usage: curlee_llm_few_shot_tests <examples/llm-few-shot dir>
#include <algorithm>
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

static int run_cli(const std::vector<std::string>& args_in,
                   std::string& out, std::string& err)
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
    const int rc = curlee::cli::run(static_cast<int>(argv.size()),
                                    argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static void expect_check_ok(const fs::path& file, bool strict)
{
    std::vector<std::string> args{"curlee", "check"};
    if (strict)
    {
        args.push_back("--strict-loops");
    }
    args.push_back(file.string());
    std::string out;
    std::string err;
    const int rc = run_cli(args, out, err);
    if (rc != 0)
    {
        fail(std::string(strict ? "check --strict-loops" : "check") +
             " failed for " + file.string() + ":\n" + err);
    }
}

static void expect_check_fails(const fs::path& file)
{
    std::string out;
    std::string err;
    const int rc = run_cli({"curlee", "check", file.string()}, out,
                           err);
    if (rc == 0)
    {
        fail("expected check to reject " + file.string());
    }
}

static void expect_run_ok(const fs::path& file, bool with_cap)
{
    std::vector<std::string> args{"curlee", "run"};
    if (with_cap)
    {
        args.push_back("--cap");
        args.push_back("io.stdout");
    }
    args.push_back(file.string());
    std::string out;
    std::string err;
    const int rc = run_cli(args, out, err);
    if (rc != 0)
    {
        fail("run failed for " + file.string() + ":\n" + err);
    }
}

static bool starts_with(const std::string& s, const std::string& prefix)
{
    return s.rfind(prefix, 0) == 0;
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        fail("usage: curlee_llm_few_shot_tests <llm-few-shot dir>");
    }
    const fs::path dir{argv[1]};
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir))
    {
        if (entry.path().extension() == ".curlee")
        {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    if (files.empty())
    {
        fail("no .curlee files in " + dir.string());
    }

    for (const auto& file : files)
    {
        const std::string name = file.filename().string();
        if (starts_with(name, "15_") || starts_with(name, "16_"))
        {
            expect_check_fails(file);
            continue;
        }
        expect_check_ok(file, false);
        expect_check_ok(file, true);
        if (name == "10_extern_fn.curlee")
        {
            continue;
        }
        expect_run_ok(file, name == "11_capability.curlee");
    }

    std::cout << "OK (" << files.size() << " files)\n";
    return 0;
}
