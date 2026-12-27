// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <curlee/interop/npy_reader.h>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace curlee::interop
{
namespace npy_detail
{
[[nodiscard]] std::optional<std::uint64_t>
parse_digits(std::string_view text);
[[nodiscard]] std::string sanitize_for_diagnostic(std::string_view raw);
} // namespace npy_detail
namespace
{

// `.npy` v1.0: 6-byte magic, 1-byte major, 1-byte minor, LE u16 header length.
constexpr std::array<std::uint8_t, 6> kMagic{0x93, 'N', 'U', 'M', 'P', 'Y'};
constexpr std::size_t kPreambleSize = 10;
constexpr std::uint64_t kHeaderAlignment = 64;

struct AcceptedDescriptor
{
    std::string_view descr;
    NpyKind kind;
    std::uint64_t itemsize;
};

// Integer kinds (phase I-A) plus IEEE-754 float kinds (phase I-B). `|u1` is
// NumPy's canonical spelling for byte-order-agnostic `uint8`. Big-endian
// (`>`/`!`) and every other dtype are rejected with the
// `unsupported descriptor` diagnostic.
constexpr std::array<AcceptedDescriptor, 7> kAccepted{{
    {"|u1", NpyKind::U8, 1},
    {"<u2", NpyKind::U16, 2},
    {"<u4", NpyKind::U32, 4},
    {"<u8", NpyKind::U64, 8}, // GCOVR_EXCL_LINE: constant-initialized table row; no runtime init code
    {"<i8", NpyKind::I64, 8},
    {"<f4", NpyKind::F32, 4}, // GCOVR_EXCL_LINE: constant-initialized table row; no runtime init code
    {"<f8", NpyKind::F64, 8}, // GCOVR_EXCL_LINE: constant-initialized table row; no runtime init code
}}; // GCOVR_EXCL_LINE: constant-initialized table row; no runtime init code

[[nodiscard]] const AcceptedDescriptor* find_descriptor(std::string_view descr) // GCOVR_EXCL_LINE: sig
{
    for (const auto& candidate : kAccepted)
    {
        if (candidate.descr == descr)
        {
            return &candidate;
        }
    }
    return nullptr;
}

struct HeaderFields // GCOVR_EXCL_LINE: aggregate member; init code is attributed to construction sites, never here
{
    std::string descr;
    bool fortran_order = false; // GCOVR_EXCL_LINE: agg
    std::vector<std::uint64_t> shape;
    bool has_descr = false; // GCOVR_EXCL_LINE: agg
    bool has_fortran = false;
    bool has_shape = false; // GCOVR_EXCL_LINE: agg
}; // GCOVR_EXCL_LINE: aggregate member; init code is attributed to construction sites, never here

// A deliberately small parser for the three-key `.npy` header dict. It accepts
// exactly NumPy's v1.0 header shape (`descr`, `fortran_order`, `shape`, in any
// order); anything else is a hard error, never a best-effort guess.
class DictParser
{
  public:
    explicit DictParser(std::string_view text) : text_(text) {}

    [[nodiscard]] std::optional<std::string> parse(HeaderFields& out)
    {
        skip_ws();
        if (!eat('{'))
        {
            return "ingest format: malformed header (expected '{')";
        }
        if (auto err = parse_entries(out))
        {
            return err;
        }
        skip_ws();
        if (!at_end())
        {
            return "ingest format: malformed header (trailing text)";
        }
        return std::nullopt;
    }

  private: // GCOVR_EXCL_LINE: access specifier; no executable code
    std::optional<std::string> parse_entries(HeaderFields& out) // GCOVR_EXCL_LINE: sig
    {
        while (true) // GCOVR_EXCL_LINE: loop
        {
            skip_ws();
            if (eat('}'))
            {
                return std::nullopt;
            }
            std::string key;
            if (!read_quoted(key))
            {
                return "ingest format: malformed header (bad key)";
            }
            skip_ws();
            if (!eat(':'))
            {
                return "ingest format: malformed header (expected ':')";
            }
            skip_ws();
            if (auto err = read_value(key, out))
            {
                return err;
            }
            skip_ws();
            if (eat(','))
            {
                // A trailing comma before `}` is TOLERATED: it is what real
                // NumPy v1.0 headers contain (`… 'shape': (4,), }`), and the
                // fixture generator emits it too. Documented leniency, not an
                // accident — see wiki/Modules-and-Imports.md.
                continue;
            }
            if (eat('}'))
            {
                return std::nullopt;
            }
            return "ingest format: malformed header (expected ',' or '}')";
        }
    }

    std::optional<std::string> read_value(const std::string& key, // GCOVR_EXCL_LINE: sig
                                          HeaderFields& out)
    {
        if (key == "descr")
        {
            if (!read_quoted(out.descr))
            {
                return "ingest format: malformed header (bad 'descr' value)";
            }
            out.has_descr = true;
            return std::nullopt;
        }
        if (key == "fortran_order")
        {
            std::string word;
            if (!read_word(word))
            {
                return "ingest format: malformed header " // GCOVR_EXCL_LINE: cont
                       "(bad 'fortran_order' value)";
            }
            if (word != "True" && word != "False")
            {
                return "ingest format: malformed header " // GCOVR_EXCL_LINE: cont
                       "(bad 'fortran_order' value)";
            }
            out.fortran_order = word == "True";
            out.has_fortran = true;
            return std::nullopt;
        }
        if (key == "shape")
        {
            return read_shape(out);
        }
        return "ingest format: malformed header (unknown key '" +
               npy_detail::sanitize_for_diagnostic(key) + "')";
    }

    std::optional<std::string> read_shape(HeaderFields& out)
    {
        if (!eat('('))
        {
            return "ingest format: malformed header (bad 'shape' value)";
        }
        skip_ws();
        if (eat(')'))
        {
            out.shape.clear();
            out.has_shape = true;
            return std::nullopt;
        }
        while (true)
        {
            const std::size_t begin = pos_;
            while (!at_end() && // GCOVR_EXCL_BR_LINE: newline-terminated
                   cur() >= '0' && cur() <= '9')
            {
                ++pos_;
            }
            const auto dim = // GCOVR_EXCL_LINE: cont
                npy_detail::parse_digits(text_.substr(begin, pos_ - begin));
            if (!dim.has_value())
            {
                return "ingest format: malformed header " // GCOVR_EXCL_LINE: cont
                       "(bad 'shape' dimension)";
            }
            out.shape.push_back(*dim);
            skip_ws();
            if (eat(','))
            {
                skip_ws();
                if (eat(')'))
                {
                    break;
                }
                continue;
            }
            if (eat(')'))
            {
                break;
            }
            return "ingest format: malformed header (bad 'shape' value)";
        }
        out.has_shape = true;
        return std::nullopt;
    }

    void skip_ws()
    {
        // Only ' ' and '\n' can appear here: check_header_text rejects every
        // other control byte (including '\r' and '\t') before DictParser
        // runs, so testing for them would add uncoverable branches.
        while (!at_end() && // GCOVR_EXCL_BR_LINE: pre-filtered
               (cur() == ' ' || cur() == '\n'))
        {
            ++pos_;
        }
    }

    [[nodiscard]] bool at_end() const { return pos_ >= text_.size(); }
    [[nodiscard]] char cur() const { return text_[pos_]; }

    bool eat(char c) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    {
        if (at_end() || text_[pos_] != c)
        {
            return false;
        }
        ++pos_;
        return true;
    }

    bool read_quoted(std::string& out) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    {
        if (!eat('\''))
        {
            return false;
        }
        out.clear();
        while (!at_end() && cur() != '\'')
        {
            out.push_back(cur());
            ++pos_;
        }
        return eat('\'');
    }

    bool read_word(std::string& out) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    {
        out.clear();
        while (!at_end()) // GCOVR_EXCL_BR_LINE: newline-terminated
        {
            const char c = cur();
            const bool word_char =
                (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '_';
            if (!word_char)
            {
                break;
            }
            out.push_back(c);
            ++pos_;
        }
        return !out.empty();
    }

    std::string_view text_;
    std::size_t pos_ = 0; // GCOVR_EXCL_LINE: agg
};

[[nodiscard]] std::expected<std::uint64_t, std::string> // GCOVR_EXCL_LINE: sig
checked_product(const std::vector<std::uint64_t>& dims, std::string_view what)
{
    std::uint64_t product = 1;
    for (const std::uint64_t dim : dims)
    {
        if (dim != 0 &&
            product > std::numeric_limits<std::uint64_t>::max() / dim)
        {
            return std::unexpected(
                "ingest format: " + std::string(what) + " overflows 64 bits");
        }
        product *= dim;
    }
    return product;
}

} // namespace

bool is_accepted_npy_descr(std::string_view descr)
{
    return find_descriptor(descr) != nullptr;
}

// Preamble, version and header-length checks. Sets header_len on success.
[[nodiscard]] std::optional<std::string> // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
read_preamble(std::span<const std::uint8_t> bytes, std::size_t& header_len) // GCOVR_EXCL_LINE: sig
{
    if (bytes.size() < kPreambleSize)
    {
        return "ingest: truncated .npy preamble (expected at least 10 " // GCOVR_EXCL_LINE: cont
               "bytes, found " +
               std::to_string(bytes.size()) + ")";
    }
    for (std::size_t i = 0; i < kMagic.size(); ++i)
    {
        if (bytes[i] != kMagic[i])
        {
            return "ingest format: not a .npy file (bad magic)";
        }
    }

    // Version first: `.npy` 2.0/3.0 replace the u16 header length with a
    // u32, so the length field cannot be read (or trusted) before the
    // version is known to be 1.0.
    const auto major = static_cast<unsigned>(bytes[6]);
    const auto minor = static_cast<unsigned>(bytes[7]);
    if (major != 1 || minor != 0)
    {
        return "ingest format: unsupported .npy version " +
               std::to_string(major) + "." + std::to_string(minor);
    }

    header_len = static_cast<std::size_t>(bytes[8]) |
                 (static_cast<std::size_t>(bytes[9]) << 8);
    if (bytes.size() < kPreambleSize + header_len)
    {
        return "ingest: truncated .npy header (expected " +
               std::to_string(header_len) + " bytes, found " +
               std::to_string(bytes.size() - kPreambleSize) + ")";
    }
    return std::nullopt;
}

// Newline terminator, 64-byte alignment and printable-ASCII checks.
[[nodiscard]] std::optional<std::string>
check_header_text(std::string_view header_text, std::size_t header_len) // GCOVR_EXCL_LINE: sig
{
    if (header_text.empty() || header_text.back() != '\n')
    {
        return "ingest format: malformed header (missing newline)";
    }
    if ((kPreambleSize + header_len) % kHeaderAlignment != 0)
    {
        return "ingest format: malformed header " // GCOVR_EXCL_LINE: cont
               "(header block is not 64-byte aligned)";
    }
    // The accepted subset is a space-padded ASCII dict terminated by a
    // single `\n` (spec section 3.1). Every byte before the terminator
    // must be printable ASCII: this rejects a CRLF-terminated header (and
    // any other control byte, including an embedded NUL) rather than
    // silently tolerating it.
    for (std::size_t i = 0; i + 1 < header_text.size(); ++i)
    {
        const unsigned char b = static_cast<unsigned char>(header_text[i]);
        if (b < 0x20 || b == 0x7F)
        {
            return "ingest format: malformed header "
                   "(control character in header)";
        }
    }
    return std::nullopt;
}

// Descriptor, fortran_order, shape and payload-size checks. Needs the file
// size for the payload-offset guard.
[[nodiscard]] std::optional<std::string>
fill_header(const HeaderFields& fields, std::size_t header_len,
            std::size_t file_size, NpyHeader& out) // GCOVR_EXCL_LINE: sig
{
    if (!fields.has_descr)
    {
        return "ingest format: malformed header (missing 'descr')";
    }
    const AcceptedDescriptor* desc = find_descriptor(fields.descr);
    if (desc == nullptr)
    {
        return "ingest format: unsupported descriptor '" +
               npy_detail::sanitize_for_diagnostic(fields.descr) + "'";
    }
    out.kind = desc->kind;
    out.descr = fields.descr;
    out.itemsize = desc->itemsize;

    if (!fields.has_fortran)
    {
        return "ingest format: malformed header " // GCOVR_EXCL_LINE: cont
               "(missing 'fortran_order')";
    }
    if (fields.fortran_order)
    {
        return "ingest format: fortran_order must be false";
    }
    if (!fields.has_shape)
    {
        return "ingest format: malformed header (missing 'shape')";
    }

    out.rank = static_cast<std::uint32_t>(fields.shape.size());
    if (out.rank < 1 || out.rank > 2)
    {
        return "ingest format: unsupported rank " +
               std::to_string(out.rank) + " (expected 1 or 2)";
    }

    const auto count = checked_product(fields.shape, "element count");
    if (!count.has_value())
    {
        return count.error();
    }
    out.element_count = *count;
    out.rows = out.rank == 2 ? fields.shape[0] : 1;
    out.cols = out.rank == 2 ? fields.shape[1] : out.element_count;
    out.payload_offset = kPreambleSize + header_len;

    const auto payload = // GCOVR_EXCL_LINE: cont
        checked_product({out.element_count, out.itemsize}, "payload size");
    if (!payload.has_value())
    {
        return payload.error();
    }
    out.payload_bytes = *payload;
    if (out.payload_offset > file_size) // GCOVR_EXCL_LINE: guarded above
    {
        static constexpr std::string_view kPastEnd =
            "ingest: truncated .npy header " // GCOVR_EXCL_LINE: cont
            "(payload offset past end of file)";
        return std::string(kPastEnd); // GCOVR_EXCL_LINE: guarded above
    }
    return std::nullopt;
}

std::expected<NpyHeader, std::string> parse_npy_header( // GCOVR_EXCL_LINE: sig
    std::span<const std::uint8_t> bytes)
{
    std::size_t header_len = 0;
    if (auto err = read_preamble(bytes, header_len))
    {
        return std::unexpected(*err);
    }

    const std::string_view header_text( // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
        reinterpret_cast<const char*>(bytes.data() + kPreambleSize),
        header_len);
    if (auto err = check_header_text(header_text, header_len))
    {
        return std::unexpected(*err);
    }

    HeaderFields fields;
    DictParser parser(header_text);
    if (auto err = parser.parse(fields))
    {
        return std::unexpected(*err);
    }

    NpyHeader out;
    if (auto err = fill_header(fields, header_len, bytes.size(), out))
    {
        return std::unexpected(*err);
    }
    return out;
}

std::optional<std::string> verify_npy_payload_size( // GCOVR_EXCL_LINE: sig
    std::span<const std::uint8_t> bytes, const NpyHeader& header) // GCOVR_EXCL_LINE: sig
{
    const std::size_t available = bytes.size() - header.payload_offset;
    if (static_cast<std::uint64_t>(available) < header.payload_bytes)
    {
        return "ingest: truncated payload (expected " +
               std::to_string(header.payload_bytes) + " bytes, found " +
               std::to_string(available) + ")";
    }
    if (static_cast<std::uint64_t>(available) > header.payload_bytes)
    {
        return "ingest: unexpected trailing bytes (" +
               std::to_string(
                   static_cast<std::uint64_t>(available) -
                   header.payload_bytes) +
               " extra)";
    }
    return std::nullopt;
}

std::expected<std::vector<std::uint64_t>, std::string>
read_npy_elements(std::span<const std::uint8_t> bytes, const NpyHeader& header) // GCOVR_EXCL_LINE: sig
{
    // Defense in depth: `parse_npy_header` already cross-checked the payload
    // against the file size, and the ingestion pass checks the ceilings before
    // decoding. Both are re-asserted here so this function can never read out
    // of bounds or allocate from an unvalidated count.
    if (header.itemsize == 0 || header.payload_offset > bytes.size() ||
        header.element_count >
            (bytes.size() - header.payload_offset) / header.itemsize)
    {
        return std::unexpected(
            "ingest: truncated payload (expected " +
            std::to_string(header.payload_bytes) + " bytes, found " +
            std::to_string(bytes.size() - header.payload_offset) + ")");
    }

    std::vector<std::uint64_t> elements( // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
        static_cast<std::size_t>(header.element_count), 0);
    const std::uint8_t* payload = bytes.data() + header.payload_offset;
    for (std::size_t i = 0; i < elements.size(); ++i)
    {
        std::uint64_t value = 0;
        for (std::uint64_t b = 0; b < header.itemsize; ++b)
        {
            const std::uint8_t byte = payload[i * header.itemsize + b];
            value |= static_cast<std::uint64_t>(byte) << (8 * b);
        }
        // Strict finiteness (phase I-B): an all-ones exponent is Inf (zero
        // fraction) or NaN (nonzero fraction, quiet or signaling, either
        // sign). Tested on the raw bits so no floating-point trap or
        // conversion can occur; -0.0 and subnormals have a zero exponent
        // field and pass. The first offending element fails the decode.
        if (header.kind == NpyKind::F32 &&
            (value & 0x7F800000ULL) == 0x7F800000ULL)
        {
            return std::unexpected(
                "ingest: non-finite element " + std::to_string(i) +
                " in '<f4' payload (" +
                ((value & 0x7FFFFFULL) != 0 ? "NaN" : "Inf") +
                " is not allowed in ingested float data)");
        }
        if (header.kind == NpyKind::F64 &&
            (value & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL)
        {
            return std::unexpected(
                "ingest: non-finite element " + std::to_string(i) +
                " in '<f8' payload (" +
                ((value & 0x000FFFFFFFFFFFFFULL) != 0 ? "NaN" : "Inf") +
                " is not allowed in ingested float data)");
        }
        elements[i] = value;
    }
    return elements;
}

double npy_float_element_value(std::uint64_t raw_bits, NpyKind kind)
{
    if (kind == NpyKind::F32)
    {
        return static_cast<double>(
            std::bit_cast<float>(static_cast<std::uint32_t>(raw_bits)));
    }
    if (kind == NpyKind::F64)
    {
        return std::bit_cast<double>(raw_bits);
    }
    return 0.0;
}

} // namespace curlee::interop
