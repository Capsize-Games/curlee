// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 3 for src/resolver/module_loader.cpp: the `pkg.<name>`
// package surface (success incl. nested modules, unknown package,
// invalid names, hostile segments, escaping symlinks, removed package
// dirs), entry_dir variants (unset / same / different), debug-trace
// off on the not-found path, three-segment non-package paths, and a
// long import name (heap-path string building in diagnostics).
#include <curlee/resolver/module_loader.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

fs::path make_temp_dir(const std::string& stem)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    const fs::path dir = fs::temp_directory_path() /
                         "curlee_module_loader_cov3" /
                         (stem + "_" + std::to_string(pid));
    std::error_code ec;
    fs::remove_all(dir, ec);
    ec = {};
    fs::create_directories(dir, ec);
    if (ec)
    {
        fail("failed to create temp dir: " + ec.message());
    }
    return dir;
}

void write_file(const fs::path& path, std::string_view contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create dirs for: " + path.string());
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

using curlee::resolver::ModuleSearchOptions;
using curlee::resolver::PackageRoot;

ModuleSearchOptions base_opts(const fs::path& importing)
{
    ModuleSearchOptions opts;
    opts.importing_file_dir = importing;
    opts.allow_stdlib = false;
    return opts;
}

void expect_ok(const std::vector<std::string_view>& import_path,
               const ModuleSearchOptions& opts, const char* what)
{
    const auto got =
        curlee::resolver::resolve_module_path(import_path, opts);
    if (!got)
    {
        fail(std::string("expected resolution for ") + what + ": " +
             got.error().message);
    }
}

void expect_fail(const std::vector<std::string_view>& import_path,
                 const ModuleSearchOptions& opts, const std::string& needle,
                 const char* what)
{
    const auto got =
        curlee::resolver::resolve_module_path(import_path, opts);
    if (got)
    {
        fail(std::string("expected failure for ") + what);
    }
    if (got.error().message.find(needle) == std::string::npos)
    {
        fail(std::string("wrong diagnostic for ") + what + ": '" +
             got.error().message + "' (want '" + needle + "')");
    }
}

void check_package_success_and_nested()
{
    const fs::path dir = make_temp_dir("pkg_ok");
    const fs::path pkgdir = dir / "pkg-acme";
    write_file(pkgdir / "mod.curlee", "fn f() -> Int { return 1; }\n");
    write_file(pkgdir / "sub" / "deep.curlee",
               "fn g() -> Int { return 2; }\n");
    ModuleSearchOptions opts = base_opts(dir / "workspace");
    opts.packages = {PackageRoot{.name = "acme",
                                 .version = "1.0.0",
                                 .dir = pkgdir}};
    // Second package forces the candidate loop to iterate past a miss.
    opts.packages.push_back(PackageRoot{.name = "other",
                                        .version = "2.0.0",
                                        .dir = dir / "pkg-other"});
    expect_ok({"pkg", "acme", "mod"}, opts, "package module");
    expect_ok({"pkg", "acme", "sub", "deep"}, opts, "nested package module");
}

void check_package_failures()
{
    const fs::path dir = make_temp_dir("pkg_fail");
    const fs::path pkgdir = dir / "pkg-acme";
    write_file(pkgdir / "mod.curlee", "fn f() -> Int { return 1; }\n");
    ModuleSearchOptions opts = base_opts(dir / "workspace");
    opts.packages = {PackageRoot{.name = "acme",
                                 .version = "1.0.0",
                                 .dir = pkgdir}};
    expect_fail({"pkg", "nope", "mod"}, opts, "package not found: 'nope'",
                "unknown package");
    expect_fail({"pkg", "-bad", "mod"}, opts, "invalid package name '-bad'",
                "dash-leading package name");
    expect_fail({"pkg", "9bad", "mod"}, opts, "package not found: '9bad'",
                "digit-leading name resolves unknown");
    expect_fail({"pkg", "", "mod"}, opts, "invalid package name",
                "empty package name");
    const std::string too_long(65, 'a');
    expect_fail({std::string_view("pkg"), std::string_view(too_long),
                 std::string_view("mod")},
                opts, "invalid package name", "overlong package name");
    expect_fail({"pkg", "acme", ".."}, opts, "invalid package import",
                "dotdot segment");
    expect_fail({"pkg", "acme", "."}, opts, "invalid package import",
                "dot segment");
    expect_fail({"pkg", "acme", ""}, opts, "invalid package import",
                "empty segment");
    expect_fail({"pkg", "acme", "a/b"}, opts, "invalid package import",
                "slash segment");
    expect_fail({"pkg", "acme", "nothere"}, opts, "import not found",
                "missing package module");
    // `pkg` with fewer than three segments is not a package import at all.
    expect_fail({"pkg"}, opts, "import not found", "bare pkg");
    expect_fail({"pkg", "acme"}, opts, "import not found",
                "pkg without module");
    // Three segments not starting with `pkg` take the roots path.
    expect_fail({"aaa", "bbb", "ccc"}, opts, "import not found",
                "three-segment roots miss");
}

void check_package_symlink_escape()
{
    const fs::path dir = make_temp_dir("pkg_escape");
    const fs::path pkgdir = dir / "pkg-acme";
    const fs::path outside = dir / "outside";
    write_file(outside / "mod.curlee", "fn f() -> Int { return 1; }\n");
    std::error_code ec;
    fs::create_directories(pkgdir, ec);
    fs::create_directory_symlink(outside, pkgdir / "evil", ec);
    if (ec)
    {
        fail("failed to create escape symlink: " + ec.message());
    }
    ModuleSearchOptions opts = base_opts(dir / "workspace");
    opts.packages = {PackageRoot{.name = "acme",
                                 .version = "1.0.0",
                                 .dir = pkgdir}};
    // Lexically inside, really outside: the canonical check fails closed.
    expect_fail({"pkg", "acme", "evil", "mod"}, opts,
                "invalid package import", "symlink escape");
}

void check_package_dir_removed()
{
    const fs::path dir = make_temp_dir("pkg_gone");
    const fs::path pkgdir = dir / "pkg-acme";
    write_file(pkgdir / "mod.curlee", "fn f() -> Int { return 1; }\n");
    ModuleSearchOptions opts = base_opts(dir / "workspace");
    opts.packages = {PackageRoot{.name = "acme",
                                 .version = "1.0.0",
                                 .dir = pkgdir}};
    std::error_code ec;
    fs::remove_all(pkgdir, ec);
    expect_fail({"pkg", "acme", "mod"}, opts, "import not found",
                "removed package dir");
}

void check_entry_dir_variants()
{
    const fs::path dir = make_temp_dir("entry_variants");
    const fs::path importing = dir / "workspace";
    write_file(importing / "here.curlee", "fn f() -> Int { return 1; }\n");
    // Default-constructed options: entry_dir empty, stdlib allowed but no
    // roots, debug trace off; the module resolves via importing_file_dir.
    {
        ModuleSearchOptions opts;
        opts.importing_file_dir = importing;
        expect_ok({"here"}, opts, "default options resolve");
    }
    // Entry dir equal to the importing dir adds no second root.
    {
        ModuleSearchOptions opts = base_opts(importing);
        opts.entry_dir = importing;
        expect_ok({"here"}, opts, "same entry dir resolves");
    }
    // Not found with the trace off takes the quiet diagnostic path.
    {
        ModuleSearchOptions opts = base_opts(importing);
        opts.entry_dir = dir / "entry";
        expect_fail({"missing"}, opts, "import not found: 'missing'",
                    "quiet not-found");
        const auto got = curlee::resolver::resolve_module_path({"missing"},
                                                               opts);
        if (got || got.error().notes.empty())
        {
            fail("quiet not-found must still carry the expected-path note");
        }
    }
}

void check_long_import_name()
{
    const fs::path dir = make_temp_dir("long_name");
    ModuleSearchOptions opts = base_opts(dir);
    const std::string huge(300, 'm');
    // A heap-allocated import name flows through the not-found diagnostic.
    const std::vector<std::string_view> path = {huge};
    const auto got = curlee::resolver::resolve_module_path(path, opts);
    if (got)
    {
        fail("expected long-name lookup to fail");
    }
    if (got.error().message.find(huge) == std::string::npos)
    {
        fail("long import name must appear in the diagnostic");
    }
}

} // namespace

int main()
{
    check_package_success_and_nested();
    check_package_failures();
    check_package_symlink_escape();
    check_package_dir_removed();
    check_entry_dir_variants();
    check_long_import_name();
    std::cout << "module_loader_cov3_tests: all passed\n";
    return 0;
}
