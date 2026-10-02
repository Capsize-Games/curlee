// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Every U8/U16/U32 value carries its width's range fact (`0 <= v <= 2^k -
// 1`) the moment it is produced: an array element read, a function
// parameter, or an opaque hardware read (phys_read_*/port_in*/
// Phys<T>.read()). This is what lets `q[t[i]]` on a `t: [U8; N]` and a
// `q` long enough prove its bounds with no `requires`/guard, lets that
// fact survive being copied into a plain `Int` `let`, and lets a
// genuinely U8-typed parameter be stored into a U8 array element without
// tripping the narrowing-store obligation on a counterexample no real
// call could produce. Widening's own type-check acceptance is covered
// separately in cli_check_widening_tests.cpp; this file is about the
// runtime-guard/proof consequence of the fact once widening is legal.
#include <cstdlib>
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

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

static CapturedRun run_cli_capture(const std::vector<std::string>& args_in)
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

    CapturedRun result;
    result.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    result.out = captured_out.str();
    result.err = captured_err.str();
    return result;
}

static void expect_not_contains(const std::string& haystack,
                                const std::string& needle,
                                const std::string& what)
{
    if (haystack.find(needle) != std::string::npos)
    {
        fail("expected " + what + " NOT to contain '" + needle + "'\n---\n" +
            haystack + "\n---");
    }
}

static void write_file(const fs::path& path, const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string() + ": " +
            ec.message());
    }

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        fail("failed to open file: " + path.string());
    }

    f << contents;
    if (!f)
    {
        fail("failed to write file: " + path.string());
    }
}

static fs::path test_dir(const std::string& name)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    return fs::temp_directory_path() /
           ("curlee_cli_range_facts_" + name + "_" + std::to_string(pid));
}

// `q[t[i]]`, `t: [U8; 8]`, `q` long enough (256): the read's own range
// fact proves the index in bounds with no invariant/guard needed at all.
static const char* kIndexNoGuard =
    "fn main() -> Int {\n"
    "  let t: [U8; 8] = [0; 8];\n"
    "  let q: [Int; 256] = [0; 256];\n"
    "  let i: Int = 0;\n"
    "  return q[t[i]];\n"
    "}\n";

// The fact survives copying the widened value into a plain `Int` `let`.
static const char* kWidenedLetKeepsFact =
    "fn f(p: U8) -> Int {\n"
    "  let t: [U8; 8] = [0; 8];\n"
    "  t[0] = p;\n"
    "  let v: Int = t[0];\n"
    "  let q: [Int; 256] = [0; 256];\n"
    "  return q[v];\n"
    "}\n"
    "fn main() -> Int {\n"
    "  let s: [U8; 4] = [0; 4];\n"
    "  return f(s[0]);\n"
    "}\n";

// A genuinely U8-typed parameter stored into a U8 array element: before
// the parameter fact, this failed the narrowing-store obligation with a
// `p@0 = 256` counterexample no call could ever actually produce.
static const char* kParamStoreNoFalseReject =
    "fn f(p: U8) -> Int {\n"
    "  let t: [U8; 8] = [0; 8];\n"
    "  t[0] = p;\n"
    "  return 0;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  let s: [U8; 4] = [0; 4];\n"
    "  return f(s[0]);\n"
    "}\n";

// An opaque MMIO read's width is a hardware guarantee, not a value the
// verifier trusts: `phys_read_u32` cannot physically return more than 32
// bits, so storing its result into a `[U32; N]` element is provable
// without laundering it through any contract (the multiboot2
// framebuffer-tag pattern this mirrors).
static const char* kPhysReadRangeFact =
    "static scratch: [U32; 4] = [0; 4];\n"
    "fn f(pm: cap phys.mem, addr: Int) -> Int {\n"
    "  unsafe {\n"
    "    let v: U32 = phys_read_u32(addr);\n"
    "    scratch[0] = v;\n"
    "  }\n"
    "  return 0;\n"
    "}\n";

// Same guarantee for a port I/O read.
static const char* kPortReadRangeFact =
    "static scratch: [U8; 4] = [0; 4];\n"
    "fn f(pm: cap phys.mem, port: Int) -> Int {\n"
    "  unsafe {\n"
    "    let v: U8 = port_inb(port);\n"
    "    scratch[0] = v;\n"
    "  }\n"
    "  return 0;\n"
    "}\n";

static void expect_check_ok_no_guard(const std::string& name,
                                     const std::string& src)
{
    const fs::path dir = test_dir(name);
    write_file(dir / "t.curlee", src);

    const auto strict = run_cli_capture(
        {"curlee", "check", "--strict-loops", (dir / "t.curlee").string()});
    if (strict.rc != 0)
    {
        fail("expected --strict-loops to pass for '" + name + "':\n" +
            strict.err);
    }

    const auto built = run_cli_capture(
        {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
    if (built.rc != 0)
    {
        fail("expected build to succeed for '" + name + "':\n" + built.err);
    }
    expect_not_contains(built.out, "curlee_bounds_guard", "generated C");
}

static void expect_check_ok(const std::string& name, const std::string& src)
{
    const fs::path dir = test_dir(name);
    write_file(dir / "t.curlee", src);
    const auto checked =
        run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
    if (checked.rc != 0)
    {
        fail("expected check to pass for '" + name + "':\n" + checked.err);
    }
}

int main()
{
    expect_check_ok_no_guard("index", kIndexNoGuard);
    expect_check_ok_no_guard("widened_let", kWidenedLetKeepsFact);
    expect_check_ok("param_store", kParamStoreNoFalseReject);
    expect_check_ok("phys_read", kPhysReadRangeFact);
    expect_check_ok("port_read", kPortReadRangeFact);

    return 0;
}
