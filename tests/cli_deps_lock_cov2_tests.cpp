// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for deps lockfile parser edges: unknown keys are ignored,
// empty import hashes are rejected, blank/junk lines and empty CSV
// entries are skipped, import-free entries lock cleanly, and the
// dependency-id helpers fail closed without a working directory.
#include <curlee/cli/cli.h>
#include <curlee/cli/dependency_id.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static int run_cli(const std::vector<std::string>& argv_storage,
                   std::string& out, std::string& err)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    auto* old_cout = std::cout.rdbuf(captured_out.rdbuf());
    auto* old_cerr = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args = argv_storage;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }

    const int rc =
        curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_cout);
    std::cerr.rdbuf(old_cerr);

    out = captured_out.str();
    err = captured_err.str();
    return rc;
}

static std::filesystem::path temp_path(const std::string& name)
{
    return std::filesystem::temp_directory_path() / name;
}

static std::string slurp(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        throw std::runtime_error("failed to open file: " +
                                 path.string());
    }

    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

static void write_all(const std::filesystem::path& path,
                      const std::string& contents)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        throw std::runtime_error("failed to open file for writing: " +
                                 path.string());
    }
    out << contents;
}

// Lockfile parser gap arms: unknown keys are ignored, and an import pin
// with an empty hash is rejected.
static std::string write_gap_project_and_lock(
    const std::filesystem::path& dir)
{
    namespace fs = std::filesystem;
    const fs::path gap = dir / "gap";
    fs::create_directories(gap / "lib");
    write_all(gap / "main.curlee",
              "import lib.a;\n\nfn main() -> Int {\n"
              "  return lib.a.one();\n}\n");
    write_all(gap / "lib" / "a.curlee",
              "fn one() -> Int {\n  return 1;\n}\n");
    const fs::path lock_path = gap / "deps.lock";

    std::string out;
    std::string err;
    if (run_cli({"curlee", "deps", "lock",
                 (gap / "main.curlee").string(),
                 lock_path.string()},
                out, err) != 0)
    {
        fail("expected gap deps lock to succeed; stderr: " + err);
    }

    std::ifstream in(lock_path, std::ios::binary);
    std::string lock_body((std::istreambuf_iterator<char>(in)),
                          std::istreambuf_iterator<char>());
    if (lock_body.empty())
    {
        fail("expected a lockfile body to mutate");
    }
    return lock_body;
}

static void check_gap_unknown_key_ignored(const std::filesystem::path& dir)
{
    namespace fs = std::filesystem;

    const std::string lock_body = write_gap_project_and_lock(dir);
    const fs::path lock_path = dir / "gap" / "deps.lock";
    const fs::path main = dir / "gap" / "main.curlee";

    std::string out;
    std::string err;

    // An unknown key is skipped without failing verification.
    write_all(lock_path, lock_body + "future_key = 1\n");
    if (run_cli({"curlee", "deps", "verify", main.string(),
                 lock_path.string()},
                out, err) != 0)
    {
        fail("expected verify to ignore an unknown key; stderr: " +
             err);
    }
}

static void check_gap_empty_hash_rejected(
    const std::filesystem::path& dir)
{
    namespace fs = std::filesystem;

    const std::string lock_body = write_gap_project_and_lock(dir);
    const fs::path lock_path = dir / "gap" / "deps.lock";
    const fs::path main = dir / "gap" / "main.curlee";

    std::string out;
    std::string err;

    // An import pin with an empty hash is rejected.
    const auto key_pos = lock_body.find("/lib/a:");
    if (key_pos == std::string::npos)
    {
        fail("expected an import pin in the lockfile");
    }
    const auto line_end = lock_body.find('\n', key_pos);
    if (line_end == std::string::npos)
    {
        fail("expected a newline after the imports line");
    }
    std::string empty_hash = lock_body;
    empty_hash.erase(key_pos + std::string("/lib/a:").size(),
                     line_end -
                         (key_pos + std::string("/lib/a:").size()));
    write_all(lock_path, empty_hash);
    const int rc = run_cli({"curlee", "deps", "verify", main.string(),
                            lock_path.string()},
                           out, err);
    if (rc == 0)
    {
        fail("expected verify to reject an empty import hash");
    }
    if (err.find("invalid lockfile import pin") == std::string::npos)
    {
        fail("expected an invalid-pin diagnostic; stderr: " + err);
    }
}

static void check_blank_and_junk_lines(
    const std::filesystem::path& dir,
    const std::filesystem::path& lock_path)
{
    namespace fs = std::filesystem;

    // A lockfile with blank lines, comment-free junk lines and an empty
    // trailing entry still verifies: blank lines and lines without '='
    // are skipped, and empty CSV entries are dropped.
    {
        // Refresh the lock so it matches the current entry and modules.
        std::string out;
        std::string err;
        const int lock_rc =
            run_cli({"curlee", "deps", "lock", "--root", dir.string(),
                     "main.curlee", lock_path.string()},
                    out, err);
        if (lock_rc != 0)
        {
            fail("expected deps lock refresh before edge test: " +
                 err);
        }

        const fs::path edge_lock = dir / "edge.lock";
        const std::string lock_body = slurp(lock_path);
        const auto entry_pos = lock_body.find("entry_hash=");
        const auto imports_pos = lock_body.find("imports=");
        if (entry_pos == std::string::npos ||
            imports_pos == std::string::npos)
        {
            fail("expected entry_hash and imports lines in lockfile");
        }
        const auto entry_end = lock_body.find('\n', entry_pos);
        const std::string entry_hash = lock_body.substr(
            entry_pos + std::string("entry_hash=").size(),
            entry_end - (entry_pos + std::string("entry_hash=").size()));
        const std::string pins =
            lock_body.substr(imports_pos + std::string("imports=").size());
        write_all(edge_lock,
                  "CURLEE_DEPS_LOCK\n"
                  "\n"
                  "format_version=1\n"
                  "this line has no equals sign\n"
                  "entry_hash=" +
                      entry_hash +
                      "\n"
                      "imports=," +
                      pins);
        // NOTE: `pins` above already ends with '\n' (it is the tail of the
        // source lockfile), so the empty entry before it is a mid-list gap
        // and the file stays newline-terminated.
        const int rc =
            run_cli({"curlee", "deps", "verify", "--root", dir.string(),
                     "main.curlee", edge_lock.string()},
                    out, err);
        if (rc != 0)
        {
            fail("expected verify to skip blank and junk lines: " +
                 err);
        }
    }
}

