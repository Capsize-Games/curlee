// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// An ingested array's content is fixed at compile time (the resolver's
// ingestion pass is its only writer, and it runs once, before
// verification): a runtime store into one is a hard error. The
// min/max-range-fact consequence of that immutability is covered
// separately in cli_check_ingest_bounds_tests.cpp, kept apart to stay
// under the project's file-size limit.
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
           ("curlee_cli_ingest_immutable_" + name + "_" + std::to_string(pid));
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

int main()
{
    const fs::path dir = test_dir("write_rejected");
    write_binary_file(dir / "tbl.npy", build_npy_u1({0, 1, 2, 3, 4, 5, 6, 7}));
    write_file(dir / "t.curlee",
              "static tbl: [U8; 8] = ingest(\"tbl.npy\");\n"
              "fn f() -> Int {\n"
              "  tbl[0] = 5;\n"
              "  return 0;\n"
              "}\n");

    const auto checked =
        run_cli_capture({"curlee", "check", (dir / "t.curlee").string()});
    if (checked.rc != 1)
    {
        fail("expected check to fail for a store into an ingested array");
    }
    expect_contains(checked.err, "this array is immutable", "stderr");

    return 0;
}
