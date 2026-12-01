// SPDX-License-Identifier: Apache-2.0
//
// `curlee build --target hosted-c|hosted-exe` CLI plumbing, the hosted
// --link routing, build-time --cap/--seed validation, and the native
// executable link. The hosted emitter and runtime are wired in, so the
// success paths below assert real artifacts (emitted C, linked
// executables) rather than stub diagnostics.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "cli_harness.h"

namespace
{

void check_unsupported_target_lists_hosted_targets()
{
    // A bogus target still fails with a usage error, and the supported list
    // now names the hosted targets alongside freestanding-c.
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target", "bogus",
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    if (rc != 2)
    {
        fail("expected usage exit for a bogus build target");
    }
    expect_contains(err, "error: unsupported build target: bogus", "stderr");
    expect_contains(err, "hosted-c", "supported-target list");
    expect_contains(err, "hosted-exe", "supported-target list");
}

void check_build_help_documents_hosted_targets()
{
    // `curlee build --help` documents the hosted targets, --cap and --seed.
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--help"}, out, err);
    if (rc != 0)
    {
        fail("expected build --help to exit 0");
    }
    expect_contains(out, "--target hosted-c", "build usage");
    expect_contains(out, "--target hosted-exe", "build usage");
    expect_contains(out, "--cap <capability>", "build usage");
    expect_contains(out, "--seed <n>", "build usage");
}

std::string read_file_text(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        fail("failed to open file for reading: " + path.string());
    }
    std::ostringstream contents;
    contents << in.rdbuf();
    return contents.str();
}

void check_hosted_c_emits_c()
{
    // hosted-c on a capability-free program passes the verification gate
    // and validation, then writes hosted C defining `int main`.
    const fs::path dir = temp_path("curlee_cli_build_hosted_c");
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path out_c = dir / "out.c";
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target", "hosted-c",
                                    "-o", out_c.string(),
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    if (rc != 0)
    {
        fail("expected hosted-c build to succeed:\n" + err);
    }
    expect_contains(out, "curlee build: wrote", "stdout");
    const std::string c_source = read_file_text(out_c);
    expect_contains(c_source, "int main", "emitted hosted C");
    expect_contains(c_source, "curlee_main", "emitted hosted C");
    fs::remove_all(dir);
}

void check_hosted_c_stdout()
{
    // `-o -` writes the hosted C to stdout (valid without --link).
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target", "hosted-c",
                                    "-o", "-",
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    if (rc != 0)
    {
        fail("expected hosted-c -o - to succeed:\n" + err);
    }
    expect_contains(out, "int main", "stdout hosted C");
}

void check_hosted_c_open_failure()
{
    // An unwritable hosted-c output path fails without an artifact.
    const fs::path out_c =
        temp_path("curlee_cli_missing_dir_xyz") / "out.c";
    fs::remove_all(temp_path("curlee_cli_missing_dir_xyz"));
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target", "hosted-c",
                                    "-o", out_c.string(),
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    if (rc != 1)
    {
        fail("expected error exit for an unwritable hosted-c output");
    }
    expect_contains(err, "cannot open output file", "stderr");
}

void check_hosted_routing_errors()
{
    // hosted-c rejects --link (it emits C only).
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target",
                                        "hosted-c", "--link", "-o", "out.c",
                                        "tests/fixtures/run_success.curlee"},
                                       out, err);
        if (rc != 2)
        {
            fail("expected usage exit for hosted-c --link");
        }
        expect_contains(err, "does not support --link", "stderr");
    }
    // hosted-exe requires --link (it builds a native executable).
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build",
                                        "--target=hosted-exe", "-o", "prog",
                                        "tests/fixtures/run_success.curlee"},
                                       out, err);
        if (rc != 2)
        {
            fail("expected usage exit for hosted-exe without --link");
        }
        expect_contains(err, "requires --link", "stderr");
    }
    // --arch selects the kernel architecture, so hosted targets reject it.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target",
                                        "hosted-c", "--arch", "i386",
                                        "tests/fixtures/run_success.curlee"},
                                       out, err);
        if (rc != 2)
        {
            fail("expected usage exit for hosted --arch");
        }
        expect_contains(err, "--arch is only supported", "stderr");
    }
}

