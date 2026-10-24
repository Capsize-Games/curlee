// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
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
//   * a FIFO standing in for the target        -> "not a regular file" (no block)
//   * an unreadable file                       -> "cannot open"
//   * a symlink escaping the declaring dir     -> "resolves outside"
//   * an absolute symlink outside the dir      -> "resolves outside"
//   * a legitimate in-directory symlink        -> accepted (rc 0)
//   * a raw NUL byte in the path literal       -> "control characters"
//
// Plus the phase I-A TOCTOU regression (issue #306): a concurrent writer that
// flips the blob name between a regular file and an escaping symlink must never
// make the outside bytes get ingested. That harness is inherently probabilistic
// and is marked as such at its definition below.
#include <atomic>
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <thread>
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

// Assemble a minimal valid `[U8; count]` `.npy` blob (v1.0, 64-byte-aligned
// header).
std::string u8_blob(std::size_t count)
{
    const std::string dict = "{'descr': '|u1', 'fortran_order': False, 'shape': (" +
                             std::to_string(count) + ",), }";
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
    out += std::string(count, '\0');
    return out;
}

// Create `dir`, write `dir/check.curlee` referencing `ingest_path`, and run
// `curlee check` on it.
CapturedRun check_ingest(const fs::path& dir, const std::string& ingest_path)
{
    write_file(dir / "check.curlee",
               "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\n"
               "static w: [U8; 4] = ingest(\"" +
                   ingest_path + "\");\n");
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
    write_file(base / "unreadable.npy", u8_blob(4));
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
    write_file(parent / "outside.npy", u8_blob(4));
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
    write_file(base / "real.npy", u8_blob(4));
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

// A FIFO standing in for the target is refused *and must not block*. This is
// deterministic and pins the descriptor type rule introduced with the
// single-open fix: the pre-open `stat` rejects a non-regular object, so the
// `open` (which would block on a FIFO with no writer) is never reached.
void test_fifo()
{
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "curlee_ingest_fifo_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    if (::mkfifo((base / "pipe.npy").c_str(), 0600) != 0)
    {
        std::cerr << "note: skipping FIFO case (mkfifo unavailable)\n";
        fs::remove_all(base, ec);
        return;
    }
    expect_rejected("fifo", check_ingest(base, "pipe.npy"), "not a regular file");
    fs::remove_all(base, ec);
}

// PROBABILISTIC REGRESSION (issue #306 phase I-A) — the verifier's bounded
// racing harness, ported from `.headlesscode/scratch/final/toctou_repro.py`.
//
// A racer thread flips `decl/w.npy` between a valid `[U8; 4]` regular file and a
// symlink to `../outside.npy` (a `[U8; 5]` blob). Before the single-descriptor
// fix the check and the read were both by name, so a read that landed in the
// window between them ingested the OUTSIDE bytes — observable here as
// "blob has 5 elements, declared [U8; 4]".
//
// This cannot be made deterministic: the escape exists only for the window
// between the check and the open, and that window is not reachable from a test
// without a race. It is nevertheless sound as a regression because it only
// FAILS when the invariant is broken (an outside read is observed); if the
// racer loses every race the iteration passes vacuously. A false failure is
// therefore impossible — only a false negative (silence) is, which is why the
// mechanism is also covered deterministically by the FIFO / directory /
// symlink cases above.
void test_toctou_race_is_refused()
{
    std::error_code ec;
    const fs::path parent = fs::temp_directory_path() / "curlee_ingest_toctou_case";
    const fs::path base = parent / "decl";
    fs::remove_all(parent, ec);
    fs::create_directories(base, ec);
    if (ec)
    {
        fail("failed to create TOCTOU case tree: " + ec.message());
        return;
    }
    write_file(parent / "outside.npy", u8_blob(5));
    const std::string inside = u8_blob(4);
    write_file(base / "w.npy", inside);
    write_file(base / "check.curlee",
               "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\nstatic w: [U8; 4] = ingest(\"w.npy\");\n");

    const fs::path target = base / "w.npy";
    std::atomic<bool> stop{false};
    std::atomic<long> flips{0};
    std::thread racer(
        [&]
        {
            while (!stop.load(std::memory_order_relaxed))
            {
                std::error_code racer_ec;
                fs::remove(target, racer_ec);
                fs::create_symlink("../outside.npy", target, racer_ec);
                flips.fetch_add(1, std::memory_order_relaxed);
                fs::remove(target, racer_ec);
                write_file(target, inside);
                flips.fetch_add(1, std::memory_order_relaxed);
            }
        });

    constexpr int kAttempts = 120;
    int outside_reads = 0;
    for (int i = 0; i < kAttempts; ++i)
    {
        const CapturedRun run = run_cli({"curlee", "check", (base / "check.curlee").string()});
        if (run.err.find("5 elements") != std::string::npos)
        {
            ++outside_reads;
        }
    }
    stop.store(true, std::memory_order_relaxed);
    racer.join();

    if (outside_reads != 0)
    {
        fail("TOCTOU: the outside blob was ingested " + std::to_string(outside_reads) +
             "/" + std::to_string(kAttempts) + " time(s) despite the single-descriptor rule");
    }
    std::cerr << "note: TOCTOU race harness ran " << kAttempts << " attempts with "
              << flips.load() << " name flips, " << outside_reads << " outside reads\n";
    fs::remove_all(parent, ec);
}

void test_nul_path()
{
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "curlee_ingest_nul_case";
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    // A raw NUL byte inside the string literal (not the two-character `\0`).
    std::string src = "// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary\nstatic w: [U8; 4] = ingest(\"inside";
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
    test_fifo();
    test_unreadable_file();
    test_escaping_symlink();
    test_legitimate_in_directory_symlink();
    test_nul_path();
    test_toctou_race_is_refused();

    if (g_failures != 0)
    {
        std::cerr << g_failures << " ingest robustness case(s) failed\n";
        return 1;
    }
    std::cout << "OK\n";
    return 0;
}
