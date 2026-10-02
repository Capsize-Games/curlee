// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Every read of an ingested array assumes `min <= a[j] <= max` from the
// actual decoded data, not just the declared element kind's own width —
// sound because the array is immutable (see
// cli_check_ingest_immutable_tests.cpp, split out to stay under the
// project's file-size limit). An ingested table whose maximum is 63
// indexes a 64-element array with no guard; the identical table with one
// entry changed to 64 does not.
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
           ("curlee_cli_ingest_bounds_" + name + "_" + std::to_string(pid));
}

// A minimal, self-contained `.npy` v1.0 encoder for a `|u1` (byte) payload
// — byte-identical to scripts/make_npy_fixture.py's build_npy for this
// dtype, verified independently against that script's own output. Kept
// inline so this test has no runtime dependency on a repo-relative
// fixture path or a Python interpreter.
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
        fail("failed to create directories for: " + path.string() + ": " +
            ec.message());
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

static const char* kTblUser =
    "static tbl: [U8; 8] = ingest(\"tbl.npy\");\n"
    "fn f(i: Int) -> Int\n"
    "  [ requires 0 <= i && i < 8; ]\n"
    "{\n"
    "  let q: [Int; 64] = [0; 64];\n"
    "  return q[tbl[i]];\n"
    "}\n"
    "fn main() -> Int { return f(0); }\n";

int main()
{
    // An ingested table whose maximum is 63 indexes a 64-element array
    // with no guard.
    {
        const fs::path dir = test_dir("max63");
        write_binary_file(dir / "tbl.npy",
                          build_npy_u1({0, 1, 2, 3, 4, 5, 6, 63}));
        write_file(dir / "t.curlee", kTblUser);

        const auto strict = run_cli_capture(
            {"curlee", "check", "--strict-loops",
            (dir / "t.curlee").string()});
        if (strict.rc != 0)
        {
            fail("expected --strict-loops to pass for max=63 into a "
                "64-element array:\n" +
                strict.err);
        }

        const auto built = run_cli_capture(
            {"curlee", "build", "-o", "-", (dir / "t.curlee").string()});
        if (built.rc != 0)
        {
            fail("expected build to succeed for max=63:\n" + built.err);
        }
        expect_not_contains(built.out, "curlee_bounds_guard(",
                            "generated C");
    }

    // The identical table with one entry changed to 64 fails the same
    // proof (the array's declared U8 width alone would still allow it;
    // only the ingested data's own tighter bound rejects it).
    {
        const fs::path dir = test_dir("max64");
        write_binary_file(dir / "tbl.npy",
                          build_npy_u1({0, 1, 2, 3, 4, 5, 6, 64}));
        write_file(dir / "t.curlee", kTblUser);

        const auto checked =
            run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
        if (checked.rc != 1)
        {
            fail("expected check to fail for max=64 into a 64-element "
                "array");
        }
        expect_contains(checked.err, "array index out of bounds", "stderr");
    }

    return 0;
}
