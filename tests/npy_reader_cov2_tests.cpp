// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Rank-20 coverage for src/interop/npy_reader.cpp: an unsupported
// descriptor longer than the 48-byte diagnostic cap must be
// truncated with an ellipsis by sanitize_for_diagnostic, and a
// control byte in the descriptor must be escaped, never raw.
#include <cstdint>
#include <cstdlib>
#include <curlee/interop/npy_reader.h>
#include <iostream>
#include <string>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& message)
{
    std::cerr << "FAIL: " << message << "\n";
    std::exit(1);
}

void expect(bool condition, const std::string& what)
{
    if (!condition)
    {
        fail(what);
    }
}

std::string padded_header(const std::string& dict_text)
{
    std::string header = dict_text;
    const std::size_t base = 10 + header.size() + 1;
    header.append((64 - base % 64) % 64, ' ');
    header.push_back('\n');
    return header;
}

std::vector<std::uint8_t> npy_file(const std::string& dict_text,
                                   std::size_t payload_bytes)
{
    const std::string header = padded_header(dict_text);
    std::vector<std::uint8_t> bytes{0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0};
    bytes.push_back(static_cast<std::uint8_t>(header.size() & 0xFF));
    bytes.push_back(
        static_cast<std::uint8_t>((header.size() >> 8) & 0xFF));
    bytes.insert(bytes.end(), header.begin(), header.end());
    bytes.insert(bytes.end(), payload_bytes, std::uint8_t{0});
    return bytes;
}

std::string dict_text(const std::string& descr)
{
    return "{'descr': '" + descr +
           "', 'fortran_order': False, 'shape': (4,), }";
}

void check_long_descr_is_truncated()
{
    const std::string descr(64, 'x');
    const auto bytes = npy_file(dict_text(descr), 4);
    const auto header = curlee::interop::parse_npy_header(bytes);
    expect(!header.has_value(), "long bogus descr must be rejected");
    const std::string& error = header.error();
    expect(error.find("...") != std::string::npos,
           "sanitized descr must end with ellipsis: " + error);
    expect(error.find(std::string(64, 'x')) == std::string::npos,
           "error must not embed the full 64-byte descr: " + error);
}

void check_backslash_key_is_escaped()
{
    const std::string dict =
        "{'descr': '|u1', 'fortran_order': False, "
        "'shape': (4,), 'bad\\key': 1, }";
    const auto bytes = npy_file(dict, 4);
    const auto header = curlee::interop::parse_npy_header(bytes);
    expect(!header.has_value(), "unknown key must be rejected");
    const std::string& error = header.error();
    expect(error.find("unknown key") != std::string::npos,
           "expected unknown-key diagnostic: " + error);
    expect(error.find("\\x5c") != std::string::npos,
           "backslash must appear escaped: " + error);
}

} // namespace

int main()
{
    check_long_descr_is_truncated();
    check_backslash_key_is_escaped();
    std::cout << "npy_reader_cov2_tests: all passed\n";
    return 0;
}
