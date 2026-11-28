// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>

namespace fs = std::filesystem;

namespace
{

[[noreturn]] void fail(std::string_view msg)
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

CapturedRun run_check_capture(const fs::path& entry)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::string command = "curlee";
    std::string subcommand = "check";
    std::string arg = entry.string();
    std::array<char*, 3> argv = {command.data(), subcommand.data(), arg.data()};

    CapturedRun run;
    run.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    run.out = captured_out.str();
    run.err = captured_err.str();
    return run;
}

void require_contains(const std::string& haystack, std::string_view needle)
{
    if (haystack.find(needle) != std::string::npos)
    {
        return;
    }
    fail("missing expected diagnostic fragment");
}

void require_empty(const std::string& text, std::string_view channel)
{
    if (text.empty())
    {
        return;
    }
    fail("expected empty " + std::string(channel));
}

void expect_check_ok(const fs::path& entry)
{
    const CapturedRun run = run_check_capture(entry);
    if (run.rc != 0)
    {
        fail("expected success for " + entry.string() + ": " + run.err);
    }
    require_empty(run.out, "stdout");
    require_empty(run.err, "stderr");
}

void expect_check_fails_with(const fs::path& entry, std::string_view needle)
{
    const CapturedRun run = run_check_capture(entry);
    if (run.rc != 1)
    {
        fail("expected error exit code for " + entry.string());
    }
    require_empty(run.out, "stdout");
    require_contains(run.err, needle);
}

fs::path run_dir()
{
    const auto pid = static_cast<unsigned long>(::getpid());
    const fs::path dir = fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_contract" /
                         ("import_contracts_" + std::to_string(pid));
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec)
    {
        fail("failed to create temp dir: " + ec.message());
    }
    return dir;
}

fs::path write_temp(const fs::path& dir, const std::string& name,
                    const std::string& contents)
{
    const fs::path path = dir / name;
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        fail("failed to open temp file: " + path.string());
    }
    f << contents;
    if (!f)
    {
        fail("failed to write temp file: " + path.string());
    }
    return path;
}

const char* kDepSource = "fn calc(x: Int) -> Int [ requires x >= 0; ] {\n"
                         "  return x;\n"
                         "}\n";

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        fail("usage: curlee_cli_check_import_contract_tests <fixtures-dir>");
    }
    const fs::path fixtures = argv[1];

    // Cross-module precondition checks and ensures inheritance run through
    // the merged program; chained calls produce Post => Pre obligations.
    expect_check_ok(fixtures / "contract_pre_ok.curlee");
    expect_check_fails_with(fixtures / "contract_pre_fail.curlee",
                            "requires clause not satisfied");
    expect_check_ok(fixtures / "contract_chain_ok.curlee");
    expect_check_fails_with(fixtures / "contract_chain_fail.curlee",
                            "requires clause not satisfied");

    // Explicit interfaces are enforced against the merged implementation.
    expect_check_ok(fixtures / "contract_iface_ok.curlee");
    expect_check_fails_with(fixtures / "contract_iface_violation.curlee",
                            "interface ensures clause not satisfied by implementation");
    expect_check_ok(fixtures / "contract_iface_alias.curlee");

    // A module that fails its own interface is reported bottom-up, before
    // any importer.
    expect_check_fails_with(fixtures / "contract_dep_order.curlee",
                            "ensures clause not satisfied");

    // Interfaces declared by middle modules are skipped by the bottom-up
    // pass (their implementations are not visible yet) and enforced by the
    // merged verification.
    expect_check_ok(fixtures / "contract_mid_ok.curlee");
    expect_check_fails_with(fixtures / "contract_mid_violation.curlee",
                            "interface ensures clause not satisfied by implementation");

    // Interface declarations for unknown modules are rejected.
    {
        const fs::path dir = run_dir();
        write_temp(dir, "dep.curlee", kDepSource);
        const fs::path entry = write_temp(dir, "entry.curlee",
                                          "import dep;\n\ninterface nope {\n"
                                          "  fn calc(x: Int) -> Int;\n"
                                          "}\n\nfn main() -> Int {\n  return 0;\n}\n");
        expect_check_fails_with(entry, "unknown module in interface declaration: 'nope'");
    }

    // A main entry is meaningless: imported modules cannot define main.
    {
        const fs::path dir = run_dir();
        write_temp(dir, "dep.curlee", kDepSource);
        const fs::path entry = write_temp(dir, "entry.curlee",
                                          "import dep;\n\ninterface dep {\n"
                                          "  fn main() -> Int;\n"
                                          "}\n\nfn main() -> Int {\n  return 0;\n}\n");
        expect_check_fails_with(entry, "interface entries cannot declare 'main'");
    }

    // Entries must declare a return type so the verifier can compare.
    {
        const fs::path dir = run_dir();
        write_temp(dir, "dep.curlee", kDepSource);
        const fs::path entry = write_temp(dir, "entry.curlee",
                                          "import dep;\n\ninterface dep {\n"
                                          "  fn calc(x: Int);\n"
                                          "}\n\nfn main() -> Int {\n  return 0;\n}\n");
        expect_check_fails_with(entry, "missing return type annotation");
    }

    // Duplicate entries and implementation-only clauses are rejected.
    {
        const fs::path dir = run_dir();
        const fs::path dup = write_temp(dir, "entry.curlee",
                                        "interface m {\n"
                                        "  fn f() -> Int;\n"
                                        "  fn f() -> Int;\n"
                                        "}\n");
        expect_check_fails_with(dup, "duplicate interface entry 'f'");
        const fs::path ghost = write_temp(dir, "ghost.curlee",
                                          "interface m {\n"
                                          "  fn f() -> Int [ ghost let g = 1; ];\n"
                                          "}\n");
        expect_check_fails_with(ghost, "cannot declare 'ghost let'");
        const fs::path fuel = write_temp(dir, "fuel.curlee",
                                         "interface m {\n"
                                         "  fn f() -> Int [ fuel 10; ];\n"
                                         "}\n");
        expect_check_fails_with(fuel, "cannot declare a 'fuel' bound");
        const fs::path modifies = write_temp(dir, "modifies.curlee",
                                             "interface m {\n"
                                             "  fn f() -> Int [ modifies a; ];\n"
                                             "}\n");
        expect_check_fails_with(modifies, "cannot declare a 'modifies' clause");
        const fs::path strict = write_temp(dir, "strict.curlee",
                                           "interface m {\n"
                                           "  fn f() -> Int [ strict_overflow; ];\n"
                                           "}\n");
        expect_check_fails_with(strict, "cannot use 'strict_overflow'");
    }

    std::cout << "OK\n";
    return 0;
}
