// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 3 for src/interop/npy_reader.cpp: the DictParser
// fine-grained error arms (non-`{` start, empty dict, non-quoted key,
// missing colon, non-quoted `descr`, non-word / bad-word / `True`
// `fortran_order`, non-tuple / empty-dimension / space-separated /
// unterminated `shape`, trailing text), header-text edges (tab/CR
// control bytes, version 2.0), 64-bit count/size overflow, every
// accepted descriptor through the full parse, and hostile
// read_npy_elements headers (zero itemsize, offset past end).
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

void expect_reject(const std::string& dict, std::size_t payload,
                   const std::string& needle, const std::string& what)
{
    const auto bytes = npy_file(dict, payload);
    const auto header = curlee::interop::parse_npy_header(bytes);
    if (header.has_value())
    {
        fail("expected rejection for " + what);
    }
    if (header.error().find(needle) == std::string::npos)
    {
        fail("wrong diagnostic for " + what + ": '" + header.error() +
             "' (want '" + needle + "')");
    }
}

void check_dict_shape_edges()
{
    // Happy path stays accepted (guards the sad-path helper).
    const auto good =
        npy_file("{'descr': '|u1', 'fortran_order': False, "
                 "'shape': (4,), }",
                 4);
    expect(curlee::interop::parse_npy_header(good).has_value(),
           "canonical dict parses");
    expect_reject("[('descr', '|u1')]", 0, "expected '{'",
                  "non-brace header start");
    expect_reject("{}", 0, "missing 'descr'", "empty dict");
    expect_reject("{'descr': '|u1', 'fortran_order': False, "
                  "'shape': (4,), } TRAILING",
                  4, "trailing text", "trailing text after dict");
    expect_reject("{descr: '|u1', 'fortran_order': False, "
                  "'shape': (4,), }",
                  4, "bad key", "non-quoted key");
    expect_reject("{'descr' '|u1', 'fortran_order': False, "
                  "'shape': (4,), }",
                  4, "expected ':'", "missing colon");
    expect_reject("{'descr': '|u1' 'fortran_order': False, "
                  "'shape': (4,), }",
                  4, "expected ',' or '}'", "missing comma");
    expect_reject("{'descr': 4, 'fortran_order': False, 'shape': (4,), }",
                  4, "bad 'descr' value", "non-quoted descr");
    expect_reject("{'fortran_order': False, 'shape': (4,), }", 4,
                  "missing 'descr'", "missing descr");
    expect_reject("{'descr': '|u1', 'shape': (4,), }", 4,
                  "missing 'fortran_order'", "missing fortran_order");
    expect_reject("{'descr': '|u1', 'fortran_order': False, }", 0,
                  "missing 'shape'", "missing shape");
}

void check_fortran_edges()
{
    expect_reject("{'descr': '|u1', 'fortran_order': True, "
                  "'shape': (4,), }",
                  4, "fortran_order must be false", "fortran True");
    expect_reject("{'descr': '|u1', 'fortran_order': 4, 'shape': (4,), }",
                  4, "bad 'fortran_order' value", "fortran non-word");
    expect_reject("{'descr': '|u1', 'fortran_order': yes, "
                  "'shape': (4,), }",
                  4, "bad 'fortran_order' value", "fortran bad word");
    expect_reject("{'descr': '|u1', 'fortran_order': Fals3, "
                  "'shape': (4,), }",
                  4, "bad 'fortran_order' value", "fortran word w/ digit");
}

void check_shape_edges()
{
    expect_reject("{'descr': '|u1', 'fortran_order': False, 'shape': 4, }",
                  0, "bad 'shape' value", "non-tuple shape");
    expect_reject("{'descr': '|u1', 'fortran_order': False, "
                  "'shape': (,), }",
                  0, "bad 'shape' dimension", "empty dimension");
    expect_reject("{'descr': '|u1', 'fortran_order': False, "
                  "'shape': (x,), }",
                  0, "bad 'shape' dimension", "non-digit dimension");
    expect_reject("{'descr': '|u1', 'fortran_order': False, "
                  "'shape': (4 5), }",
                  0, "bad 'shape' value", "space-separated dims");
    expect_reject("{'descr': '|u1', 'fortran_order': False, "
                  "'shape': (4, 5",
                  0, "bad 'shape' value", "unterminated shape");
    // Padding spaces inside the tuple parse (other control bytes are
    // rejected by the header-text check before the dict parser runs).
    const auto spaced =
        npy_file("{'descr': '|u1', 'fortran_order': False, "
                 "'shape': (  4 , 2  ) , }",
                 8);
    const auto header = curlee::interop::parse_npy_header(spaced);
    expect(header.has_value(), "whitespacey shape parses");
    expect(header->element_count == 8, "whitespacey shape count");
    // A letter right after digits is neither a separator nor a closer.
    expect_reject("{'descr': '|u1', 'fortran_order': False, "
                  "'shape': (4x,), }",
                  0, "bad 'shape' value", "digit run with letter suffix");
    // A header that ends right after '(' (modulo the mandatory trailing
    // newline) hits end-of-text while skipping to the first dimension.
    {
        std::string text =
            "{'descr': '|u1', 'fortran_order': False, 'shape': (";
        const std::size_t base = 10 + text.size() + 1;
        text.append((64 - base % 64) % 64, ' ');
        text.push_back('\n');
        std::vector<std::uint8_t> bytes{0x93, 'N', 'U', 'M', 'P', 'Y',
                                        1,    0};
        bytes.push_back(static_cast<std::uint8_t>(text.size() & 0xFF));
        bytes.push_back(
            static_cast<std::uint8_t>((text.size() >> 8) & 0xFF));
        bytes.insert(bytes.end(), text.begin(), text.end());
        const auto parsed = curlee::interop::parse_npy_header(bytes);
        expect(!parsed.has_value(), "truncated shape is rejected");
        expect(parsed.error().find("bad 'shape' dimension") !=
                   std::string::npos,
               "truncated shape diagnostic");
    }
}

