// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Issue #312: an immutable `ingest`-initialised static array is
// verifier-visible constant data, while genuinely mutable module state
// stays opaque. Positive cases prove contracts over exact ingested
// values; negative cases pin the unchanged mutable behavior and the
// rejection of whole-array reassignment.
#include <cstdint>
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

static void expect_contains(const std::string& haystack,
                            const std::string& needle, const std::string& what)
{
    if (haystack.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle + "'\n---\n" +
            haystack + "\n---");
    }
}

static void write_file(const fs::path& path, const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string());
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

static std::string build_npy_u1(const std::vector<std::uint8_t>& values)
{
    const std::string dict = "{'descr': '|u1', 'fortran_order': False, "
                             "'shape': (" +
                             std::to_string(values.size()) + ",), }";
    const std::size_t total = 10 + dict.size() + 1;
    const std::size_t padding = (64 - total % 64) % 64;
    const std::string header = dict + std::string(padding, ' ') + "\n";

    std::string out;
    out += "\x93NUMPY";
    out.push_back(static_cast<char>(1));
    out.push_back(static_cast<char>(0));
    const auto hlen = static_cast<std::uint16_t>(header.size());
    out.push_back(static_cast<char>(hlen & 0xFF));
    out.push_back(static_cast<char>((hlen >> 8) & 0xFF));
    out += header;
    for (const auto v : values)
    {
        out.push_back(static_cast<char>(v));
    }
    return out;
}

static void write_binary_file(const fs::path& path, const std::string& bytes)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string());
    }

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        fail("failed to open file: " + path.string());
    }
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!f)
    {
        fail("failed to write file: " + path.string());
    }
}

static fs::path test_dir(const std::string& name)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    return fs::temp_directory_path() /
           ("curlee_cli_ingest_const_" + name + "_" + std::to_string(pid));
}

static void write_tbl(const fs::path& dir)
{
    write_binary_file(dir / "tbl.npy", build_npy_u1({3, 1, 4, 1, 5, 9, 2, 6}));
}

static void check_pass(const std::string& name, const std::string& program)
{
    const fs::path dir = test_dir(name);
    write_tbl(dir);
    write_file(dir / "t.curlee", program);
    const auto checked =
        run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
    if (checked.rc != 0)
    {
        fail("expected check to pass for " + name + ":\n" + checked.err);
    }
}

static void check_fails(const std::string& name, const std::string& program,
                        const std::string& needle)
{
    const fs::path dir = test_dir(name);
    write_tbl(dir);
    write_file(dir / "t.curlee", program);
    const auto checked =
        run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
    if (checked.rc != 1)
    {
        fail("expected check to fail for " + name);
    }
    expect_contains(checked.err, needle, name + " stderr");
}

int main()
{
    // An `ensures` over the exact ingested value verifies end to end.
    check_pass("ensures_literal",
               "static w: [U8; 8] = ingest(\"tbl.npy\");\n"
               "fn get() -> Int [ ensures result == 3; ] {\n"
               "  return w[0];\n"
               "}\n"
               "fn main() -> Int { return get(); }\n");

    // A caller proves a callee's `requires` over an ingested element.
    check_pass("requires_callsite",
               "static w: [U8; 8] = ingest(\"tbl.npy\");\n"
               "fn need() -> Int [ requires w[2] == 4; ] {\n"
               "  return w[2];\n"
               "}\n"
               "fn main() -> Int { return need(); }\n");

    // The same shape over a mutable static stays unprovable.
    check_fails("mutable_unprovable",
                "static q: [U8; 8] = [0; 8];\n"
                "fn getq() -> Int [ ensures result == 3; ] {\n"
                "  return q[0];\n"
                "}\n"
                "fn main() -> Int { return getq(); }\n",
                "ensures clause not satisfied");

    // A scalar global in a contract is still rejected as opaque.
    check_fails("scalar_still_opaque",
                "static counter: Int = 0;\n"
                "fn bump() -> Int [ ensures result == counter + 1; ] {\n"
                "  counter = counter + 1;\n"
                "  return counter;\n"
                "}\n"
                "fn main() -> Int { return bump(); }\n",
                "opaque to the verifier");

    // Rebinding an immutable array would make it non-constant: rejected.
    check_fails("whole_assign_rejected",
                "static w: [U8; 8] = ingest(\"tbl.npy\");\n"
                "fn f() -> Int {\n"
                "  w = [0; 8];\n"
                "  return 0;\n"
                "}\n"
                "fn main() -> Int { return f(); }\n",
                "immutable");

    return 0;
}
