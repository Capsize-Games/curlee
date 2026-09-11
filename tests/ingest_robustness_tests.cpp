// SPDX-License-Identifier: MIT
//
// Issue #311 phase I-A robustness tests. Every `ingest(...)` failure must be a
// span-precise diagnostic with a non-zero exit — never a process abort. The
// cases that need filesystem objects a git checkout cannot portably carry (a
// directory, symlinks, an unreadable file, a path with a raw NUL) are built in
// a temp tree here and removed afterwards.
//
// Covered:
//   * a path resolving to a directory          -> "not a regular file"
//   * a symlink resolving to a directory       -> "not a regular file"
//   * an unreadable file                       -> "cannot open"
//   * a symlink escaping the declaring dir     -> "resolves outside"
//   * an absolute symlink outside the dir      -> "resolves outside"
//   * a legitimate in-directory symlink        -> accepted (rc 0)
//   * a raw NUL byte in the path literal       -> "control characters"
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

namespace
{

int g_failures = 0;

void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    ++g_failures;
}

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

CapturedRun run_cli(std::vector<std::string> argv_storage)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;
    std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<char*> argv;
    argv.reserve(argv_storage.size());
    for (std::string& s : argv_storage)
    {
        argv.push_back(s.data());
    }
    CapturedRun run;
    run.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    run.out = captured_out.str();
    run.err = captured_err.str();
    return run;
}

void write_file(const fs::path& path, const std::string& contents)
{
    std::ofstream out(path, std::ios::binary);
    out << contents;
}

// Assemble a minimal valid `[U8; 4]` `.npy` blob (v1.0, 64-byte-aligned header).
std::string u8_4_blob()
{
    const std::string dict = "{'descr': '|u1', 'fortran_order': False, 'shape': (4,), }";
    const std::size_t total = 10 + dict.size() + 1;
    const std::size_t pad = (64 - total % 64) % 64;
    std::string header = dict + std::string(pad, ' ') + "\n";

    std::string out("\x93NUMPY", 6);
    out.push_back('\x01');
    out.push_back('\x00');
    const auto len = static_cast<unsigned>(header.size());
    out.push_back(static_cast<char>(len & 0xFF));
    out.push_back(static_cast<char>((len >> 8) & 0xFF));
    out += header;
    out += std::string("\x00\x00\x00\x00", 4);
    return out;
}

// Create `dir`, write `dir/check.curlee` referencing `ingest_path`, and run
// `curlee check` on it.
CapturedRun check_ingest(const fs::path& dir, const std::string& ingest_path)
{
    write_file(dir / "check.curlee",
               "// SPDX-License-Identifier: MIT\nstatic w: [U8; 4] = ingest(\"" + ingest_path +
                   "\");\n");
    return run_cli({"curlee", "check", (dir / "check.curlee").string()});
}

void expect_rejected(const std::string& name, const CapturedRun& run, const std::string& needle)
{
    if (run.rc == 0)
    {
        fail(name + ": expected non-zero exit (no abort, diagnostic)");
        return;
    }
    if (run.err.find(needle) == std::string::npos)
    {
        fail(name + ": expected stderr to contain '" + needle + "', got: " + run.err);
    }
}

void test_directory()
{
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "curlee_ingest_dir_case";
    fs::remove_all(base, ec);
    fs::create_directories(base / "adir", ec);
    if (ec)
    {
        fail("failed to create directory case tree: " + ec.message());
        return;
    }
    expect_rejected("directory", check_ingest(base, "adir"), "not a regular file");
    fs::remove_all(base, ec);
}

void test_symlink_to_directory()
{
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "curlee_ingest_dir_link_case";
    fs::remove_all(base, ec);
    fs::create_directories(base / "adir", ec);
    fs::create_directory_symlink("adir", base / "adir_link", ec);
    if (ec)
    {
        fail("failed to create symlink-to-directory: " + ec.message());
        fs::remove_all(base, ec);
        return;
    }
    expect_rejected("symlink-to-directory", check_ingest(base, "adir_link"), "not a regular file");
    fs::remove_all(base, ec);
}

void test_unreadable_file()
{
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "curlee_ingest_unreadable_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    write_file(base / "unreadable.npy", u8_4_blob());
    fs::permissions(base / "unreadable.npy", fs::perms::none, fs::perm_options::replace, ec);
    if (ec)
    {
        fail("failed to chmod unreadable file: " + ec.message());
        fs::remove_all(base, ec);
        return;
    }
    // Running as root defeats the permission bits; skip rather than flake.
    if (::access((base / "unreadable.npy").c_str(), R_OK) == 0)
    {
        std::cerr << "note: skipping unreadable-file case (permissions not enforced)\n";
        fs::permissions(base / "unreadable.npy",
                        fs::perms::owner_read | fs::perms::owner_write,
                        fs::perm_options::replace, ec);
        fs::remove_all(base, ec);
        return;
    }
    expect_rejected("unreadable-file", check_ingest(base, "unreadable.npy"), "cannot open");
    fs::permissions(base / "unreadable.npy",
                    fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    fs::remove_all(base, ec);
}

void test_escaping_symlink()
{
    std::error_code ec;
    const fs::path parent = fs::temp_directory_path() / "curlee_ingest_escape_case";
    const fs::path base = parent / "decl";
    fs::remove_all(parent, ec);
    fs::create_directories(base, ec);
    // A real blob OUTSIDE the declaring directory.
    write_file(parent / "outside.npy", u8_4_blob());
    fs::create_symlink("../outside.npy", base / "escape.npy", ec);
    if (ec)
    {
        fail("failed to create escaping symlink: " + ec.message());
        fs::remove_all(parent, ec);
        return;
    }
    expect_rejected("escaping-symlink", check_ingest(base, "escape.npy"),
                    "resolves outside the declaring directory");

    // An absolute symlink to the same outside file.
    fs::create_symlink(fs::absolute(parent / "outside.npy"), base / "abs_out.npy", ec);
    if (!ec)
    {
        expect_rejected("absolute-symlink", check_ingest(base, "abs_out.npy"),
                        "resolves outside the declaring directory");
    }
    else
    {
        fail("failed to create absolute symlink: " + ec.message());
    }
    fs::remove_all(parent, ec);
}

void test_legitimate_in_directory_symlink()
{
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "curlee_ingest_good_link_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    write_file(base / "real.npy", u8_4_blob());
    fs::create_symlink("real.npy", base / "link.npy", ec);
    if (ec)
    {
        fail("failed to create in-directory symlink: " + ec.message());
        fs::remove_all(base, ec);
        return;
    }
    const CapturedRun run = check_ingest(base, "link.npy");
    if (run.rc != 0)
    {
        fail("legitimate in-directory symlink must be accepted, got: " + run.err);
    }
    fs::remove_all(base, ec);
}

void test_nul_path()
{
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "curlee_ingest_nul_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    // A raw NUL byte inside the string literal (not the two-character `\0`).
    std::string src = "// SPDX-License-Identifier: MIT\nstatic w: [U8; 4] = ingest(\"inside";
    src.push_back('\0');
    src += ".npy\");\n";
    write_file(base / "check.curlee", src);
    const CapturedRun run = run_cli({"curlee", "check", (base / "check.curlee").string()});
    expect_rejected("nul-path", run, "control characters");
    fs::remove_all(base, ec);
}

} // namespace

int main()
{
    test_directory();
    test_symlink_to_directory();
    test_unreadable_file();
    test_escaping_symlink();
    test_legitimate_in_directory_symlink();
    test_nul_path();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " ingest robustness case(s) failed\n";
        return 1;
    }
    std::cout << "OK\n";
    return 0;
}
