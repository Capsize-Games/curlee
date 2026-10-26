// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for JSON narrowing diagnostics and the fuel accounting
// oracle: strict narrowing-store failures render as JSON, a passing
// check with an extern notice renders a note, and the tight/zero/
// compound/huge fuel bounds skip the drift advisory quietly.
#include <cstdlib>
#include <curlee/bundle/bundle.h>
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

static fs::path temp_path(const std::string& name)
{
    return fs::temp_directory_path() / name;
}

static void write_text_file(const fs::path& path,
                            const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string());
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        fail("failed to open file for writing: " + path.string());
    }
    out << contents;
    if (!out)
    {
        fail("failed to write file: " + path.string());
    }
}

static void check_json_narrowing_failure()
{
    // JSON diagnostics: strict narrowing-store failures render too.
    {
        const fs::path dir =
            temp_path("curlee_cli_impl_gaps_jsonnarrow");
        fs::remove_all(dir);
        write_text_file(dir / "main.curlee",
                        "fn main() -> Int {\n"
                        "  let t: [U8; 8] = [0; 8];\n"
                        "  let i: Int = 0;\n"
                        "  let v: Int = 0;\n"
                        "  while (i < 8) { t[0] = v; v = v + 1; i = i + 1; }\n"
                        "  return 0;\n"
                        "}\n");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", "--strict-loops", "--diag-format",
             "json", (dir / "main.curlee").string()},
            out, err);
        if (rc != 1)
        {
            fail("expected strict narrowing JSON check to fail");
        }
        expect_contains(err, "not proven in range", "stderr");
        fs::remove_all(dir);
    }
}

static void check_json_extern_note()
{
    // JSON diagnostics: a passing check with an extern notice renders a
    // "note"-severity diagnostic.
    {
        const fs::path fixture =
            find_repo_relative(fs::path("tests") / "fixtures" /
                               "check_extern_assumed.curlee");
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", "--diag-format", "json",
             fixture.string()},
            out, err);
        if (rc != 0)
        {
            fail("expected JSON check to pass for the notice fixture");
        }
        expect_contains(err, "\"severity\":\"note\"", "stderr");
        expect_contains(err, "contract assumed, not verified",
                        "stderr");
    }
}

static fs::path write_fuel_fixtures()
{
    const fs::path dir = temp_path("curlee_cli_impl_gaps_fuel");
    fs::remove_all(dir);
    write_text_file(dir / "loop.curlee",
                    "fn main() -> Int\n"
                    "  [ fuel 144; ]\n"
                    "{\n"
                    "  let q: [Int; 8] = [0; 8];\n"
                    "  let i: Int = 0;\n"
                    "  let acc: Int = 0;\n"
                    "  while (i < 8)\n"
                    "    [ invariant i >= 0 && i <= 8;\n"
                    "      decreases 8 - i; ]\n"
                    "  {\n"
                    "    acc = acc + q[i];\n"
                    "    i = i + 1;\n"
                    "  }\n"
                    "  return acc;\n"
                    "}\n");
    write_text_file(dir / "plain.curlee",
                    "fn main() -> Int {\n"
                    "  return 1 + 2;\n"
                    "}\n");
    write_text_file(dir / "compound.curlee",
                    "fn main() -> Int\n"
                    "  [ fuel 2 + 3; ]\n"
                    "{\n"
                    "  return 1 + 2;\n"
                    "}\n");
    write_text_file(dir / "huge.curlee",
                    "fn main() -> Int\n"
                    "  [ fuel 99999999999999999999999999999; ]\n"
                    "{\n"
                    "  return 1 + 2;\n"
                    "}\n");
    return dir;
}

static void check_fuel_tight_bound(const fs::path& dir)
{
    // The tight bound covers the runtime cost, so the run succeeds
    // with no drift warning.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "run", "--profile",
             (dir / "loop.curlee").string()},
            out, err);
        if (rc != 0)
        {
            fail("expected the accounting fixture to run: " + err);
        }
        if (err.find("runtime fuel_used") != std::string::npos)
        {
            fail("expected no drift warning when static covers runtime");
        }
    }
}

static void check_fuel_zero_limit(const fs::path& dir)
{
    // Zero fuel use returns before any bound comparison.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "run", "--profile", "--fuel", "0",
             (dir / "plain.curlee").string()},
            out, err);
        if (rc != 1)
        {
            fail("expected out-of-fuel for a zero fuel limit");
        }
        expect_contains(err, "out of fuel", "stderr");
        if (err.find("runtime fuel_used") != std::string::npos)
        {
            fail("expected no drift warning for zero fuel use");
        }
    }
}

static void check_fuel_compound_bound(const fs::path& dir)
{
    // A compound (non-literal) bound skips the advisory quietly.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "run", "--profile",
             (dir / "compound.curlee").string()},
            out, err);
        if (rc != 0)
        {
            fail("expected the compound-bound run to pass: " + err);
        }
        if (err.find("runtime fuel_used") != std::string::npos)
        {
            fail("expected no drift warning for a compound bound");
        }
    }
}

static void check_fuel_huge_bound(const fs::path& dir)
{
    // An unparsable bound literal skips the advisory quietly.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "run", "--profile",
             (dir / "huge.curlee").string()},
            out, err);
        if (rc != 0)
        {
            fail("expected the huge-bound run to pass: " + err);
        }
        if (err.find("runtime fuel_used") != std::string::npos)
        {
            fail("expected no drift warning for a huge bound");
        }
    }
}

static void check_fuel_accounting_oracle()
{
    // Fuel accounting oracle: the static bound covers the runtime cost
    // (array construction and index reads recurse since the array-cost
    // fix), so a tight bound runs with no drift warning; degenerate and
    // non-literal bounds skip quietly.
    {
        const fs::path dir = write_fuel_fixtures();
        check_fuel_tight_bound(dir);
        check_fuel_zero_limit(dir);
        check_fuel_compound_bound(dir);
        check_fuel_huge_bound(dir);
        fs::remove_all(dir);
    }
}

int main()
{
    unsetenv("CURLEE_STDLIB_ROOT");

    check_json_narrowing_failure();
    check_json_extern_note();
    check_fuel_accounting_oracle();

    std::cout << "OK\n";
    return 0;
}
