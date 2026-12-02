// SPDX-License-Identifier: Apache-2.0
//
// `curlee build --target hosted-exe --link` end-to-end tests: the CLI
// links a native executable with the plain hosted toolchain and the
// result runs with the expected exit status. Scratch-file cleanup and
// failure paths (missing runtime, failing compiler) are covered here;
// emitted-C checks live in cli_build_hosted_tests.
#include <cstdio>
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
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

// Runs a built executable, captures its stdout, and returns its exit.
int run_exe_capture(const fs::path& exe, std::string& captured)
{
    const std::string cmd = exe.string() + " 2>/dev/null";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (pipe == nullptr)
    {
        fail("failed to capture: " + exe.string());
    }
    char buf[256];
    while (std::fgets(buf, sizeof(buf), pipe) != nullptr)
    {
        captured += buf;
    }
    const int status = pclose(pipe);
    if (status == -1)
    {
        fail("failed to wait for: " + exe.string());
    }
    if (!WIFEXITED(status))
    {
        fail("captured executable did not exit normally: " +
             exe.string());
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

// Runs a built executable with stdout/stderr redirected into files and
// returns its exit status.
int run_exe_redirect(const fs::path& exe, const fs::path& out,
                     const fs::path& err)
{
    const std::string cmd =
        exe.string() + " >" + out.string() + " 2>" + err.string();
    const int status = std::system(cmd.c_str());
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

std::string read_file_text(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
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

void build_fs_exe(const fs::path& src, const fs::path& exe,
                  const std::vector<std::string>& caps)
{
    std::vector<std::string> argv = {"curlee", "build",
                                     "--target=hosted-exe", "--link"};
    for (const auto& c : caps)
    {
        argv.push_back("--cap");
        argv.push_back(c);
    }
    argv.push_back("-o");
    argv.push_back(exe.string());
    argv.push_back(src.string());
    std::string out;
    std::string err;
    const int rc = run_cli_capture(argv, out, err);
    if (rc != 0)
    {
        fail("expected hosted-exe fs build to succeed:\n" + err);
    }
    if (!fs::exists(exe))
    {
        fail("expected hosted-exe fs output to exist: " + exe.string());
    }
}

void check_hosted_exe_fs_sandbox()
{
    // VM/hosted parity for the fs sandbox (issue #380): an ordinary
    // read/write round trip behaves identically in both runtimes, while
    // symlink escapes and in-tree symlinks fail closed with
    // "invalid fs path" in both.
    unsetenv("CURLEE_CAPS");
    unsetenv("CURLEE_SEED");
    const fs::path dir = temp_path("curlee_cli_build_hosted_fsbox");
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path sandbox = dir / "sandbox";
    fs::create_directories(sandbox);

    write_text_file(dir / "ok.curlee",
                    "fn main(r: cap fs.read, w: cap fs.write, "
                    "out: cap io.stdout) -> Int {\n"
                    "  __fs_write_text(\"data.txt\", \"payload-123\", w);\n"
                    "  let back: String = __fs_read_text(\"data.txt\", r);\n"
                    "  print(back);\n"
                    "  return 42;\n"
                    "}\n");
    write_text_file(dir / "escape_read.curlee",
                    "fn main(r: cap fs.read, out: cap io.stdout) -> Int {\n"
                    "  let back: String = __fs_read_text(\"escape.txt\", r);\n"
                    "  print(back);\n"
                    "  return 1;\n"
                    "}\n");
    write_text_file(dir / "escape_write.curlee",
                    "fn main(w: cap fs.write) -> Int {\n"
                    "  __fs_write_text(\"escape.txt\", \"pwned\", w);\n"
                    "  return 1;\n"
                    "}\n");
    write_text_file(dir / "inlink_read.curlee",
                    "fn main(r: cap fs.read, out: cap io.stdout) -> Int {\n"
                    "  let back: String = __fs_read_text(\"link.txt\", r);\n"
                    "  print(back);\n"
                    "  return 1;\n"
                    "}\n");
    const fs::path ok_exe = dir / "ok_exe";
    const fs::path escape_read_exe = dir / "escape_read_exe";
    const fs::path escape_write_exe = dir / "escape_write_exe";
    const fs::path inlink_exe = dir / "inlink_exe";
    build_fs_exe(dir / "ok.curlee", ok_exe,
                 {"fs.read", "fs.write", "io.stdout"});
    build_fs_exe(dir / "escape_read.curlee", escape_read_exe,
                 {"fs.read", "io.stdout"});
    build_fs_exe(dir / "escape_write.curlee", escape_write_exe,
                 {"fs.write"});
    build_fs_exe(dir / "inlink_read.curlee", inlink_exe,
                 {"fs.read", "io.stdout"});

    write_text_file(dir / "secret.txt", "top-secret");
    std::error_code ec;
    fs::create_symlink(dir / "secret.txt", sandbox / "escape.txt", ec);
    if (ec)
    {
        fail("failed to create escaping symlink for hosted fs test");
    }
    write_text_file(sandbox / "real.txt", "real-content");
    fs::create_symlink("real.txt", sandbox / "link.txt", ec);
    if (ec)
    {
        fail("failed to create in-tree symlink for hosted fs test");
    }

    const fs::path old_cwd = fs::current_path(ec);
    if (ec)
    {
        fail("failed to read current working directory");
    }
    fs::current_path(sandbox, ec);
    if (ec)
    {
        fail("failed to enter hosted fs sandbox");
    }

    const int ok_code =
        run_exe_redirect(ok_exe, dir / "ok.out", dir / "ok.err");
    const std::string data_back = read_file_text(sandbox / "data.txt");
    const std::string ok_out = read_file_text(dir / "ok.out");
    const int escape_read_code = run_exe_redirect(
        escape_read_exe, dir / "escape_read.out", dir / "escape_read.err");
    const std::string escape_read_err =
        read_file_text(dir / "escape_read.err");
    const int escape_write_code = run_exe_redirect(
        escape_write_exe, dir / "escape_write.out",
        dir / "escape_write.err");
    const std::string escape_write_err =
        read_file_text(dir / "escape_write.err");
    const int inlink_code = run_exe_redirect(inlink_exe, dir / "inlink.out",
                                             dir / "inlink.err");
    const std::string inlink_err = read_file_text(dir / "inlink.err");
    const std::string secret_back = read_file_text(dir / "secret.txt");

    fs::current_path(old_cwd, ec);
    fs::remove_all(dir, ec);

    if (ok_code != 42)
    {
        fail("expected hosted fs roundtrip to exit 42");
    }
    if (data_back != "payload-123" || ok_out != "payload-123\n")
    {
        fail("expected hosted fs roundtrip to write and print the payload");
    }
    if (escape_read_code == 0 ||
        escape_read_err.find("invalid fs path") == std::string::npos)
    {
        fail("expected hosted escape read to fail with invalid fs path");
    }
    if (escape_write_code == 0 ||
        escape_write_err.find("invalid fs path") == std::string::npos)
    {
        fail("expected hosted escape write to fail with invalid fs path");
    }
    if (inlink_code == 0 ||
        inlink_err.find("invalid fs path") == std::string::npos)
    {
        fail("expected hosted in-tree symlink read to fail with invalid fs path");
    }
    if (secret_back != "top-secret")
    {
        fail("hosted symlink probes must not touch the outside file");
    }
}

void check_print_parity_run_vs_hosted()
{
    // Print parity (issue #386): `r.curlee` prints "x" and returns 0,
    // so the VM run and the linked hosted executable must emit the
    // same stdout bytes.
    const fs::path dir = temp_path("curlee_cli_hosted_print_parity");
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path exe = dir / "prog";
    std::string out;
    std::string err;
    const int rc = run_cli_capture({"curlee", "build", "--target=hosted-exe",
                                    "--link", "--cap", "io.stdout", "-o",
                                    exe.string(),
                                    "tests/fixtures/r.curlee"},
                                   out, err);
    if (rc != 0)
    {
        fail("expected print-parity hosted-exe build to succeed:\n" +
             err);
    }
    std::string hosted_out;
    const int exit_code = run_exe_capture(exe, hosted_out);
    fs::remove_all(dir);
    if (exit_code != 0)
    {
        fail("expected print-parity hosted-exe to exit 0");
    }
    if (hosted_out != "x\n")
    {
        fail("expected hosted stdout 'x\\n', got:\n" + hosted_out);
    }
    std::string run_out;
    std::string run_err;
    const int run_rc =
        run_cli_capture({"curlee", "run", "--cap", "io.stdout",
                         "tests/fixtures/r.curlee"},
                        run_out, run_err);
    if (run_rc != 0)
    {
        fail("expected print-parity run to succeed:\n" + run_err);
    }
    if (run_out != "x\ncurlee run: result 0\n")
    {
        fail("expected parity run stdout, got:\n" + run_out);
    }
    if (run_out.substr(0, hosted_out.size()) != hosted_out)
    {
        fail("run print bytes differ from hosted stdout");
    }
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
    check_hosted_exe_fs_sandbox();
    check_print_parity_run_vs_hosted();

    std::cout << "OK\n";
    return 0;
}
