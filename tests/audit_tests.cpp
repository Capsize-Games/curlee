// SPDX-License-Identifier: Apache-2.0
//
// The `tests/audit/` JOE OS port-readiness probes were previously
// compiled by hand only, so a language change could silently flip a
// probe's outcome (as happened when issue #277 turned the two U64
// `_fail` probes into passes). This harness pins every probe's current
// `curlee check` outcome: the expected passes must keep passing, the
// two remaining expected failures must keep failing with the recorded
// diagnostic, and the build-sized-static probe must fail without
// `--define` constants and pass with either build variant.
// Usage: curlee_audit_tests <tests/audit dir>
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

struct RunResult
{
    int rc = 0;
    std::string out;
    std::string err;
};

static RunResult run_cli(const std::vector<std::string>& args_in)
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
    RunResult run;
    run.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    run.out = captured_out.str();
    run.err = captured_err.str();
    return run;
}

static void expect_contains(const std::string& text, const std::string& needle,
                            const std::string& what)
{
    if (text.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle + "':\n" + text);
    }
}

static void expect_check(const fs::path& dir, const char* name,
                         bool should_pass, const std::string& needle = "")
{
    const fs::path file = dir / name;
    if (!fs::is_regular_file(file))
    {
        fail("missing audit probe: " + file.string());
    }
    const RunResult run = run_cli({"curlee", "check", file.string()});
    if (should_pass && run.rc != 0)
    {
        fail(std::string("expected check to pass for ") + name + ":\n" +
             run.err);
    }
    if (!should_pass)
    {
        if (run.rc == 0)
        {
            fail(std::string("expected check to fail for ") + name);
        }
        if (!needle.empty())
        {
            expect_contains(run.err, needle,
                            std::string("check failure for ") + name);
        }
    }
}

static void check_build_sized_static(const fs::path& dir)
{
    // Build-sized statics: undefined define names are not constants, so
    // the probe fails without defines and passes for either build.
    const fs::path sized = dir / "joeos_14_build_sized_static.curlee";
    if (!fs::is_regular_file(sized))
    {
        fail("missing audit probe: " + sized.string());
    }
    const RunResult no_defines = run_cli({"curlee", "check", sized.string()});
    if (no_defines.rc == 0)
    {
        fail("expected check without defines to fail for joeos_14");
    }
    expect_contains(no_defines.err, "array length must be",
                    "check failure for joeos_14");
    for (const char* boot : {"0", "1"})
    {
        const RunResult run =
            run_cli({"curlee", "check", "--define", "ASSET_W=4", "--define",
                     "ASSET_H=4", "--define",
                     std::string("JOE_PVH_BOOT=") + boot, sized.string()});
        if (run.rc != 0)
        {
            fail(std::string("expected check with JOE_PVH_BOOT=") + boot +
                 " to pass for joeos_14:\n" + run.err);
        }
    }

}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        fail("usage: curlee_audit_tests <tests/audit dir>");
    }
    const fs::path dir{argv[1]};

    for (const char* name : {"joeos_01_mutable_loop_state.curlee",
                             "joeos_02_port_constant_busywait.curlee",
                             "joeos_03_port_16bit_readback.curlee",
                             "joeos_04_port_runtime_computed.curlee",
                             "joeos_04b_port_let_bound.curlee",
                             "joeos_05_bitwise_pack_pci.curlee",
                             "joeos_06a_u64_from_int_fail.curlee",
                             "joeos_06b_u64_literal_fail.curlee",
                             "joeos_06c_u64_phys_ok.curlee",
                             "joeos_07a_array_ring.curlee",
                             "joeos_07b_ring_bookkeeping.curlee",
                             "joeos_08a_phys_write_loop.curlee",
                             "joeos_08b_layout_only.curlee",
                             "joeos_08b_layout_unsigned.curlee",
                             "joeos_08c_tag_read_bytes.curlee",
                             "joeos_08d_mb2_runtime_base.curlee",
                             "joeos_09_net_stack_globals.curlee",
                             "joeos_10_vbe_globals.curlee",
                             "joeos_11_phys_write_runtime.curlee",
                             "joeos_12_addr_of_roundtrip.curlee",
                             "joeos_13_addr_of_virtio_desc.curlee"})
    {
        expect_check(dir, name, true);
    }

    expect_check(dir, "joeos_08b2_struct_phys_read_fail.curlee", false,
                 "unsupported Phys element kind");
    expect_check(dir, "joeos_08b_struct_layout_probe.curlee", false,
                 "field 'pitch' type mismatch");

    check_build_sized_static(dir);
    std::cout << "OK\n";
    return 0;
}
