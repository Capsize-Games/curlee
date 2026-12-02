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
#include <vector>
#include <unistd.h>

namespace fs = std::filesystem;

[[noreturn]] static void die(std::string_view message)
{
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

int main()
{
    const auto pid = static_cast<unsigned long>(::getpid());
    // __FILE__ is prefix-mapped to ./tests/... for reproducibility, so
    // it only resolves from the source root. Find the repo root from
    // the executable instead: walk its ancestors for stdlib/v1.
    const auto find_repo_root = []() -> fs::path
    {
        std::error_code ec;
        // /proc/self/exe canonicalizes the build/ symlink, so also
        // walk the lexical invocation path from /proc/self/cmdline.
        std::vector<fs::path> exe_dirs;
        if (const fs::path exe = fs::read_symlink("/proc/self/exe", ec); !ec)
        {
            exe_dirs.push_back(exe.parent_path());
        }
        if (std::ifstream cmdline{"/proc/self/cmdline", std::ios::binary})
        {
            std::string argv0;
            std::getline(cmdline, argv0, '\0');
            const fs::path invoked(argv0);
            if (invoked.is_absolute() && invoked.has_parent_path())
            {
                exe_dirs.push_back(invoked.parent_path());
            }
        }
        for (const fs::path& exe_dir : exe_dirs)
        {
            for (fs::path dir = exe_dir;; dir = dir.parent_path())
            {
                if (fs::exists(dir / "stdlib" / "v1" / "std" / "math.curlee"))
                {
                    return dir;
                }
                if (dir.parent_path() == dir || dir.empty())
                {
                    break;
                }
            }
        }
        return fs::path(__FILE__).parent_path().parent_path();
    };
    const fs::path repo_root = find_repo_root();
    const fs::path stdlib_v1_root = repo_root / "stdlib" / "v1";

    const auto write_text = [](const fs::path& path, std::string_view text)
    {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        if (ec)
        {
            die("failed to create parent directories for " + path.string());
        }

        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output)
        {
            die("failed to open file " + path.string());
        }

        output << text;
        if (!output.good())
        {
            die("failed to write file " + path.string());
        }
    };

    struct RunResult
    {
        int rc = 0;
        std::string out;
        std::string err;
    };

    const auto run_cli = [](std::vector<std::string> args)
    {
        std::ostringstream captured_out;
        std::ostringstream captured_err;

        std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
        std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());

        std::vector<char*> argv;
        argv.reserve(args.size());
        for (auto& arg : args)
        {
            argv.push_back(arg.data());
        }

        RunResult run;
        run.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

        std::cout.rdbuf(old_out);
        std::cerr.rdbuf(old_err);

        run.out = captured_out.str();
        run.err = captured_err.str();
        return run;
    };

    const auto run_check = [&](const fs::path& entry)
    { return run_cli({"curlee", "check", entry.string()}); };

    const auto expect_contains = [](const std::string& text, std::string_view needle)
    {
        if (text.find(needle) != std::string::npos)
        {
            return;
        }
        die("expected diagnostic to contain '" + std::string(needle) + "'\n---\n" + text +
            "\n---");
    };

    const auto expect_empty = [](const std::string& text, std::string_view label)
    {
        if (text.empty())
        {
            return;
        }
        die("expected empty " + std::string(label));
    };

    // check: parser rejects "import a.;" (missing identifier after '.')
    {
        const fs::path entry =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("check_import_path_" + std::to_string(pid) + ".curlee");

        write_text(entry, "import a.;\n\nfn main() -> Int {\n  return 0;\n}\n");

        const RunResult run = run_check(entry);
        if (run.rc != 1)
        {
            die("expected error exit code for malformed import path");
        }

        expect_empty(run.out, "stdout");
        expect_contains(run.err, "error:");
        expect_contains(run.err, "expected identifier after '.' in import path");
    }

    // check: imports can resolve from CURLEE_STDLIB_ROOT (colon-separated list).
    {
        const fs::path root =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("check_import_stdlib_env_" + std::to_string(pid));
        const fs::path entry = root / "main.curlee";
        const fs::path stdlib_root = root / "stdlib";
        const fs::path stdlib_mod = stdlib_root / "std" / "math.curlee";

        std::error_code ec;
        fs::remove_all(root, ec);

        write_text(stdlib_mod, "fn add1(x: Int) -> Int { return x + 1; }\n");
        write_text(entry,
                   "import std.math as m;\n\n"
                   "fn main() -> Int {\n"
                   "  return m.add1(41);\n"
                   "}\n");

        const std::string env_value = (root / "missing").string() + "::" + stdlib_root.string();
        ::setenv("CURLEE_STDLIB_ROOT", env_value.c_str(), 1);
        const RunResult run = run_check(entry);
        ::unsetenv("CURLEE_STDLIB_ROOT");

        if (run.rc != 0)
        {
            die("expected check to succeed with CURLEE_STDLIB_ROOT");
        }

        expect_empty(run.out, "stdout");
        expect_empty(run.err, "stderr");
    }

    // check: importing stdlib modules from repository stdlib/v1 works.
    {
        if (!fs::exists(stdlib_v1_root / "std" / "math.curlee"))
        {
            die("expected stdlib/v1/std/math.curlee to exist");
        }

        const fs::path root =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("check_import_repo_stdlib_" + std::to_string(pid));
        const fs::path entry = root / "main.curlee";

        std::error_code ec;
        fs::remove_all(root, ec);

        write_text(entry,
                   "import std.math as m;\n\n"
                   "fn main() -> Int {\n"
                   "  return m.add1(41);\n"
                   "}\n");

        ::setenv("CURLEE_STDLIB_ROOT", stdlib_v1_root.string().c_str(), 1);
        const RunResult run = run_check(entry);
        ::unsetenv("CURLEE_STDLIB_ROOT");

        if (run.rc != 0)
        {
            die("expected check to succeed with repository stdlib root");
        }

        expect_empty(run.out, "stdout");
        expect_empty(run.err, "stderr");
    }

    // check: stdlib IO signatures require explicit cap io.stdout values.
    {
        const fs::path root =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("check_stdlib_io_cap_" + std::to_string(pid));
        const fs::path entry = root / "main.curlee";
        const fs::path entry_ok = root / "main_ok.curlee";

        std::error_code ec;
        fs::remove_all(root, ec);

        write_text(entry,
                   "import std.io as io;\n\n"
                   "fn main() -> Int {\n"
                   "  return io.identity_int(7, 7);\n"
                   "}\n");

        write_text(entry_ok,
                   "import std.io as io;\n\n"
                   "fn main(out: cap io.stdout) -> Int {\n"
                   "  return io.identity_int(7, out);\n"
                   "}\n");

        ::setenv("CURLEE_STDLIB_ROOT", stdlib_v1_root.string().c_str(), 1);
        const RunResult missing_cap = run_check(entry);
        const RunResult ok = run_check(entry_ok);
        ::unsetenv("CURLEE_STDLIB_ROOT");

        if (missing_cap.rc != 1)
        {
            die("expected check to fail for invalid stdlib io capability argument type");
        }
        expect_contains(missing_cap.err, "argument type mismatch for call to 'identity_int'");

        if (ok.rc != 0)
        {
            die("expected check to succeed when stdlib io capability value is provided");
        }
        expect_empty(ok.out, "stdout");
        expect_empty(ok.err, "stderr");
    }

    // check: stdlib FS signatures require explicit fs capability values.
    {
        const fs::path root =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("check_stdlib_fs_cap_" + std::to_string(pid));
        const fs::path entry = root / "main.curlee";
        const fs::path entry_ok = root / "main_ok.curlee";

        std::error_code ec;
        fs::remove_all(root, ec);

        write_text(entry,
                   "import std.fs as fs;\n\n"
                   "fn main() -> String {\n"
                   "  return fs.read_text(\"x.txt\", 7);\n"
                   "}\n");

        write_text(entry_ok,
                   "import std.fs as fs;\n\n"
                   "fn main(r: cap fs.read, w: cap fs.write) -> Unit {\n"
                   "  fs.write_text(\"y.txt\", fs.read_text(\"x.txt\", r), w);\n"
                   "  return;\n"
                   "}\n");

        ::setenv("CURLEE_STDLIB_ROOT", stdlib_v1_root.string().c_str(), 1);
        const RunResult missing_cap = run_check(entry);
        const RunResult ok = run_check(entry_ok);
        ::unsetenv("CURLEE_STDLIB_ROOT");

        if (missing_cap.rc != 1)
        {
            die("expected check to fail for invalid stdlib fs capability argument type");
        }
        expect_contains(missing_cap.err, "argument type mismatch for call to 'read_text'");

        if (ok.rc != 0)
        {
            die("expected check to succeed when stdlib fs capability values are provided");
        }
        expect_empty(ok.out, "stdout");
        expect_empty(ok.err, "stderr");
    }

    // check: stdlib vec wrappers take a Vec value (not an Int handle).
    {
        const fs::path root =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("check_stdlib_vec_" + std::to_string(pid));
        const fs::path entry = root / "main.curlee";
        const fs::path entry_ok = root / "main_ok.curlee";

        std::error_code ec;
        fs::remove_all(root, ec);

        write_text(entry,
                   "import std.vec as vec;\n\n"
                   "fn main() -> Int {\n"
                   "  return vec.get_int(7, 0);\n"
                   "}\n");

        write_text(entry_ok,
                   "import std.vec as vec;\n\n"
                   "fn main() -> Int {\n"
                   "  let v: Vec = vec.new_int(4);\n"
                   "  vec.push_int(v, 7);\n"
                   "  return vec.get_int(v, 0);\n"
                   "}\n");

        ::setenv("CURLEE_STDLIB_ROOT", stdlib_v1_root.string().c_str(), 1);
        const RunResult wrong_type = run_check(entry);
        const RunResult ok = run_check(entry_ok);
        const RunResult ran = run_cli({"curlee", "run", entry_ok.string()});
        ::unsetenv("CURLEE_STDLIB_ROOT");

        if (wrong_type.rc != 1)
        {
            die("expected check to fail for invalid stdlib vec argument type");
        }
        expect_contains(wrong_type.err, "argument type mismatch for call to 'get_int'");

        if (ok.rc != 0)
        {
            die("expected check to succeed when stdlib vec value is provided:\n" + ok.err);
        }
        // The U8..U64 vec wrappers carry opaque unsigned-element
        // parameters (issues #381, #390), so the trust manifest lists
        // them even though the check succeeds.
        expect_contains(ok.out, "curlee trust manifest:");
        expect_contains(ok.out, "opaque param value @");
        expect_empty(ok.err, "stderr");

        // The same program must also run: a checked Vec program that the
        // emitter rejects is a frontend/runtime surface mismatch.
        if (ran.rc != 0)
        {
            die("expected run to succeed for stdlib vec program:\n" + ran.err);
        }
        expect_contains(ran.out, "result 7");
    }

    // check: stdlib rng signatures require explicit cap rng.seeded values.
    {
        const fs::path root =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("check_stdlib_rng_" + std::to_string(pid));
        const fs::path entry = root / "main.curlee";
        const fs::path entry_ok = root / "main_ok.curlee";

        std::error_code ec;
        fs::remove_all(root, ec);

        write_text(entry,
                   "import std.rng as rng;\n\n"
                   "fn main() -> Int {\n"
                   "  return rng.next_int(10, 7);\n"
                   "}\n");

        write_text(entry_ok,
                   "import std.rng as rng;\n\n"
                   "fn main(r: cap rng.seeded) -> Int {\n"
                   "  return rng.next_int(10, r);\n"
                   "}\n");

        ::setenv("CURLEE_STDLIB_ROOT", stdlib_v1_root.string().c_str(), 1);
        const RunResult missing_cap = run_check(entry);
        const RunResult ok = run_check(entry_ok);
        const RunResult ran = run_cli({"curlee", "run", "--seed", "42", "--cap", "rng.seeded",
                                       entry_ok.string()});
        ::unsetenv("CURLEE_STDLIB_ROOT");

        if (missing_cap.rc != 1)
        {
            die("expected check to fail for invalid stdlib rng capability argument type");
        }
        expect_contains(missing_cap.err, "argument type mismatch for call to 'next_int'");

        if (ok.rc != 0)
        {
            die("expected check to succeed when stdlib rng capability value is provided");
        }
        expect_empty(ok.out, "stdout");
        expect_empty(ok.err, "stderr");

        if (ran.rc != 0)
        {
            die("expected run to succeed for stdlib rng program:\n" + ran.err);
        }
        expect_contains(ran.out, "curlee run: result");
    }

    // check: stdlib tty signatures require explicit cap io.tty values.
    {
        const fs::path root =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("check_stdlib_tty_" + std::to_string(pid));
        const fs::path entry = root / "main.curlee";
        const fs::path entry_ok = root / "main_ok.curlee";

        std::error_code ec;
        fs::remove_all(root, ec);

        write_text(entry,
                   "import std.tty as tty;\n\n"
                   "fn main() -> Unit {\n"
                   "  tty.clear(7);\n"
                   "  return;\n"
                   "}\n");

        write_text(entry_ok,
                   "import std.tty as tty;\n\n"
                   "fn main(t: cap io.tty) -> Unit {\n"
                   "  tty.clear(t);\n"
                   "  tty.write_at(0, 0, \"x\", t);\n"
                   "  tty.flush(t);\n"
                   "  return;\n"
                   "}\n");

        ::setenv("CURLEE_STDLIB_ROOT", stdlib_v1_root.string().c_str(), 1);
        const RunResult missing_cap = run_check(entry);
        const RunResult ok = run_check(entry_ok);
        const RunResult ran = run_cli({"curlee", "run", "--cap", "io.tty", entry_ok.string()});
        ::unsetenv("CURLEE_STDLIB_ROOT");

        if (missing_cap.rc != 1)
        {
            die("expected check to fail for invalid stdlib tty capability argument type");
        }
        expect_contains(missing_cap.err, "argument type mismatch for call to 'clear'");

        if (ok.rc != 0)
        {
            die("expected check to succeed when stdlib tty capability value is provided");
        }
        expect_empty(ok.out, "stdout");
        expect_empty(ok.err, "stderr");

        // write_at takes a String parameter, which runnable code
        // intentionally rejects (compiler_tests pins that contract), so
        // std.tty is check-only today: pin the exact rejection instead
        // of expecting a run.
        if (ran.rc == 0)
        {
            die("expected run to reject stdlib tty program (String parameter)");
        }
        expect_contains(ran.err, "parameter type not supported in runnable code: 'String'");
    }

    // check: unsafe rules are enforced for stdlib module implementations.
    {
        const fs::path root =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("check_stdlib_unsafe_gate_" + std::to_string(pid));
        const fs::path stdlib_root = root / "stdlib";
        const fs::path bad_module = stdlib_root / "std" / "badpython.curlee";
        const fs::path entry = root / "main.curlee";

        std::error_code ec;
        fs::remove_all(root, ec);

        write_text(bad_module,
                   "fn call0(p: cap python.ffi) -> Unit {\n"
                   "  python_ffi.call();\n"
                   "  return 0;\n"
                   "}\n");

        write_text(entry,
                   "import std.badpython as bad;\n\n"
                   "fn main(p: cap python.ffi) -> Unit {\n"
                   "  bad.call0(p);\n"
                   "  return 0;\n"
                   "}\n");

        ::setenv("CURLEE_STDLIB_ROOT", stdlib_root.string().c_str(), 1);
        const RunResult run = run_check(entry);
        ::unsetenv("CURLEE_STDLIB_ROOT");

        if (run.rc != 1)
        {
            die("expected check to fail when stdlib python_ffi usage is not inside unsafe");
        }
        expect_contains(run.err, "python_ffi is not part of the Curlee v1 surface");
    }

    // #315: a bare entry filename has an empty parent_path(). It must resolve
    // imports exactly like ./entry.curlee, never pass an empty path to
    // filesystem::absolute and abort the process.
    {
        const fs::path root =
            fs::temp_directory_path() / "curlee_cli_tests_cli_check_import_path" /
            ("bare_relative_import_" + std::to_string(pid));
        std::error_code ec;
        fs::remove_all(root, ec);
        write_text(root / "mathmod.curlee",
                   "fn add1(x: Int) -> Int { return x + 1; }\n");
        write_text(root / "entry.curlee",
                   "import mathmod;\n\n"
                   "fn main() -> Int { return 42; }\n");

        const fs::path old_cwd = fs::current_path();
        fs::current_path(root);
        const RunResult bare_check =
            run_cli({"curlee", "check", "entry.curlee"});
        const RunResult dotted_check =
            run_cli({"curlee", "check", "./entry.curlee"});
        const RunResult absolute_check =
            run_cli({"curlee", "check", (root / "entry.curlee").string()});
        const RunResult bare_run = run_cli({"curlee", "run", "entry.curlee"});
        const RunResult bare_build = run_cli(
            {"curlee", "build", "--target", "freestanding-c", "-o", "entry.c",
             "entry.curlee"});
        fs::current_path(old_cwd);

        if (bare_check.rc != 0 || dotted_check.rc != 0 ||
            absolute_check.rc != 0 || bare_run.rc != 0 ||
            bare_build.rc != 0)
        {
            die("bare, ./, and absolute import forms must succeed; stderr:\n" +
                bare_check.err + bare_run.err + bare_build.err);
        }
        expect_empty(bare_check.err, "bare check stderr");
        expect_contains(bare_run.out, "curlee run: result 42");
        if (!fs::is_regular_file(root / "entry.c"))
        {
            die("bare relative build did not write entry.c");
        }
    }

    return 0;
}