void check_header_text_edges()
{
    // Tab is a control byte in the header: rejected, not tolerated.
    {
        std::string dict =
            "{'descr': '|u1', 'fortran_order': False, 'shape': (1,),\t}";
        const auto bytes = npy_file(dict, 1);
        const auto header = curlee::interop::parse_npy_header(bytes);
        expect(!header.has_value(), "tab in header is rejected");
        expect(header.error().find("control character") != std::string::npos,
               "tab diagnostic");
    }
    // CRLF termination: the CR is a control byte.
    {
        std::string raw =
            "{'descr': '|u1', 'fortran_order': False, 'shape': (1,), }";
        std::string header = raw;
        const std::size_t base = 10 + header.size() + 2;
        header.append((64 - base % 64) % 64, ' ');
        header.push_back('\r');
        header.push_back('\n');
        std::vector<std::uint8_t> bytes{0x93, 'N', 'U', 'M', 'P', 'Y',
                                        1,    0};
        bytes.push_back(static_cast<std::uint8_t>(header.size() & 0xFF));
        bytes.push_back(
            static_cast<std::uint8_t>((header.size() >> 8) & 0xFF));
        bytes.insert(bytes.end(), header.begin(), header.end());
        bytes.push_back(0);
        const auto parsed = curlee::interop::parse_npy_header(bytes);
        expect(!parsed.has_value(), "CRLF header is rejected");
        expect(parsed.error().find("control character") != std::string::npos,
               "CRLF diagnostic");
    }
    // Version 2.0 is rejected before the length field is trusted.
    {
        auto bytes = npy_file("{'descr': '|u1', 'fortran_order': False, "
                              "'shape': (1,), }",
                              1);
        bytes[6] = 2;
        const auto parsed = curlee::interop::parse_npy_header(bytes);
        expect(!parsed.has_value(), "v2.0 is rejected");
        expect(parsed.error().find("unsupported .npy version 2.0") !=
                   std::string::npos,
               "v2 diagnostic");
    }
    // Later-byte magic mismatch (first byte is covered elsewhere).
    {
        auto bytes = npy_file("{'descr': '|u1', 'fortran_order': False, "
                              "'shape': (1,), }",
                              1);
        bytes[3] = 'X';
        expect(!curlee::interop::parse_npy_header(bytes).has_value(),
               "late magic mismatch is rejected");
    }
}

void check_overflow_edges()
{
    // Element-count overflow: prod overflows 64 bits.
    expect_reject("{'descr': '|u1', 'fortran_order': False, "
                  "'shape': (18446744073709551615, 2), }",
                  0, "overflows 64 bits", "element count overflow");
    // Payload-size overflow: count fits, count * itemsize does not.
    expect_reject("{'descr': '<u8', 'fortran_order': False, "
                  "'shape': (18446744073709551615,), }",
                  0, "overflows 64 bits", "payload size overflow");
}

void check_all_descriptors_parse()
{
    const std::vector<std::pair<std::string, std::size_t>> cases = {
        {"|u1", 4},
        {"<u2", 8},
        {"<u4", 16},
        {"<u8", 32},
        {"<i8", 32},
    };
    for (const auto& [descr, payload] : cases)
    {
        const std::string dict = "{'descr': '" + descr +
                                 "', 'fortran_order': False, 'shape': (4,), }";
        const auto bytes = npy_file(dict, payload);
        const auto header = curlee::interop::parse_npy_header(bytes);
        expect(header.has_value(), "descr parses: " + descr);
        expect(header->descr == descr, "descr round-trips: " + descr);
        expect(curlee::interop::is_accepted_npy_descr(descr),
               "descr accepted: " + descr);
    }
    expect(!curlee::interop::is_accepted_npy_descr("|u2"),
           "wrong-endian u2 rejected");
    expect(!curlee::interop::is_accepted_npy_descr("=u1"),
           "native-endian u1 rejected");
    expect(!curlee::interop::is_accepted_npy_descr(""),
           "empty descr rejected");
}

void check_hostile_element_headers()
{
    // Zero itemsize: defense-in-depth rejects without reading.
    {
        curlee::interop::NpyHeader hostile;
        hostile.kind = curlee::interop::NpyKind::U8;
        hostile.itemsize = 0;
        hostile.payload_offset = 10;
        hostile.element_count = 4;
        hostile.payload_bytes = 0;
        const std::vector<std::uint8_t> bytes(14, 0);
        expect(!curlee::interop::read_npy_elements(bytes, hostile)
                    .has_value(),
               "zero itemsize is rejected");
    }
    // Offset past the end: rejected without wrapping.
    {
        curlee::interop::NpyHeader hostile;
        hostile.kind = curlee::interop::NpyKind::U8;
        hostile.itemsize = 1;
        hostile.payload_offset = 100;
        hostile.element_count = 4;
        hostile.payload_bytes = 4;
        const std::vector<std::uint8_t> bytes(14, 0);
        expect(!curlee::interop::read_npy_elements(bytes, hostile)
                    .has_value(),
               "past-end offset is rejected");
    }
}

} // namespace

int main()
{
    check_dict_shape_edges();
    check_fortran_edges();
    check_shape_edges();
    check_header_text_edges();
    check_overflow_edges();
    check_all_descriptors_parse();
    check_hostile_element_headers();
    std::cout << "npy_reader_cov3_tests: all passed\n";
    return 0;
}