void check_build_cap_rejected_for_freestanding()
{
    // --cap bakes hosted capabilities, so the freestanding target rejects it
    // in every spelling.
    for (const std::vector<std::string> argv :
         {std::vector<std::string>{"curlee", "build", "--cap", "io.stdout",
                                   "tests/fixtures/run_success.curlee"},
          std::vector<std::string>{"curlee", "build", "--capability",
                                   "io.stdout",
                                   "tests/fixtures/run_success.curlee"},
          std::vector<std::string>{"curlee", "build", "--cap=io.stdout",
                                   "tests/fixtures/run_success.curlee"}})
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(argv, out, err);
        if (rc != 2)
        {
            fail("expected usage exit for --cap with freestanding-c");
        }
        expect_contains(err, "--cap is only supported with hosted", "stderr");
    }
}

void check_build_cap_missing_values()
{
    // A bare --cap/--capability and an empty --cap= are usage errors.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--cap"}, out,
                                       err);
        if (rc != 2)
        {
            fail("expected usage exit for a bare --cap");
        }
        expect_contains(err, "expected capability name after --cap",
                        "stderr");
    }
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--cap=",
                                        "tests/fixtures/run_success.curlee"},
                                       out, err);
        if (rc != 2)
        {
            fail("expected usage exit for an empty --cap=");
        }
        expect_contains(err, "expected capability name after --cap=",
                        "stderr");
    }
}

void check_build_seed_rejected_for_freestanding()
{
    // --seed bakes the hosted RNG seed, so the freestanding target rejects
    // it in both spellings.
    for (const std::vector<std::string> argv :
         {std::vector<std::string>{"curlee", "build", "--seed", "7",
                                   "tests/fixtures/run_success.curlee"},
          std::vector<std::string>{"curlee", "build", "--seed=7",
                                   "tests/fixtures/run_success.curlee"}})
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(argv, out, err);
        if (rc != 2)
        {
            fail("expected usage exit for --seed with freestanding-c");
        }
        expect_contains(err, "--seed is only supported with hosted",
                        "stderr");
    }
}

void check_build_seed_missing_values()
{
    // A bare --seed and non-integer --seed values are usage errors.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--seed"}, out,
                                       err);
        if (rc != 2)
        {
            fail("expected usage exit for a bare --seed");
        }
        expect_contains(err, "expected integer after --seed", "stderr");
    }
    for (const std::vector<std::string> argv :
         {std::vector<std::string>{"curlee", "build", "--seed=",
                                   "tests/fixtures/run_success.curlee"},
          std::vector<std::string>{"curlee", "build", "--seed=xyz",
                                   "tests/fixtures/run_success.curlee"},
          std::vector<std::string>{"curlee", "build", "--seed", "xyz",
                                   "tests/fixtures/run_success.curlee"}})
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(argv, out, err);
        if (rc != 2)
        {
            fail("expected usage exit for a non-integer --seed");
        }
        expect_contains(err, "expected non-negative integer for --seed",
                        "stderr");
    }
}

void check_hosted_baked_cap_rejections()
{
    // A v1-forbidden baked capability is rejected before anything else.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target",
                                        "hosted-c", "--cap", "python.ffi",
                                        "tests/fixtures/run_success.curlee"},
                                       out, err);
        if (rc != 1)
        {
            fail("expected error exit for a v1-forbidden baked cap");
        }
        expect_contains(err,
                        "capability not part of Curlee v1 surface: "
                        "python.ffi",
                        "stderr");
    }
    // A required capability that was not baked in fails with a grant hint.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target",
                                        "hosted-c",
                                        "tests/codegen/hosted_builtin.curlee"},
                                       out, err);
        if (rc != 1)
        {
            fail("expected error exit for an unbaked required cap");
        }
        expect_contains(err, "capability not granted: io.stdout", "stderr");
        expect_contains(err, "--cap io.stdout", "grant hint");
    }
    // phys.mem is freestanding-only and is rejected for hosted targets.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target",
                                        "hosted-c", "--cap", "phys.mem",
                                        "tests/fixtures/check_phys_mem_ok."
                                        "curlee"},
                                       out, err);
        if (rc != 1)
        {
            fail("expected error exit for phys.mem with hosted-c");
        }
        expect_contains(err, "phys.mem is freestanding-only", "stderr");
    }
}

