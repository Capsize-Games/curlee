// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for module resolution and dependency-id edges: an
// ambiguous import across two roots fails with a remove/rename hint,
// the `.curlee` suffix handling in dependency ids, and the fail-closed
// behavior when the working directory cannot be resolved.
#include <curlee/cli/dependency_id.h>
#include <curlee/resolver/module_loader.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static fs::path make_temp_dir(const std::string& stem)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    const fs::path dir = fs::temp_directory_path() /
                         "curlee_module_loader_tests" /
                         (stem + "_" + std::to_string(pid));

    std::error_code ec;
    fs::remove_all(dir, ec);
    ec = {};
    fs::create_directories(dir, ec);
    if (ec)
    {
        fail("failed to create temp dir: " + dir.string() + ": " +
             ec.message());
    }
    return dir;
}

static void write_file(const fs::path& path,
                       std::string_view contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create dirs for: " + path.string() + ": " +
             ec.message());
    }

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        fail("failed to open temp file: " + path.string());
    }
    f << contents;
    if (!f)
    {
        fail("failed to write temp file: " + path.string());
    }
}

static void check_ambiguous_import_hint()
{
    // Ambiguous import: the same module in two roots fails with a hint.
    {
        const fs::path dir = make_temp_dir("resolve_ambiguous");
        const fs::path importing = dir / "workspace";
        const fs::path entry = dir / "entry";

        write_file(importing / "dup.curlee",
                   "fn dup() -> Int { return 1; }\n");
        write_file(entry / "dup.curlee",
                   "fn dup() -> Int { return 2; }\n");

        curlee::resolver::ModuleSearchOptions opts;
        opts.importing_file_dir = importing;
        opts.entry_dir = entry;
        opts.allow_stdlib = false;

        const std::vector<std::string_view> import_path = {"dup"};
        const auto got =
            curlee::resolver::resolve_module_path(import_path, opts);
        if (got)
        {
            fail("expected ambiguous module lookup to fail");
        }

        const auto& d = got.error();
        if (d.message.find("ambiguous import:") == std::string::npos)
        {
            fail("expected ambiguous-import diagnostic message");
        }
        if (d.notes.empty() ||
            d.notes.back().message.find("remove/rename") ==
                std::string::npos)
        {
            fail("expected remove/rename hint in diagnostic note");
        }
    }
}

static void check_dependency_id_suffix_forms()
{
    // dependency_id.h: the `.curlee` suffix is stripped, other suffixes
    // pass through, and a miss across every stdlib root yields nullopt.
    {
        namespace detail = curlee::cli::detail;
        if (detail::format_dependency_id("p/", "d/f.curlee") !=
            "p/d/f")
        {
            fail("expected the .curlee suffix to be stripped");
        }
        if (detail::format_dependency_id("p/", "d/f.txt") !=
            "p/d/f.txt")
        {
            fail("expected a non-.curlee suffix to pass through");
        }
        const auto miss = detail::stdlib_dependency_id(
            fs::path("/nope/m.curlee"),
            {fs::path("/r1"), fs::path("/r2")});
        if (miss.has_value())
        {
            fail("expected no stdlib id outside every root");
        }
        const auto hit = detail::stdlib_dependency_id(
            fs::path("/r2/sub/m.curlee"),
            {fs::path("/r1"), fs::path("/r2")});
        if (!hit.has_value() || *hit != "stdlib1/sub/m")
        {
            fail("expected the second-root stdlib id");
        }
    }
}

static void check_dependency_id_without_cwd()
{
    // dependency_id.h: with no resolvable working directory, an absolute
    // module still resolves while a relative entry fails, so the stable
    // id fails closed on the entry side.
    {
        namespace detail = curlee::cli::detail;
        char cwd_buffer[4096];
        if (::getcwd(cwd_buffer, sizeof(cwd_buffer)) == nullptr)
        {
            fail("expected getcwd to succeed for the entry probe");
        }
        const std::string saved_cwd(cwd_buffer);
        const fs::path probe_dir =
            fs::path(saved_cwd) / "curlee_module_loader_cwd";
        std::error_code ec;
        fs::remove_all(probe_dir, ec);
        fs::create_directories(probe_dir, ec);
        if (ec)
        {
            fail("failed to create the entry probe directory");
        }
        if (::chdir(probe_dir.string().c_str()) != 0)
        {
            fail("failed to enter the entry probe directory");
        }
        std::error_code rm_ec;
        fs::remove_all(probe_dir, rm_ec);
        if (rm_ec)
        {
            ::chdir(saved_cwd.c_str());
            fail("failed to unlink the entry probe directory");
        }
        if (!detail::normalized_absolute(fs::path("/abs/m.curlee"))
                 .has_value())
        {
            ::chdir(saved_cwd.c_str());
            fail("expected absolute resolution without a cwd");
        }
        if (detail::stable_dependency_id_for_path(
                fs::path("/abs/m.curlee"), fs::path("."), {})
                .has_value())
        {
            ::chdir(saved_cwd.c_str());
            fail("expected the stable id to fail on the entry side");
        }
        if (::chdir(saved_cwd.c_str()) != 0)
        {
            fail("failed to restore the working directory");
        }
    }
}

int main()
{
    check_ambiguous_import_hint();
    check_dependency_id_suffix_forms();
    check_dependency_id_without_cwd();
    std::cout << "OK\n";
    return 0;
}
