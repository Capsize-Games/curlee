// SPDX-License-Identifier: Apache-2.0
//
// Unit tests for the strict `.npy` reader (issue #311 / #306 track 1, phase I-A).
//
// The most important case here is the exhaustive prefix-truncation sweep: EVERY
// prefix of a valid blob must fail cleanly. An ingested blob is untrusted input
// (the same category as a bundle), so there is no partial ingest on any input.
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <curlee/interop/npy_reader.h>
#include <iostream>
#include <string>
#include <vector>

namespace
{

using curlee::interop::NpyHeader;
using curlee::interop::NpyKind;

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

// The `.npy` v1.0 header block: dict text, space padding to a 64-byte-aligned
// total, trailing newline (exactly what scripts/make_npy_fixture.py and
// numpy.save emit).
std::string padded_header(const std::string& dict_text)
{
    std::string header = dict_text;
    const std::size_t base = 10 + header.size() + 1;
    header.append((64 - base % 64) % 64, ' ');
    header.push_back('\n');
    return header;
}

std::vector<std::uint8_t> npy_file(const std::string& dict_text,
                                   const std::vector<std::uint8_t>& payload)
{
    const std::string header = padded_header(dict_text);
    std::vector<std::uint8_t> bytes{0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0};
    bytes.push_back(static_cast<std::uint8_t>(header.size() & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((header.size() >> 8) & 0xFF));
    bytes.insert(bytes.end(), header.begin(), header.end());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}

std::string dict_text(const std::string& descr, const std::string& shape,
                      const std::string& fortran = "False")
{
    return "{'descr': '" + descr + "', 'fortran_order': " + fortran + ", 'shape': " + shape + ", }";
}

std::vector<std::uint8_t> bytes_of(const std::vector<std::uint64_t>& values, std::size_t itemsize)
{
    std::vector<std::uint8_t> out;
    out.reserve(values.size() * itemsize);
    for (const std::uint64_t value : values)
    {
        for (std::size_t b = 0; b < itemsize; ++b)
        {
            out.push_back(static_cast<std::uint8_t>((value >> (8 * b)) & 0xFF));
        }
    }
    return out;
}

const std::vector<std::uint8_t>& valid_blob()
{
    static const std::vector<std::uint8_t> blob =
        npy_file(dict_text("|u1", "(16,)"),
                 bytes_of({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, 1));
    return blob;
}

void test_accepts_integer_kinds()
{
    struct Case
    {
        const char* descr;
        const char* shape;
        std::uint64_t itemsize;
        NpyKind kind;
        std::vector<std::uint64_t> values;
    };
    const std::vector<Case> cases{
        {"|u1", "(4,)", 1, NpyKind::U8, {1, 2, 3, 255}},
        {"<u2", "(4,)", 2, NpyKind::U16, {1, 2, 3, 65535}},
        {"<u4", "(4,)", 4, NpyKind::U32, {1, 2, 3, 4294967295ULL}},
        {"<u8", "(4,)", 8, NpyKind::U64, {1, 2, 3, 4294967295ULL}},
        {"<i8", "(4,)", 8, NpyKind::I64, {1, 2, 3, 0xFFFFFFFFFFFFFFFFULL}},
    };

    for (const auto& test_case : cases)
    {
        const auto bytes =
            npy_file(dict_text(test_case.descr, test_case.shape),
                     bytes_of(test_case.values, static_cast<std::size_t>(test_case.itemsize)));
        const auto header = curlee::interop::parse_npy_header(bytes);
        expect(header.has_value(), std::string("expected ") + test_case.descr + " to parse");
        expect(header->kind == test_case.kind, "kind mismatch");
        expect(header->itemsize == test_case.itemsize, "itemsize mismatch");
        expect(header->rank == 1U, "expected rank 1");
        expect(header->element_count == test_case.values.size(), "element count mismatch");
        expect(header->rows == 1U, "rank 1 has rows == 1");
        expect(header->cols == test_case.values.size(), "rank 1 cols == element count");
        expect(!curlee::interop::verify_npy_payload_size(bytes, *header).has_value(),
               "exact payload must verify");

        const auto elements =
            curlee::interop::read_npy_elements(bytes, *header);
        expect(elements.has_value(), "expected decode to succeed");
        expect(*elements == test_case.values, "decoded values mismatch");
    }
}

void test_rank2_is_row_major()
{
    std::vector<std::uint64_t> values;
    for (std::uint64_t i = 0; i < 16; ++i)
    {
        values.push_back(i);
    }
    const auto bytes = npy_file(dict_text("|u1", "(2, 8)"), bytes_of(values, 1));
    const auto header = curlee::interop::parse_npy_header(bytes);
    expect(header.has_value(), "rank 2 must parse");
    expect(header->rank == 2U, "expected rank 2");
    expect(header->rows == 2U && header->cols == 8U, "expected 2x8");
    expect(header->element_count == 16U, "2 x 8 == 16");
    const auto elements = curlee::interop::read_npy_elements(bytes, *header);
    expect(elements.has_value() && *elements == values, "row-major flattening order");
}

void test_rejections()
{
    struct Case
    {
        std::string dict;
        std::size_t payload_bytes;
        std::string expected;
    };
    const std::vector<Case> cases{
        // Big-endian and non-integer descriptors are unsupported.
        {dict_text(">u2", "(4,)"), 8, "unsupported descriptor '>u2'"},
        {dict_text("<i4", "(4,)"), 16, "unsupported descriptor '<i4'"},
        {dict_text(">f8", "(4,)"), 32, "unsupported descriptor '>f8'"},
        {dict_text("|i1", "(4,)"), 4, "unsupported descriptor '|i1'"},
        // Column-major is never honoured.
        {dict_text("|u1", "(4,)", "True"), 4, "fortran_order must be false"},
        // Rank 0 and rank > 2 have no `[T; N]` mapping.
        {dict_text("|u1", "()"), 0, "unsupported rank 0 (expected 1 or 2)"},
        {dict_text("|u1", "(2, 2, 2)"), 8, "unsupported rank 3 (expected 1 or 2)"},
        // Structurally malformed headers are hard errors, never guesses.
        {"{'descr': '|u1', 'shape': (4,), }", 4, "missing 'fortran_order'"},
        {"{'fortran_order': False, 'shape': (4,), }", 4, "missing 'descr'"},
        {"{'descr': '|u1', 'fortran_order': False, }", 4, "missing 'shape'"},
        {"{'descr': '|u1', 'fortran_order': False, 'shape': (4,), 'extra': 1, }", 4,
         "unknown key 'extra'"},
        {"{'descr': '|u1', 'fortran_order': Maybe, 'shape': (4,), }", 4,
         "bad 'fortran_order' value"},
        {"{'descr': '|u1', 'fortran_order': False, 'shape': (4, 1.5), }", 4, "bad 'shape' value"},
        {"{'descr': '|u1', 'fortran_order': False, 'shape': (,), }", 4, "bad 'shape' dimension"},
        {"{'descr': '|u1', 'fortran_order': False, 'shape': 4, }", 4, "bad 'shape' value"},
        {"{'descr': '|u1', 'fortran_order': False, 'shape': (4,}", 4, "bad 'shape' dimension"},
        {"{'descr': '|u1', 'fortran_order': False, 'shape': (4,), } junk", 4, "trailing text"},
        {"'descr': '|u1', 'fortran_order': False, 'shape': (4,), }", 4, "expected '{'"},
        {"{'descr': |u1, 'fortran_order': False, 'shape': (4,), }", 4, "bad 'descr' value"},
        // Unquoted keys and missing colons are hard errors.
        {"{descr: '|u1', "
         "'fortran_order': False, 'shape': (4,), }", 4, "bad key"},
        {"{'descr' '|u1', "
         "'fortran_order': False, 'shape': (4,), }", 4, "expected ':'"},
        // A junk separator is neither ',' nor '}'.
        {"{'descr': '|u1', 'fortran_order': False, 'shape': (4,) ; }", 4,
         "expected ',' or '}'"},
        // A 2^64 shape dimension overflows; >20-digit runs cannot be valid.
        {"{'descr': '|u1', 'fortran_order': False, "
         "'shape': (18446744073709551616,), }", 0,
         "bad 'shape' dimension"},
        {"{'descr': '|u1', 'fortran_order': False, "
         "'shape': (12345678901234567890123,), }", 0,
         "bad 'shape' dimension"},
    };

    for (const auto& test_case : cases)
    {
        const auto bytes =
            npy_file(test_case.dict, std::vector<std::uint8_t>(test_case.payload_bytes, 0));
        const auto header = curlee::interop::parse_npy_header(bytes);
        expect(!header.has_value(), "expected a rejection for: " + test_case.dict);
        if (header.error().find(test_case.expected) == std::string::npos)
        {
            fail("expected '" + test_case.expected + "' but got: " + header.error());
        }
    }
}

void test_bad_magic_and_version()
{
    auto bytes = valid_blob();
    bytes[0] = 0x94;
    const auto bad_magic = curlee::interop::parse_npy_header(bytes);
    expect(!bad_magic.has_value(), "bad magic must fail");
    expect(bad_magic.error() == "ingest format: not a .npy file (bad magic)", "bad magic text");

    auto v2 = valid_blob();
    v2[6] = 2;
    const auto bad_version = curlee::interop::parse_npy_header(v2);
    expect(!bad_version.has_value(), "v2 must fail");
    expect(bad_version.error() == "ingest format: unsupported .npy version 2.0", "version text");

    const std::vector<std::uint8_t> tiny{0x93, 'N', 'U'};
    const auto short_file = curlee::interop::parse_npy_header(tiny);
    expect(!short_file.has_value(), "a 3-byte file must fail");
    expect(short_file.error().find("truncated .npy preamble") != std::string::npos,
           "short preamble text");
}

void test_payload_size_rules()
{
    const auto& blob = valid_blob();

    auto trailing = blob;
    trailing.insert(trailing.end(), 128, 0);
    const auto trailing_header = curlee::interop::parse_npy_header(trailing);
    expect(trailing_header.has_value(), "trailing bytes do not affect header parsing");
    const auto trailing_err = curlee::interop::verify_npy_payload_size(trailing, *trailing_header);
    expect(trailing_err.has_value(), "trailing bytes must fail");
    expect(*trailing_err == "ingest: unexpected trailing bytes (128 extra)", "trailing text");

    std::vector<std::uint8_t> truncated(blob.begin(), blob.end() - 8);
    const auto truncated_header = curlee::interop::parse_npy_header(truncated);
    expect(truncated_header.has_value(), "a short payload does not affect header parsing");
    const auto truncated_err =
        curlee::interop::verify_npy_payload_size(truncated, *truncated_header);
    expect(truncated_err.has_value(), "truncation must fail");
    expect(*truncated_err == "ingest: truncated payload (expected 16 bytes, found 8)",
           "truncated text");
    // The decode path refuses independently (defense in depth).
    const auto decoded = curlee::interop::read_npy_elements(truncated, *truncated_header);
    expect(!decoded.has_value(), "decode must refuse a short payload");

    // A header whose declared payload cannot fit the file at all.
    const auto headerless = npy_file(dict_text("<u8", "(4096,)"), {});
    const auto header = curlee::interop::parse_npy_header(headerless);
    expect(header.has_value(), "header-only file parses (ceilings decide before length)");
    expect(header->payload_bytes == 32768U, "4096 x 8 payload bytes");
    expect(!curlee::interop::read_npy_elements(headerless, *header).has_value(),
           "decode must refuse a missing payload");
}

// Every prefix of a valid blob must fail cleanly: no panic, no out-of-bounds
// read, and never a successful partial ingest.
void test_exhaustive_prefix_truncation()
{
    const auto& blob = valid_blob();
    for (std::size_t length = 0; length < blob.size(); ++length)
    {
        const std::vector<std::uint8_t> prefix(blob.begin(), blob.begin() + length);
        const auto header = curlee::interop::parse_npy_header(prefix);
        if (!header.has_value())
        {
            continue; // a clean header-stage rejection
        }

        const auto size_err = curlee::interop::verify_npy_payload_size(prefix, *header);
        expect(size_err.has_value(),
               "prefix of length " + std::to_string(length) + " must report a short payload");

        const auto elements = curlee::interop::read_npy_elements(prefix, *header);
        expect(!elements.has_value() || elements->size() < header->element_count,
               "prefix of length " + std::to_string(length) + " must not ingest fully");
    }
}

void test_header_block_alignment_and_newline()
{
    // A header block that is not 64-byte aligned is malformed.
    std::vector<std::uint8_t> unaligned{0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0};
    const std::string text = dict_text("|u1", "(1,)") + "\n";
    unaligned.push_back(static_cast<std::uint8_t>(text.size() & 0xFF));
    unaligned.push_back(0);
    unaligned.insert(unaligned.end(), text.begin(), text.end());
    const auto unaligned_header = curlee::interop::parse_npy_header(unaligned);
    expect(!unaligned_header.has_value(), "unaligned header must fail");
    expect(unaligned_header.error().find("64-byte aligned") != std::string::npos, "alignment text");

    // ... and a missing trailing newline is malformed too.
    auto padded = padded_header(dict_text("|u1", "(1,)"));
    padded.pop_back();
    std::vector<std::uint8_t> no_newline{0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0};
    no_newline.push_back(static_cast<std::uint8_t>(padded.size() & 0xFF));
    no_newline.push_back(static_cast<std::uint8_t>((padded.size() >> 8) & 0xFF));
    no_newline.insert(no_newline.end(), padded.begin(), padded.end());
    const auto no_newline_header = curlee::interop::parse_npy_header(no_newline);
    expect(!no_newline_header.has_value(), "missing newline must fail");
    expect(no_newline_header.error().find("missing newline") != std::string::npos, "newline text");

    // A header length past the end of the file is a truncation, not a read.
    std::vector<std::uint8_t> lying_len{0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0, 0xFF, 0xFF};
    const auto lying = curlee::interop::parse_npy_header(lying_len);
    expect(!lying.has_value(), "lying header length must fail");
    expect(lying.error().find("truncated .npy header") != std::string::npos,
           "truncated header text");
}

// Issue #311 I-A review: the accepted subset is a space-padded ASCII dict
// terminated by a single `\n`; a control byte (CRLF) is rejected, and a raw
// non-printable descriptor is ESCAPED in the diagnostic, never echoed.
void test_header_strictness_and_descriptor_escaping()
{
    // A CRLF-terminated header is outside the accepted subset.
    {
        std::string header = dict_text("|u1", "(1,)");
        const std::size_t base = 10 + header.size() + 2;
        header.append((64 - base % 64) % 64, ' ');
        header.push_back('\r');
        header.push_back('\n');
        std::vector<std::uint8_t> bytes{0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0};
        bytes.push_back(static_cast<std::uint8_t>(header.size() & 0xFF));
        bytes.push_back(static_cast<std::uint8_t>((header.size() >> 8) & 0xFF));
        bytes.insert(bytes.end(), header.begin(), header.end());
        bytes.push_back(0);
        const auto crlf = curlee::interop::parse_npy_header(bytes);
        expect(!crlf.has_value(), "CRLF-terminated header must be rejected");
        expect(crlf.error().find("control character") != std::string::npos,
               "CRLF rejection text");
    }

    // A raw non-ASCII descriptor byte is rendered as `\xNN`, not echoed.
    {
        const std::string raw_descr = std::string("|u\xff\xfe");
        const auto bytes = npy_file(dict_text(raw_descr, "(1,)"), {0});
        const auto header = curlee::interop::parse_npy_header(bytes);
        expect(!header.has_value(), "raw non-ASCII descriptor must be rejected");
        expect(header.error() == "ingest format: unsupported descriptor '|u\\xff\\xfe'",
               "descriptor must be escaped, got: " + header.error());
    }
}

void test_trailing_comma_is_tolerated()
{
    // `dict_text` already appends `, }` (what NumPy v1.0 emits); this pins the
    // documented leniency explicitly.
    const auto bytes = npy_file(dict_text("|u1", "(2,)"), {0, 1});
    const auto header = curlee::interop::parse_npy_header(bytes);
    expect(header.has_value(), "a trailing comma must be tolerated");
    expect(header->element_count == 2, "trailing-comma blob element count");
}

void test_descr_helper()
{
    expect(curlee::interop::is_accepted_npy_descr("|u1"), "|u1 accepted");
    expect(curlee::interop::is_accepted_npy_descr("<i8"), "<i8 accepted");
    expect(curlee::interop::is_accepted_npy_descr("<f4"),
           "<f4 accepted in phase I-B");
    expect(curlee::interop::is_accepted_npy_descr("<f8"),
           "<f8 accepted in phase I-B");
    expect(!curlee::interop::is_accepted_npy_descr(">f8"),
           "big-endian float rejected");
    expect(!curlee::interop::is_accepted_npy_descr("<i4"), "<i4 rejected");
}

void test_no_trailing_comma_parses()
{
    const auto bytes = npy_file(
        "{'descr': '|u1', 'fortran_order': False, 'shape': (4,)}",
        {0, 1, 2, 3});
    const auto header = curlee::interop::parse_npy_header(bytes);
    expect(header.has_value(), "a dict without trailing comma must parse");
    expect(header->element_count == 4, "no-trailing-comma element count");
}

void test_product_overflows()
{
    const auto count_bytes =
        npy_file(dict_text("|u1", "(4294967296, 4294967296)"), {});
    const auto count = curlee::interop::parse_npy_header(count_bytes);
    expect(!count.has_value(), "2^32 x 2^32 elements must fail");
    expect(count.error() == "ingest format: element count overflows 64 bits",
           "count overflow text, got: " + count.error());

    const auto payload_bytes =
        npy_file(dict_text("<u8", "(2305843009213693952,)"), {});
    const auto payload = curlee::interop::parse_npy_header(payload_bytes);
    expect(!payload.has_value(), "2^61 x 8-byte payload must fail");
    expect(payload.error() == "ingest format: payload size overflows 64 bits",
           "payload overflow text, got: " + payload.error());
}

void test_long_unknown_key_is_truncated()
{
    const std::string dict = "{'" + std::string(60, 'k') +
                             "': 1, 'descr': '|u1', 'fortran_order': False, "
                             "'shape': (1,), }";
    const auto header = curlee::interop::parse_npy_header(npy_file(dict, {0}));
    expect(!header.has_value(), "a long unknown key must fail");
    expect(header.error().find("...") != std::string::npos,
           "truncation marker, got: " + header.error());
    expect(header.error().size() < 200, "diagnostic stays bounded");
}

// Phase I-B happy paths: `<f4`/`<f8` rank-1 and rank-2 finite payloads
// decode to their exact IEEE-754 bit patterns, and the value helper
// reinterprets them exactly (including -0.0 and the smallest subnormal).
void test_accepts_float_kinds()
{
    const std::vector<std::uint64_t> f4_bits{
        std::bit_cast<std::uint32_t>(0.5F),
        std::bit_cast<std::uint32_t>(-1.25F),
        std::bit_cast<std::uint32_t>(2.0F),
        std::bit_cast<std::uint32_t>(-0.0F),
        std::uint64_t{1}, // smallest F32 subnormal
        std::bit_cast<std::uint32_t>(3.4028235F), // largest finite F32
    };
    const auto f4_bytes =
        npy_file(dict_text("<f4", "(6,)"), bytes_of(f4_bits, 4));
    const auto f4_header = curlee::interop::parse_npy_header(f4_bytes);
    expect(f4_header.has_value(), "<f4 must parse");
    expect(f4_header->kind == NpyKind::F32, "<f4 kind");
    expect(f4_header->itemsize == 4U, "<f4 itemsize");
    const auto f4_elements =
        curlee::interop::read_npy_elements(f4_bytes, *f4_header);
    expect(f4_elements.has_value(), "<f4 finite payload must decode");
    expect(*f4_elements == f4_bits, "<f4 bit patterns round-trip");
    const double v0 =
        curlee::interop::npy_float_element_value(f4_bits[0], NpyKind::F32);
    expect(v0 == 0.5, "<f4 0.5 value");
    const double neg_zero =
        curlee::interop::npy_float_element_value(f4_bits[3], NpyKind::F32);
    expect(neg_zero == 0.0 && std::signbit(neg_zero), "<f4 -0.0 stays -0.0");
    const double v4 =
        curlee::interop::npy_float_element_value(f4_bits[4], NpyKind::F32);
    expect(v4 > 0.0, "<f4 smallest subnormal is positive and finite");

    const std::vector<std::uint64_t> f8_bits{
        std::bit_cast<std::uint64_t>(1.5),
        std::bit_cast<std::uint64_t>(-0.5),
        std::bit_cast<std::uint64_t>(3.25),
        std::bit_cast<std::uint64_t>(0.0),
    };
    // Rank-2 C order flattens row-major, exactly like the integer kinds.
    const auto f8_bytes =
        npy_file(dict_text("<f8", "(2, 2)"), bytes_of(f8_bits, 8));
    const auto f8_header = curlee::interop::parse_npy_header(f8_bytes);
    expect(f8_header.has_value(), "<f8 rank-2 must parse");
    expect(f8_header->kind == NpyKind::F64, "<f8 kind");
    expect(f8_header->rows == 2U && f8_header->cols == 2U, "<f8 2x2 shape");
    const auto f8_elements =
        curlee::interop::read_npy_elements(f8_bytes, *f8_header);
    expect(f8_elements.has_value() && *f8_elements == f8_bits,
           "<f8 bit patterns round-trip row-major");
    const double f8_v2 =
        curlee::interop::npy_float_element_value(f8_bits[2], NpyKind::F64);
    expect(f8_v2 == 3.25, "<f8 3.25 value");
    // Integer kinds yield the defensive 0.0 from the value helper.
    expect(curlee::interop::npy_float_element_value(42, NpyKind::U8) == 0.0,
           "integer kind yields 0.0 from the float value helper");
}

// Phase I-B bad/sad paths: any NaN (quiet or signaling, either sign) or
// infinity in a float payload fails the decode at the first offending
// element index. The header itself still parses (finiteness is a payload
// property decided at decode, after kind/shape/cap checks).
void test_rejects_nonfinite_floats()
{
    struct Case
    {
        const char* descr;
        const char* shape;
        std::size_t itemsize;
        std::uint64_t bad_bits;
        const char* classification;
        std::size_t bad_index;
    };
    const std::vector<Case> cases{
        {"<f4", "(3,)", 4, 0x7FC00000ULL, "NaN", 1},  // quiet NaN
        {"<f4", "(3,)", 4, 0x7F800001ULL, "NaN", 1},  // signaling NaN
        {"<f4", "(3,)", 4, 0xFFC00000ULL, "NaN", 1},  // negative NaN
        {"<f4", "(3,)", 4, 0x7F800000ULL, "Inf", 1},  // +Inf
        {"<f4", "(3,)", 4, 0xFF800000ULL, "Inf", 1},  // -Inf
        {"<f8", "(3,)", 8, 0x7FF8000000000000ULL, "NaN", 2},
        {"<f8", "(3,)", 8, 0x7FF0000000000001ULL, "NaN", 2},
        {"<f8", "(3,)", 8, 0xFFF0000000000000ULL, "Inf", 2},
        {"<f8", "(3,)", 8, 0x7FF0000000000000ULL, "Inf", 2},
    };
    const std::uint64_t one_f32 = std::bit_cast<std::uint32_t>(1.0F);
    const std::uint64_t one_f64 = std::bit_cast<std::uint64_t>(1.0);
    for (const auto& c : cases)
    {
        const std::uint64_t good = c.itemsize == 4 ? one_f32 : one_f64;
        std::vector<std::uint64_t> values{good, good, good};
        values[c.bad_index] = c.bad_bits;
        const auto bytes = npy_file(dict_text(c.descr, c.shape),
                                    bytes_of(values, c.itemsize));
        const auto header = curlee::interop::parse_npy_header(bytes);
        expect(header.has_value(), "non-finite payload header still parses");
        const auto elements =
            curlee::interop::read_npy_elements(bytes, *header);
        expect(!elements.has_value(), "non-finite payload must fail decode");
        const std::string expected =
            "ingest: non-finite element " + std::to_string(c.bad_index) +
            " in '" + c.descr + "' payload (" + c.classification +
            " is not allowed in ingested float data)";
        expect(elements.error() == expected,
               "non-finite text, got: " + elements.error());
    }
}

void test_rejects_bad_float_sizes()
{
    // Sad paths for float kinds reuse the integer machinery unchanged:
    // truncated payload and trailing bytes fail before any finiteness
    // question arises.
    const std::vector<std::uint64_t> two_f8{
        std::bit_cast<std::uint64_t>(1.0),
        std::bit_cast<std::uint64_t>(2.0),
    };
    const auto good_f8 = npy_file(dict_text("<f8", "(2,)"),
                                  bytes_of(two_f8, 8));
    std::vector<std::uint8_t> truncated(good_f8.begin(), good_f8.end() - 4);
    const auto truncated_header = curlee::interop::parse_npy_header(truncated);
    expect(truncated_header.has_value(), "truncated <f8 header parses");
    const auto trunc_dec =
        curlee::interop::read_npy_elements(truncated, *truncated_header);
    expect(!trunc_dec.has_value(), "truncated <f8 payload must fail decode");
    auto trailing = good_f8;
    trailing.insert(trailing.end(), 8, 0);
    const auto trailing_header = curlee::interop::parse_npy_header(trailing);
    const auto trail_err =
        curlee::interop::verify_npy_payload_size(trailing, *trailing_header);
    expect(trail_err.has_value(),
           "trailing bytes after <f8 payload must fail");
}

} // namespace

int main()
{
    test_accepts_integer_kinds();
    test_rank2_is_row_major();
    test_rejections();
    test_bad_magic_and_version();
    test_payload_size_rules();
    test_exhaustive_prefix_truncation();
    test_header_block_alignment_and_newline();
    test_header_strictness_and_descriptor_escaping();
    test_trailing_comma_is_tolerated();
    test_descr_helper();
    test_no_trailing_comma_parses();
    test_product_overflows();
    test_long_unknown_key_is_truncated();
    test_accepts_float_kinds();
    test_rejects_nonfinite_floats();
    test_rejects_bad_float_sizes();
    std::cout << "npy_reader_tests: ok\n";
    return 0;
}
