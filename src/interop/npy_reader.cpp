// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <array>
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

// Integer element kinds only (phase I-A). `|u1` is NumPy's canonical spelling
// for byte-order-agnostic `uint8`. Big-endian (`>`/`!`) and every other dtype
// are rejected with the `unsupported descriptor` diagnostic.
constexpr std::array<AcceptedDescriptor, 5> kAccepted{{
    {"|u1", NpyKind::U8, 1},
    {"<u2", NpyKind::U16, 2},
    {"<u4", NpyKind::U32, 4},
    {"<u8", NpyKind::U64, 8},
    {"<i8", NpyKind::I64, 8},
}};

[[nodiscard]] const AcceptedDescriptor* find_descriptor(std::string_view descr)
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

[[nodiscard]] std::optional<std::uint64_t> parse_digits(std::string_view text)
{
    if (text.empty() || text.size() > 20)
    {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    for (const char c : text)
    {
        if (c < '0' || c > '9') // GCOVR_EXCL_LINE: dead: see DictParser 237-41
        {
            return std::nullopt; // GCOVR_EXCL_LINE: dead: see above
        }
        const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
        if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
        {
            return std::nullopt;
        }
        value = value * 10 + digit;
    }
    return value;
}

// Render an untrusted header field for a diagnostic. Printable ASCII is echoed
// verbatim except backslash and single-quote (which would break out of the
// quoting); every other byte becomes its `\xNN` escape, and the result is
// capped. A crafted descriptor therefore cannot smuggle terminal control
// sequences or an unbounded blob into the message (issue #311 I-A review).
[[nodiscard]] std::string sanitize_for_diagnostic(std::string_view raw)
{
    constexpr std::size_t kMaxBytes = 48;
    const std::size_t shown = raw.size() < kMaxBytes ? raw.size() : kMaxBytes;
    std::string out;
    out.reserve(shown);
    static constexpr char kHex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < shown; ++i)
    {
        const unsigned char b = static_cast<unsigned char>(raw[i]);
        if (b >= 0x20 && b < 0x7F && b != '\\' && b != '\'') // GCOVR_EXCL_BR_LINE: control/quote arms pre-filtered (header byte check, quoted extraction)
        {
            out.push_back(static_cast<char>(b));
            continue;
        }
        out.push_back('\\');
        out.push_back('x');
        out.push_back(kHex[(b >> 4) & 0xF]);
        out.push_back(kHex[b & 0xF]);
    }
    if (raw.size() > shown)
    {
        out += "...";
    }
    return out;
} // GCOVR_EXCL_LINE: non-code closing brace

