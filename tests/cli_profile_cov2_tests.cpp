// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for profile-adjacent verification edges: a repeat-hidden
// call without fuel fails closed, a run without the required
// capability reports the grant hint, and a seeded RNG run with text
// profile output reports the seed.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <variant>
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

static int run_cli_capture(const std::vector<std::string>& argv_storage,
                           std::string& out, std::string& err)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_out = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args = argv_storage;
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

static void check_repeat_value_call_cost_fails_closed()
{
    // `[helper(); 2]` with a fuel-less callee: the repeat value's cost
    // is a Diagnostic from the cost_model.cpp repeat arm, so the
    // verifier fails closed instead of pricing the call at zero.
    const std::string source =
        "fn helper() -> Int { return 1; }\n"
        "fn main() -> Int [ fuel 100; ] {\n"
        "  let a: [Int; 2] = [helper(); 2];\n"
        "  return a[0];\n"
        "}\n";
    const auto lexed = curlee::lexer::lex(source);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(
            lexed))
    {
        fail("repeat fixture did not lex");
    }
    const auto& tokens =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail("repeat fixture did not parse");
    }
    auto program =
        std::get<curlee::parser::Program>(std::move(parsed));
    auto typed = curlee::types::type_check(program);
    if (!std::holds_alternative<curlee::types::TypeInfo>(typed))
    {
        fail("repeat fixture did not type-check");
    }
    const auto result = curlee::verification::verify(
        program, std::get<curlee::types::TypeInfo>(std::move(typed)));
    if (std::holds_alternative<curlee::verification::Verified>(result))
    {
        fail("expected a repeat-hidden call without fuel to fail");
    }
    bool found = false;
    for (const auto& diagnostic :
         std::get<std::vector<curlee::diag::Diagnostic>>(result))
    {
        if (diagnostic.message.find("no fuel cost computable") !=
            std::string::npos)
        {
            found = true;
        }
    }
    if (!found)
    {
        fail("expected 'no fuel cost computable' for repeat value");
    }
}

static void check_run_without_capability_reports_grant_hint()
{
    // `run` without the required `--cap` fails in the capability loop
    // with the grant hint (also pinned by run_missing_stdout_cap).
    const fs::path needs_cap = find_repo_relative(
        fs::path("tests") / "fixtures" / "r.curlee");
    std::string out;
    std::string err;
    const int rc = run_cli_capture(
        {"curlee", "run", needs_cap.string()}, out, err);
    if (rc == 0)
    {
        fail("expected run without capability to fail");
    }
    expect_contains(err, "capability not granted: io.stdout", "stderr");
    expect_contains(err, "grant it with: curlee run --cap io.stdout",
                    "stderr");
}

static void check_seeded_text_profile_reports_seed()
{
    const fs::path rng_seeded = find_repo_relative(
        fs::path("tests") / "fixtures" / "run_rng_seeded.curlee");

    // Seeded RNG run with text profile output reports the seed.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "run", "--cap",
                                        "rng.seeded", "--seed", "123",
                                        "--profile",
                                        rng_seeded.string()},
                                       out, err);
        if (rc != 0)
        {
            fail("expected seeded text-profile run to succeed; "
                 "stderr=" + err);
        }
        expect_contains(out, "rng_seed=123", "stdout");
    }
}

int main()
{
    check_seeded_text_profile_reports_seed();
    check_repeat_value_call_cost_fails_closed();
    check_run_without_capability_reports_grant_hint();

    std::cout << "OK\n";
    return 0;
}
