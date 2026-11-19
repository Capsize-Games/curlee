// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Unit tests for the local bundle registry (issue #251): naming,
// layout, publish/install round-trips and failure modes.
#include <curlee/bundle/bundle.h>
#include <curlee/bundle/registry.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>
#include <variant>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static std::filesystem::path temp_path(const std::string& name)
{
    return std::filesystem::temp_directory_path() / name;
}

static void write_text_file(const std::filesystem::path& path,
                            const std::string& content)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
    out.close();
}

static std::string slurp(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

static std::filesystem::path make_bundle_file(const std::string& name,
                                              std::uint8_t fill)
{
    using namespace curlee::bundle;
    const auto path = temp_path(name);
    std::filesystem::remove(path);
    Bundle bundle;
    bundle.manifest.capabilities = {"io.stdout"};
    bundle.bytecode = {fill, 0x02};
    const auto err = write_bundle(path.string(), bundle);
    if (!err.message.empty())
    {
        fail("setup: expected bundle write to succeed");
    }
    return path;
}

static void expect_ok(const curlee::bundle::RegistryError& err,
                      const std::string& what)
{
    if (!err.message.empty())
    {
        fail("expected " + what + " to succeed: " + err.message);
    }
}

static void expect_err(const curlee::bundle::RegistryError& err,
                       const std::string& fragment,
                       const std::string& what)
{
    if (err.message.find(fragment) == std::string::npos)
    {
        fail("expected " + what + " to mention '" + fragment +
             "' but got: '" + err.message + "'");
    }
}

static void check_name_table()
{
    using namespace curlee::bundle;
    for (const std::string& good :
         {"a", "demo.hello", "x-1_y.z2", "A"})
    {
        if (!valid_bundle_name(good))
        {
            fail("expected valid bundle name: " + good);
        }
    }
    const std::string too_long_name(65, 'a');
    for (const std::string bad :
         {std::string(""), std::string("-lead"), std::string(".dot"),
          std::string(".."), std::string("../evil"), std::string("a/b"),
          std::string("a b"), std::string("under_score_ok_but_space bad"),
          too_long_name})
    {
        if (valid_bundle_name(bad))
        {
            fail("expected invalid bundle name: " + bad);
        }
    }
}

static void check_version_table()
{
    using namespace curlee::bundle;
    for (const std::string& good : {"1.0.0", "10.20.30"})
    {
        if (!valid_bundle_version(good))
        {
            fail("expected valid bundle version: " + good);
        }
    }
    const std::string too_long_version(33, '1');
    for (const std::string bad :
         {std::string(""), std::string("abc"), std::string("1.0"),
          std::string("1.0.0.0"), std::string("1.0."), std::string(".1.0"),
          std::string("1..0"), std::string("1.0.x"), std::string("1.x.0"),
          std::string("x.0.0"), too_long_version})
    {
        if (valid_bundle_version(bad))
        {
            fail("expected invalid bundle version: " + bad);
        }
    }
}

static void check_layout()
{
    using namespace curlee::bundle;
    const auto got = registry_bundle_path("reg", "demo", "1.0.0");
    const auto want = std::filesystem::path("reg") / "demo" /
        "1.0.0.bundle";
    if (got != want)
    {
        fail("unexpected registry layout: " + got.string());
    }
}

static void check_roundtrip()
{
    using namespace curlee::bundle;
    const auto dir = temp_path("curlee_registry_e2e");
    std::filesystem::remove_all(dir);
    const std::string reg = (dir / "registry").string();
    const auto src = make_bundle_file("curlee_registry_src.bundle",
                                      0x01);

    expect_ok(publish_bundle(reg, "demo.hello", "1.0.0",
                             src.string(), false),
              "publish");
    const auto stored =
        registry_bundle_path(reg, "demo.hello", "1.0.0");
    if (!std::filesystem::exists(stored))
    {
        fail("expected stored bundle to exist");
    }
    if (slurp(src) != slurp(stored))
    {
        fail("expected stored bytes to match source");
    }

    const std::string out = (dir / "out" / "got.bundle").string();
    expect_ok(install_bundle(reg, "demo.hello", "1.0.0", out),
              "install");
    if (slurp(src) != slurp(out))
    {
        fail("expected installed bytes to match source");
    }
    const auto loaded = read_bundle(out);
    if (std::get_if<BundleError>(&loaded) != nullptr)
    {
        fail("expected installed bundle to read");
    }

    expect_err(publish_bundle(reg, "demo.hello", "1.0.0",
                              src.string(), false),
               "already published", "duplicate publish");
    const auto src2 = make_bundle_file("curlee_registry_src2.bundle",
                                       0x09);
    expect_ok(publish_bundle(reg, "demo.hello", "1.0.0",
                             src2.string(), true),
              "forced publish");
    if (slurp(src2) != slurp(stored))
    {
        fail("expected forced publish to replace entry");
    }
    std::filesystem::remove_all(dir);
}

static void check_rejections()
{
    using namespace curlee::bundle;
    const auto dir = temp_path("curlee_registry_reject");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string reg = (dir / "registry").string();
    const auto src = make_bundle_file("curlee_registry_ok.bundle",
                                      0x01);
    const auto garbage = dir / "garbage.bundle";
    write_text_file(garbage, "NOT A BUNDLE\n");

    expect_err(publish_bundle(reg, "../evil", "1.0.0",
                              src.string(), false),
               "invalid bundle name", "traversal publish");
    expect_err(publish_bundle(reg, "demo", "1.0", src.string(),
                              false),
               "invalid bundle version", "bad version publish");
    expect_err(publish_bundle(reg, "demo", "1.0.0",
                              (dir / "absent.bundle").string(),
                              false),
               "failed to open bundle", "missing source publish");
    expect_err(publish_bundle(reg, "demo", "1.0.0", garbage.string(),
                              false),
               "source bundle invalid", "corrupt source publish");
    expect_err(install_bundle(reg, "demo", "1.0", "x.bundle"),
               "invalid bundle version", "bad version install");
    expect_err(install_bundle(reg, "ghost", "9.9.9",
                              (dir / "x.bundle").string()),
               "not found in registry", "missing entry install");

    const auto rot = registry_bundle_path(reg, "rot", "1.0.0");
    std::filesystem::create_directories(rot.parent_path());
    write_text_file(rot, "CURLEE_BUNDLE\n");
    expect_err(install_bundle(reg, "rot", "1.0.0",
                              (dir / "x.bundle").string()),
               "registry bundle invalid", "corrupt entry install");
    std::filesystem::remove_all(dir);
}

static void check_filesystem_failures()
{
    using namespace curlee::bundle;
    const auto dir = temp_path("curlee_registry_fsfail");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto src = make_bundle_file("curlee_registry_fs_src.bundle",
                                      0x01);

    const auto blocker = dir / "blocker";
    write_text_file(blocker, "not a dir");
    expect_err(publish_bundle(blocker.string(), "n", "1.0.0",
                              src.string(), false),
               "failed to create registry directory",
               "blocked registry publish");

    const std::string reg = (dir / "registry").string();
    expect_ok(publish_bundle(reg, "n", "1.0.0", src.string(),
                             false),
              "setup publish");
    const auto dest_dir = dir / "destdir";
    std::filesystem::create_directory(dest_dir);
    expect_err(install_bundle(reg, "n", "1.0.0",
                              dest_dir.string()),
               "failed to install bundle", "directory dest");
    const std::string under_file =
        (blocker / "out.bundle").string();
    expect_err(install_bundle(reg, "n", "1.0.0", under_file),
               "failed to create output directory",
               "blocked output install");

    const auto old_cwd = std::filesystem::current_path();
    std::error_code ec;
    std::filesystem::current_path(dir, ec);
    if (ec)
    {
        fail("setup: expected chdir to succeed");
    }
    expect_ok(install_bundle(reg, "n", "1.0.0", "bare.bundle"),
              "bare filename install");
    if (!std::filesystem::exists(dir / "bare.bundle"))
    {
        fail("expected bare install to land in cwd");
    }
    std::filesystem::current_path(old_cwd, ec);
    std::filesystem::remove_all(dir);
}

int main()
{
    check_name_table();
    check_version_table();
    check_layout();
    check_roundtrip();
    check_rejections();
    check_filesystem_failures();
    std::cout << "OK\n";
    return 0;
}