static void check_import_free_entry(
    const std::filesystem::path& dir)
{
    namespace fs = std::filesystem;

    // A program with no imports locks and verifies with an empty pin list.
    {
        const fs::path solo = dir / "solo.curlee";
        const fs::path solo_lock = dir / "solo.lock";
        write_all(solo,
                  "fn main() -> Int {\n"
                  "  return 1;\n"
                  "}\n");

        std::string out;
        std::string err;
        const int rc = run_cli({"curlee", "deps", "lock", "--root",
                                dir.string(), "solo.curlee",
                                solo_lock.string()},
                               out, err);
        if (rc != 0)
        {
            fail("expected deps lock for an import-free entry: " + err);
        }
        const std::string solo_body = slurp(solo_lock);
        if (solo_body.find("imports=\n") == std::string::npos)
        {
            fail("expected an empty imports line for no imports");
        }

        const int verify_rc =
            run_cli({"curlee", "deps", "verify", "--root", dir.string(),
                     "solo.curlee", solo_lock.string()},
                    out, err);
        if (verify_rc != 0)
        {
            fail("expected verify for an import-free entry: " + err);
        }
    }
}

static void check_dependency_id_inside()
{
    namespace fs = std::filesystem;

    // dependency_id.h edge cases: an empty path is never "inside" a
    // root, while an identical path counts as inside.
    {
        namespace detail = curlee::cli::detail;

        if (detail::is_relative_inside(fs::path(), fs::path("/a")))
        {
            fail("expected an empty path to be outside every root");
        }
        if (!detail::is_relative_inside(fs::path("a"),
                                        fs::path("a")))
        {
            fail("expected an identical path to count as inside");
        }
    }
}

static void check_dependency_id_without_cwd()
{
    namespace fs = std::filesystem;

    // An unresolvable working directory fails closed.
    {
        namespace detail = curlee::cli::detail;

        char cwd_buffer[4096];
        if (::getcwd(cwd_buffer, sizeof(cwd_buffer)) == nullptr)
        {
            fail("expected getcwd to succeed for the cwd probe");
        }
        const std::string saved_cwd(cwd_buffer);
        const fs::path probe_dir =
            fs::path(saved_cwd) / "curlee_cli_impl_gaps_cwd";
        fs::remove_all(probe_dir);
        std::error_code mkdir_ec;
        fs::create_directories(probe_dir, mkdir_ec);
        if (mkdir_ec)
        {
            fail("failed to create the cwd probe directory");
        }
        if (::chdir(probe_dir.string().c_str()) != 0)
        {
            fail("failed to enter the cwd probe directory");
        }
        std::error_code rm_ec;
        fs::remove_all(probe_dir, rm_ec);
        if (rm_ec)
        {
            ::chdir(saved_cwd.c_str());
            fail("failed to unlink the cwd probe directory");
        }

        // With no resolvable working directory, absolute resolution of a
        // relative path fails closed instead of throwing.
        if (detail::normalized_absolute(fs::path("x.curlee")).has_value())
        {
            ::chdir(saved_cwd.c_str());
            fail("expected absolute resolution to fail without a cwd");
        }
        if (detail::stable_dependency_id_for_path(fs::path("m.curlee"),
                                                  fs::path("."), {})
                .has_value())
        {
            ::chdir(saved_cwd.c_str());
            fail("expected the stable id to fail without a cwd");
        }

        if (::chdir(saved_cwd.c_str()) != 0)
        {
            fail("failed to restore the working directory");
        }
        if (!detail::normalized_absolute(fs::path("x.curlee"))
                 .has_value())
        {
            fail("expected absolute resolution to work after restore");
        }
    }
}

int main()
{
    namespace fs = std::filesystem;

    unsetenv("CURLEE_STDLIB_ROOT");

    const fs::path dir = temp_path("curlee_cli_deps_lock_cov2_tests");
    fs::remove_all(dir);
    fs::create_directories(dir / "lib");

    const fs::path entry = dir / "main.curlee";
    const fs::path lock_path = dir / "deps.lock";

    write_all(entry,
              "import lib.b;\nimport lib.a;\n\nfn main() -> Int {\n"
              "  return lib.a.one() + lib.b.two();\n}\n");
    write_all(dir / "lib" / "a.curlee",
              "fn one() -> Int {\n  return 1;\n}\n");
    write_all(dir / "lib" / "b.curlee",
              "fn two() -> Int {\n  return 2;\n}\n");

    check_blank_and_junk_lines(dir, lock_path);
    check_import_free_entry(dir);
    check_dependency_id_inside();
    check_dependency_id_without_cwd();
    check_gap_unknown_key_ignored(dir);
    check_gap_empty_hash_rejected(dir);

    fs::remove_all(dir);
    std::cout << "OK\n";
    return 0;
}