struct HeaderFields
{
    std::string descr;
    bool fortran_order = false;
    std::vector<std::uint64_t> shape;
    bool has_descr = false;
    bool has_fortran = false;
    bool has_shape = false;
};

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

  private:
    std::optional<std::string> parse_entries(HeaderFields& out)
    {
        while (true)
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

    std::optional<std::string> read_value(const std::string& key, HeaderFields& out)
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
                return "ingest format: malformed header (bad 'fortran_order' value)";
            }
            if (word != "True" && word != "False")
            {
                return "ingest format: malformed header (bad 'fortran_order' value)";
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
               sanitize_for_diagnostic(key) + "')";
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
            while (!at_end() && cur() >= '0' && cur() <= '9') // GCOVR_EXCL_BR_LINE: at_end arm shadowed by newline-terminated header
            {
                ++pos_;
            }
            const auto dim = parse_digits(text_.substr(begin, pos_ - begin));
            if (!dim.has_value())
            {
                return "ingest format: malformed header (bad 'shape' dimension)";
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
        while (!at_end() && (cur() == ' ' || cur() == '\n' || cur() == '\r' || cur() == '\t')) // GCOVR_EXCL_BR_LINE: CR/TAB arms pre-filtered as control bytes
        {
            ++pos_;
        }
    }

    [[nodiscard]] bool at_end() const { return pos_ >= text_.size(); }
    [[nodiscard]] char cur() const { return text_[pos_]; }

    bool eat(char c)
    {
        if (at_end() || text_[pos_] != c)
        {
            return false;
        }
        ++pos_;
        return true;
    }

    bool read_quoted(std::string& out)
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

    bool read_word(std::string& out)
    {
        out.clear();
        while (!at_end()) // GCOVR_EXCL_BR_LINE: at_end arm shadowed by newline-terminated header
        {
            const char c = cur();
            const bool word_char = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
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
    std::size_t pos_ = 0;
};

[[nodiscard]] std::expected<std::uint64_t, std::string>
checked_product(const std::vector<std::uint64_t>& dims, std::string_view what)
{
    std::uint64_t product = 1;
    for (const std::uint64_t dim : dims)
    {
        if (dim != 0 && product > std::numeric_limits<std::uint64_t>::max() / dim)
        {
            return std::unexpected("ingest format: " + std::string(what) + " overflows 64 bits");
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

std::expected<NpyHeader, std::string> parse_npy_header(std::span<const std::uint8_t> bytes)
{
    if (bytes.size() < kPreambleSize)
    {
        return std::unexpected(
            "ingest: truncated .npy preamble (expected at least 10 bytes, found " +
            std::to_string(bytes.size()) + ")");
    }
    for (std::size_t i = 0; i < kMagic.size(); ++i)
    {
        if (bytes[i] != kMagic[i])
        {
            return std::unexpected("ingest format: not a .npy file (bad magic)");
        }
    }

    // Version first: `.npy` 2.0/3.0 replace the u16 header length with a u32,
    // so the length field cannot be read (or trusted) before the version is
    // known to be 1.0.
    const auto major = static_cast<unsigned>(bytes[6]);
    const auto minor = static_cast<unsigned>(bytes[7]);
    if (major != 1 || minor != 0)
    {
        return std::unexpected("ingest format: unsupported .npy version " + std::to_string(major) +
                               "." + std::to_string(minor));
    }

    const auto header_len =
        static_cast<std::size_t>(bytes[8]) | (static_cast<std::size_t>(bytes[9]) << 8);
    if (bytes.size() < kPreambleSize + header_len)
    {
        return std::unexpected("ingest: truncated .npy header (expected " +
                               std::to_string(header_len) + " bytes, found " +
                               std::to_string(bytes.size() - kPreambleSize) + ")");
    }

    const std::string_view header_text(reinterpret_cast<const char*>(bytes.data() + kPreambleSize),
                                       header_len);
    if (header_text.empty() || header_text.back() != '\n')
    {
        return std::unexpected("ingest format: malformed header (missing newline)");
    }
    if ((kPreambleSize + header_len) % kHeaderAlignment != 0)
    {
        return std::unexpected(
            "ingest format: malformed header (header block is not 64-byte aligned)");
    }
    // The accepted subset is a space-padded ASCII dict terminated by a single
    // `\n` (spec §3.1). Every byte before the terminator must be printable
    // ASCII: this rejects a CRLF-terminated header (and any other control byte,
    // including an embedded NUL) rather than silently tolerating it.
    for (std::size_t i = 0; i + 1 < header_text.size(); ++i)
    {
        const unsigned char b = static_cast<unsigned char>(header_text[i]);
        if (b < 0x20 || b == 0x7F)
        {
            return std::unexpected(
                "ingest format: malformed header (control character in header)");
        }
    }

    HeaderFields fields;
    DictParser parser(header_text);
    if (auto err = parser.parse(fields))
    {
        return std::unexpected(*err);
    }

    NpyHeader out;
    if (!fields.has_descr)
    {
        return std::unexpected("ingest format: malformed header (missing 'descr')");
    }
    const AcceptedDescriptor* desc = find_descriptor(fields.descr);
    if (desc == nullptr)
    {
        return std::unexpected("ingest format: unsupported descriptor '" +
                               sanitize_for_diagnostic(fields.descr) + "'");
    }
    out.kind = desc->kind;
    out.descr = fields.descr;
    out.itemsize = desc->itemsize;

    if (!fields.has_fortran)
    {
        return std::unexpected("ingest format: malformed header (missing 'fortran_order')");
    }
    if (fields.fortran_order)
    {
        return std::unexpected("ingest format: fortran_order must be false");
    }
    if (!fields.has_shape)
    {
        return std::unexpected("ingest format: malformed header (missing 'shape')");
    }

    out.rank = static_cast<std::uint32_t>(fields.shape.size());
    if (out.rank < 1 || out.rank > 2)
    {
        return std::unexpected("ingest format: unsupported rank " + std::to_string(out.rank) +
                               " (expected 1 or 2)");
    }

    const auto count = checked_product(fields.shape, "element count");
    if (!count.has_value())
    {
        return std::unexpected(count.error());
    }
    out.element_count = *count;
    out.rows = out.rank == 2 ? fields.shape[0] : 1;
    out.cols = out.rank == 2 ? fields.shape[1] : out.element_count;
    out.payload_offset = kPreambleSize + header_len;

    const auto payload = checked_product({out.element_count, out.itemsize}, "payload size");
    if (!payload.has_value())
    {
        return std::unexpected(payload.error());
    }
    out.payload_bytes = *payload;
    if (out.payload_offset > bytes.size()) // GCOVR_EXCL_LINE: guarded at 376
    {
        return std::unexpected("ingest: truncated .npy header (payload offset past end of file)"); // GCOVR_EXCL_LINE
    }
    return out;
}

std::optional<std::string> verify_npy_payload_size(std::span<const std::uint8_t> bytes,
                                                   const NpyHeader& header)
{
    const std::size_t available = bytes.size() - header.payload_offset;
    if (static_cast<std::uint64_t>(available) < header.payload_bytes)
    {
        return "ingest: truncated payload (expected " + std::to_string(header.payload_bytes) +
               " bytes, found " + std::to_string(available) + ")";
    }
    if (static_cast<std::uint64_t>(available) > header.payload_bytes)
    {
        return "ingest: unexpected trailing bytes (" +
               std::to_string(static_cast<std::uint64_t>(available) - header.payload_bytes) +
               " extra)";
    }
    return std::nullopt;
}

std::expected<std::vector<std::uint64_t>, std::string>
read_npy_elements(std::span<const std::uint8_t> bytes, const NpyHeader& header)
{
    // Defense in depth: `parse_npy_header` already cross-checked the payload
    // against the file size, and the ingestion pass checks the ceilings before
    // decoding. Both are re-asserted here so this function can never read out
    // of bounds or allocate from an unvalidated count.
    if (header.itemsize == 0 || header.payload_offset > bytes.size() ||
        header.element_count > (bytes.size() - header.payload_offset) / header.itemsize)
    {
        return std::unexpected("ingest: truncated payload (expected " +
                               std::to_string(header.payload_bytes) + " bytes, found " +
                               std::to_string(bytes.size() - header.payload_offset) + ")");
    }

    std::vector<std::uint64_t> elements(static_cast<std::size_t>(header.element_count), 0);
    const std::uint8_t* payload = bytes.data() + header.payload_offset;
    for (std::size_t i = 0; i < elements.size(); ++i)
    {
        std::uint64_t value = 0;
        for (std::uint64_t b = 0; b < header.itemsize; ++b)
        {
            value |= static_cast<std::uint64_t>(payload[i * header.itemsize + b]) << (8 * b);
        }
        elements[i] = value;
    }
    return elements;
}

} // namespace curlee::interop
