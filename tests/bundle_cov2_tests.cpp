// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Coverage for bundle manifest-hash verification: a bundle whose
// manifest_hash line is tampered with must be rejected with a
// manifest hash mismatch diagnostic.
#include <curlee/bundle/bundle.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static std::filesystem::path temp_path(const std::string& name)
{
    return std::filesystem::temp_directory_path() / name;
}

static void expect_read_error(const std::filesystem::path& path,
                              const std::string& expected)
{
    using namespace curlee::bundle;

    const auto read_res = read_bundle(path.string());
    if (auto err = std::get_if<BundleError>(&read_res))
    {
        if (err->message != expected)
        {
            fail("expected error: '" + expected + "' but got: '" +
                 err->message + "'");
        }
        return;
    }

    fail("expected read_bundle to fail: " + path.string());
}

static void check_manifest_hash_mismatch()
{
    using namespace curlee::bundle;

    {
        const auto path =
            temp_path("curlee_bundle_manifest_hash.bundle");
        std::filesystem::remove(path);

        Bundle bundle;
        bundle.manifest.format_version = kBundleFormatVersion;
        bundle.bytecode = {0x01};
        const auto write_err = write_bundle(path.string(), bundle);
        if (!write_err.message.empty())
        {
            fail("expected bundle to write successfully");
        }

        std::ifstream in(path);
        std::string contents;
        std::string line;
        bool first = true;
        while (std::getline(in, line))
        {
            if (line.rfind("manifest_hash=", 0) == 0)
            {
                line = "manifest_hash=0000000000000000";
            }
            if (!first)
            {
                contents += "\n";
            }
            first = false;
            contents += line;
        }
        in.close();
        contents += "\n";
        std::ofstream out(path, std::ios::binary);
        out << contents;
        out.close();

        expect_read_error(path, "manifest hash mismatch");
        std::filesystem::remove(path);
    }
}

int main()
{
    check_manifest_hash_mismatch();
    std::cout << "OK\n";
    return 0;
}
