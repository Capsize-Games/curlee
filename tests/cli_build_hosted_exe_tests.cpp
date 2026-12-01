// SPDX-License-Identifier: Apache-2.0
//
// `curlee build --target hosted-exe --link` end-to-end tests: the CLI
// links a native executable with the plain hosted toolchain and the
// result runs with the expected exit status. Scratch-file cleanup and
// failure paths (missing runtime, failing compiler) are covered here;
// emitted-C checks live in cli_build_hosted_tests.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <iostream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "cli_harness.h"

namespace
{

// Runs a built executable and returns its exit status.
int run_exe(const fs::path& exe)
{
    const int status = std::system(exe.string().c_str());
    if (status == -1)
    {
        fail("failed to execute: " + exe.string());
    }
    if (!WIFEXITED(status))
    {
        fail("executable did not exit normally: " + exe.string());
    }
    return WEXITSTATUS(status);
}

void check_hosted_exe_builds_and_runs()
{
    // hosted-exe --link -o builds a native executable with the real
    // toolchain and runs it: `run_success` returns 1 + 2, so the exit
    // status is 3. `run_success` needs no capabilities.
    const fs::path dir = temp_path("curlee_cli_build_hosted_exe");
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path exe = dir / "prog";
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target=hosted-exe",
                                    "--link", "-o", exe.string(),
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    if (rc != 0)
    {
        fail("expected hosted-exe build to succeed:\n" + err);
    }
    expect_contains(out, "curlee build: wrote", "stdout");
    if (!fs::exists(exe))
    {
        fail("expected hosted-exe output to exist");
    }
    const int exit_code = run_exe(exe);
    if (exit_code != 3)
    {
        fail(std::string("expected hosted-exe to exit 3, got ") +
             std::to_string(exit_code));
    }
    if (fs::exists(dir / "curlee_hosted.c"))
    {
        fail("expected hosted scratch C to be cleaned up");
    }
    fs::remove_all(dir);
}

void check_hosted_exe_bare_output()
{
    // A bare `-o` filename (no directory) links into the working directory.
    // This covers the empty-parent-path scratch placement.
    const fs::path exe = fs::path("curlee_hosted_bare_exe_test");
    const fs::path scratch = fs::path("curlee_hosted.c");
    fs::remove(exe);
    fs::remove(scratch);
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target=hosted-exe",
                                    "--link", "-o", exe.string(),
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    if (rc != 0)
    {
        fs::remove(exe);
        fs::remove(scratch);
        fail("expected bare -o hosted-exe build to succeed:\n" + err);
    }
    const int exit_code = run_exe(fs::path(".") / exe);
    fs::remove(exe);
    fs::remove(scratch);
    if (exit_code != 3)
    {
        fail(std::string("expected bare hosted-exe to exit 3, got ") +
             std::to_string(exit_code));
    }
}

void check_hosted_exe_missing_runtime()
{
    // An explicit CURLEE_RUNTIME_DIR override is authoritative for hosted:
    // a directory without rt_hosted.c fails loudly.
    const fs::path dir = temp_path("curlee_cli_build_hosted_rt");
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path exe = dir / "prog";
    ::setenv("CURLEE_RUNTIME_DIR", dir.string().c_str(), 1);
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target=hosted-exe",
                                    "--link", "-o", exe.string(),
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    ::unsetenv("CURLEE_RUNTIME_DIR");
    if (rc != 1)
    {
        fail("expected error exit for a missing hosted runtime");
    }
    expect_contains(err, "hosted runtime not found", "stderr");
    if (fs::exists(exe))
    {
        fail("expected no executable when the runtime is missing");
    }
    fs::remove_all(dir);
}

void check_hosted_exe_empty_runtime_dir()
{
    // An empty CURLEE_RUNTIME_DIR override falls back to runtime lookup
    // and links normally.
    const fs::path dir = temp_path("curlee_cli_build_hosted_rte");
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path exe = dir / "prog";
    ::setenv("CURLEE_RUNTIME_DIR", "", 1);
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target=hosted-exe",
                                    "--link", "-o", exe.string(),
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    ::unsetenv("CURLEE_RUNTIME_DIR");
    if (rc != 0)
    {
        fail("expected empty runtime override to fall back:\n" + err);
    }
    const int exit_code = run_exe(exe);
    if (exit_code != 3)
    {
        fail(std::string("expected fallback hosted-exe to exit 3, got ") +
             std::to_string(exit_code));
    }
    fs::remove_all(dir);
}

void check_hosted_exe_scratch_open_failure()
{
    // A scratch file that cannot be created fails before compiling.
    const fs::path exe =
        temp_path("curlee_cli_missing_scratch_xyz") / "prog";
    fs::remove_all(temp_path("curlee_cli_missing_scratch_xyz"));
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target=hosted-exe",
                                    "--link", "-o", exe.string(),
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    if (rc != 1)
    {
        fail("expected error exit for an unwritable scratch file");
    }
    expect_contains(err, "cannot open scratch file", "stderr");
}

void check_hosted_exe_link_failure()
{
    // A failing C compiler fails the link with no executable left behind.
    const fs::path dir = temp_path("curlee_cli_build_hosted_cc");
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path exe = dir / "prog";
    ::setenv("CC", "false", 1);
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target=hosted-exe",
                                    "--link", "-o", exe.string(),
                                    "tests/fixtures/run_success.curlee"},
                                   out, err);
    ::unsetenv("CC");
    if (rc != 1)
    {
        fail("expected error exit for a failing hosted link");
    }
    expect_contains(err, "hosted compile and link failed", "stderr");
    if (fs::exists(exe))
    {
        fail("expected no executable after a failed hosted link");
    }
    if (fs::exists(dir / "curlee_hosted.c"))
    {
        fail("expected hosted scratch C to be cleaned up after failure");
    }
    fs::remove_all(dir);
}


} // namespace

int main()
{
    unsetenv("CURLEE_STDLIB_ROOT");
    unsetenv("CURLEE_RUNTIME_DIR");
    unsetenv("CC");

    check_hosted_exe_builds_and_runs();
    check_hosted_exe_bare_output();
    check_hosted_exe_missing_runtime();
    check_hosted_exe_empty_runtime_dir();
    check_hosted_exe_scratch_open_failure();
    check_hosted_exe_link_failure();

    std::cout << "OK\n";
    return 0;
}
