// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 3 for src/bundle/bundle.cpp: the `/` base64 alphabet
// arm, the empty `format_version` diagnostic, multi-colon import pins,
// and whitespace-tolerant base64 with real payload bytes.
#include <curlee/bundle/bundle.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

std::filesystem::path temp_path(const std::string& name)
{
    return std::filesystem::temp_directory_path() / name;
}

void write_text_file(const std::filesystem::path& path,
                     const std::string& content)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
    out.close();
    if (!out)
    {
        fail("failed to write: " + path.string());
    }
}

void expect_read_error(const std::filesystem::path& path,
                       const std::string& expected, const char* what)
{
    using namespace curlee::bundle;
    const auto read_res = read_bundle(path.string());
    const auto* err = std::get_if<BundleError>(&read_res);
    if (err == nullptr)
    {
        fail(std::string("expected read failure for ") + what);
    }
    if (err->message != expected)
    {
        fail(std::string("wrong error for ") + what + ": '" + err->message +
             "' (want '" + expected + "')");
    }
}

void expect_read_ok(const std::filesystem::path& path, const char* what)
{
    using namespace curlee::bundle;
    const auto read_res = read_bundle(path.string());
    if (const auto* err = std::get_if<BundleError>(&read_res))
    {
        fail(std::string("unexpected read error for ") + what + ": " +
             err->message);
    }
}

void check_slash_alphabet_decodes()
{
    using namespace curlee::bundle;
    // `////` exercises decode_base64_char('/') and decodes to three 0xFF
    // bytes; pinning the matching hash proves the bytes, not an error.
    const std::vector<std::uint8_t> ffs{0xFF, 0xFF, 0xFF};
    const auto path = temp_path("curlee_bundle_cov3_slash.bundle");
    std::filesystem::remove(path);
    write_text_file(path,
                    std::string("CURLEE_BUNDLE\n") + "format_version=" +
                        std::to_string(kBundleFormatVersion) + "\n" +
                        "bytecode_hash=" + hash_bytes(ffs) + "\n" +
                        "bytecode=////\n");
    {
        const auto read_res = read_bundle(path.string());
        const auto* bundle = std::get_if<Bundle>(&read_res);
        if (bundle == nullptr)
        {
            fail("slash-alphabet bundle should read");
        }
        if (bundle->bytecode != ffs)
        {
            fail("slash-alphabet bundle decoded wrong bytes");
        }
    }
    std::filesystem::remove(path);
}

void check_empty_format_version()
{
    const auto path = temp_path("curlee_bundle_cov3_empty_version.bundle");
    std::filesystem::remove(path);
    write_text_file(path,
                    std::string("CURLEE_BUNDLE\n") + "format_version=\n" +
                        "bytecode_hash=deadbeef\n" + "bytecode=AQ==\n");
    expect_read_error(path, "invalid bundle format version",
                      "empty format_version");
    std::filesystem::remove(path);
}

void check_multi_colon_pin_ok()
{
    using namespace curlee::bundle;
    // A hash containing ':' splits on the FIRST colon only.
    const std::vector<std::uint8_t> one{0x01};
    const auto path = temp_path("curlee_bundle_cov3_multicolon.bundle");
    std::filesystem::remove(path);
    write_text_file(path,
                    std::string("CURLEE_BUNDLE\n") + "format_version=" +
                        std::to_string(kBundleFormatVersion) + "\n" +
                        "bytecode_hash=" + hash_bytes(one) + "\n" +
                        "imports=a:b:c\n" + "bytecode=AQ==\n");
    {
        const auto read_res = read_bundle(path.string());
        const auto* bundle = std::get_if<Bundle>(&read_res);
        if (bundle == nullptr)
        {
            fail("multi-colon pin should read");
        }
        if (bundle->manifest.imports.size() != 1 ||
            bundle->manifest.imports[0].path != "a" ||
            bundle->manifest.imports[0].hash != "b:c")
        {
            fail("multi-colon pin split on the wrong colon");
        }
    }
    std::filesystem::remove(path);
}

void check_whitespace_inside_payload()
{
    using namespace curlee::bundle;
    // Spaces/newlines inside the base64 quantum are skipped, not decoded.
    const std::vector<std::uint8_t> three{0x01, 0x02, 0x03};
    const auto path = temp_path("curlee_bundle_cov3_ws_payload.bundle");
    std::filesystem::remove(path);
    write_text_file(path,
                    std::string("CURLEE_BUNDLE\n") + "format_version=" +
                        std::to_string(kBundleFormatVersion) + "\n" +
                        "bytecode_hash=" + hash_bytes(three) + "\n" +
                        "bytecode=AQ ID\nBA==\n");
    {
        const auto read_res = read_bundle(path.string());
        const auto* bundle = std::get_if<Bundle>(&read_res);
        if (bundle == nullptr)
        {
            fail("whitespace base64 should read");
        }
        if (bundle->bytecode != three)
        {
            fail("whitespace base64 decoded wrong bytes");
        }
    }
    std::filesystem::remove(path);
}

void check_single_equals_padding()
{
    using namespace curlee::bundle;
    // Two-byte tail (`==` would be two pads; one pad encodes two bytes).
    const std::vector<std::uint8_t> two{0x01, 0x02};
    const auto path = temp_path("curlee_bundle_cov3_onepad.bundle");
    std::filesystem::remove(path);
    write_text_file(path,
                    std::string("CURLEE_BUNDLE\n") + "format_version=" +
                        std::to_string(kBundleFormatVersion) + "\n" +
                        "bytecode_hash=" + hash_bytes(two) + "\n" +
                        "bytecode=AQI=\n");
    expect_read_ok(path, "single-pad base64");
    std::filesystem::remove(path);
}

} // namespace

int main()
{
    check_slash_alphabet_decodes();
    check_empty_format_version();
    check_multi_colon_pin_ok();
    check_whitespace_inside_payload();
    check_single_equals_padding();
    std::cout << "bundle_cov3_tests: all passed\n";
    return 0;
}
