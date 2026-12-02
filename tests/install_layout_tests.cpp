// SPDX-License-Identifier: Apache-2.0
//
// Install-layout tests (issue #388). Happy: the CLI carries
// exe-relative install candidates in its default stdlib roots. Sad: a
// missing import still fails closed with those defaults. Bad: release
// artifacts never claim Windows or macOS support.
#include <cctype>
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "cli_harness.h"
#include "cli_install_discovery.h"

namespace
{

std::string slurp(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        fail("cannot open file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

void expect_not_contains_ci(const std::string& haystack,
                            const std::string& needle,
                            const std::string& what)
{
    std::string hay = haystack;
    std::string ndl = needle;
    for (char& c : hay)
    {
        c = static_cast<char>(std::tolower(c));
    }
    for (char& c : ndl)
    {
        c = static_cast<char>(std::tolower(c));
    }
    if (hay.find(ndl) != std::string::npos)
    {
        fail("expected " + what + " to omit '" + needle + "'");
    }
}

bool ends_with(const std::string& value, const std::string& suffix)
{
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(),
                         suffix) == 0;
}

// Scrub the source-tree overrides so the defaults under test are the
// ones an installed binary (or a clean container) would see.
struct InstallEnv
{
    std::string stdlib_root;
    bool had_stdlib_root = false;
    std::string runtime_dir;
    bool had_runtime_dir = false;
};

InstallEnv scrub_install_env()
{
    InstallEnv kept;
    if (const char* saved = ::getenv("CURLEE_STDLIB_ROOT"))
    {
        kept.stdlib_root = saved;
        kept.had_stdlib_root = true;
    }
    if (const char* saved = ::getenv("CURLEE_RUNTIME_DIR"))
    {
        kept.runtime_dir = saved;
        kept.had_runtime_dir = true;
    }
    ::unsetenv("CURLEE_STDLIB_ROOT");
    ::unsetenv("CURLEE_RUNTIME_DIR");
    return kept;
}

void restore_install_env(const InstallEnv& kept)
{
    if (kept.had_stdlib_root)
    {
        ::setenv("CURLEE_STDLIB_ROOT", kept.stdlib_root.c_str(), 1);
    }
    if (kept.had_runtime_dir)
    {
        ::setenv("CURLEE_RUNTIME_DIR", kept.runtime_dir.c_str(), 1);
    }
}

void check_default_roots_carry_install_layout()
{
    const InstallEnv kept = scrub_install_env();
    const std::vector<std::filesystem::path> roots =
        curlee::cli::detail::default_stdlib_roots();
    restore_install_env(kept);

    // One entry per distinct executable directory; duplicates from
    // /proc/self/exe and argv0 spelling the same directory collapse.
    if (roots.empty())
    {
        fail("expected exe-relative default stdlib roots");
    }
    for (const auto& root : roots)
    {
        if (!ends_with(root.string(), "share/curlee/stdlib/v1"))
        {
            fail("default stdlib root misses install layout: " +
                 root.string());
        }
    }
}

void check_missing_import_fails_closed()
{
    const InstallEnv kept = scrub_install_env();

    const fs::path dir =
        temp_path("curlee_install_missing_" + std::to_string(::getpid()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    write_text_file(dir / "main.curlee",
                    "import std.no_such_module_xyz;\n\n"
                    "fn main() -> Int {\n"
                    "  return 0;\n"
                    "}\n");
    std::string out;
    std::string err;
    const int rc = run_cli_capture(
        {"curlee", "check", (dir / "main.curlee").string()}, out, err);
    fs::remove_all(dir, ec);
    restore_install_env(kept);

    if (rc == 0)
    {
        fail("expected missing stdlib import to fail, output: " + out);
    }
    expect_contains(err, "import not found", "missing-import diagnostic");
}

void check_release_stays_linux_only(const fs::path& src)
{
    const std::string release_yml =
        slurp(src / ".github" / "workflows" / "release.yml");
    expect_contains(release_yml, "linux", "release platform");
    // No other-OS runners, triples or installers may appear; naming
    // Windows/macOS only to disclaim them stays allowed.
    expect_not_contains_ci(release_yml, "macos-latest", "release runner");
    expect_not_contains_ci(release_yml, "windows-latest",
                           "release runner");
    expect_not_contains_ci(release_yml, "darwin", "release triple");
    expect_not_contains_ci(release_yml, ".exe", "release installer");
    expect_not_contains_ci(release_yml, ".msi", "release installer");
    expect_not_contains_ci(release_yml, ".dmg", "release installer");
    expect_contains(release_yml, "only supported host",
                    "explicit Linux-only release scope");

    const std::string presets =
        slurp(src / "CMakePresets.json");
    expect_contains(presets, "Linux", "preset platform");
    expect_not_contains_ci(presets, "macos", "preset platform");
    expect_not_contains_ci(presets, "darwin", "preset platform");
    expect_not_contains_ci(presets, "windows", "preset platform");

    const std::string cmake_lists = slurp(src / "CMakeLists.txt");
    expect_contains(cmake_lists, "Curlee supports Linux only",
                    "configure-time platform gate");
    expect_contains(cmake_lists, "CPACK_SYSTEM_NAME", "CPack platform");

    const std::string platform_doc =
        slurp(src / "docs" / "platform-support.md");
    expect_contains(platform_doc, "unsupported", "platform scope");
}

}  // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: curlee_install_layout_tests <source-dir>\n";
        return 2;
    }
    check_default_roots_carry_install_layout();
    check_missing_import_fails_closed();
    check_release_stays_linux_only(fs::path(argv[1]));
    std::cout << "OK\n";
    return 0;
}