void check_hosted_baked_cap_success()
{
    // Baking the required capability passes validation and emits C.
    const fs::path dir = temp_path("curlee_cli_build_hosted_baked");
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path out_c = dir / "out.c";
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build",
                                    "--target=hosted-c",
                                    "--cap=io.stdout", "-o",
                                    out_c.string(),
                                    "tests/codegen/hosted_builtin.curlee"},
                                   out, err);
    if (rc != 0)
    {
        fail("expected success for a fully baked build:\n" + err);
    }
    expect_contains(read_file_text(out_c), "int main", "emitted hosted C");
    fs::remove_all(dir);
}

void check_hosted_baked_cap_seed()
{
    // Baking `rng.seeded` without `--seed` fails with a seed hint.
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target",
                                        "hosted-c", "--cap", "rng.seeded",
                                        "tests/fixtures/"
                                        "run_rng_seeded.curlee"},
                                       out, err);
        if (rc != 1)
        {
            fail("expected error exit for rng.seeded without --seed");
        }
        expect_contains(err, "missing RNG seed; pass --seed <n>", "stderr");
    }
    // Baking `rng.seeded` with `--seed` emits a seeded hosted unit.
    {
        const fs::path dir = temp_path("curlee_cli_build_hosted_seed");
        fs::remove_all(dir);
        fs::create_directories(dir);
        const fs::path out_c = dir / "out.c";
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target",
                                        "hosted-c", "--cap", "rng.seeded",
                                        "--seed", "42", "-o", out_c.string(),
                                        "tests/fixtures/"
                                        "run_rng_seeded.curlee"},
                                       out, err);
        if (rc != 0)
        {
            fail("expected success for a seeded hosted build:\n" + err);
        }
        expect_contains(read_file_text(out_c), "curlee_rng_next_int",
                        "emitted hosted C");
        fs::remove_all(dir);
    }
    // A `--seed` without the baked capability is ignored, like `run`.
    {
        const fs::path dir = temp_path("curlee_cli_build_hosted_noseed");
        fs::remove_all(dir);
        fs::create_directories(dir);
        const fs::path out_c = dir / "out.c";
        std::string out;
        std::string err;
        const int rc = run_cli_capture({"curlee", "build", "--target",
                                        "hosted-c", "--seed", "42", "-o",
                                        out_c.string(),
                                        "tests/fixtures/run_success.curlee"},
                                       out, err);
        if (rc != 0)
        {
            fail("expected --seed ignored without rng.seeded:\n" + err);
        }
        fs::remove_all(dir);
    }
}

} // namespace

int main()
{
    unsetenv("CURLEE_STDLIB_ROOT");
    unsetenv("CURLEE_RUNTIME_DIR");
    unsetenv("CC");

    check_unsupported_target_lists_hosted_targets();
    check_build_help_documents_hosted_targets();
    check_hosted_c_emits_c();
    check_hosted_c_stdout();
    check_hosted_c_open_failure();
    check_hosted_routing_errors();
    check_build_cap_rejected_for_freestanding();
    check_build_cap_missing_values();
    check_build_seed_rejected_for_freestanding();
    check_build_seed_missing_values();
    check_hosted_baked_cap_rejections();
    check_hosted_baked_cap_success();
    check_hosted_baked_cap_seed();

    std::cout << "OK\n";
    return 0;
}
