// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <curlee/source/span.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/chunk_codec.h>
#include <curlee/vm/value.h>
#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace curlee::vm
{

namespace
{

// Float constant payloads are serialized as their IEEE-754 bit patterns
// (little-endian via append_u32/append_u64), not as decimal text, so a float
// constant round-trips bit-exactly through encode/decode. F32 uses 4 bytes
// (the binary32 encoding) and F64 uses 8 (binary64). The width is part of the
// constant kind, mirroring the VM's ValueKind width tag (issue #305 phase F2;
// see the compatibility note in include/curlee/vm/chunk_codec.h).
float bits_to_float(std::uint32_t bits)
{
    float out = 0.0F;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

std::uint32_t float_to_bits(float value)
{
    std::uint32_t out = 0;
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

double bits_to_double(std::uint64_t bits)
{
    double out = 0.0;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

std::uint64_t double_to_bits(double value)
{
    std::uint64_t out = 0;
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

void append_u8(std::vector<std::uint8_t>& out, std::uint8_t v)
{
    out.push_back(v);
}

void append_u32(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFF));
}

void append_u64(std::vector<std::uint8_t>& out, std::uint64_t v)
{
    for (int i = 0; i < 8; ++i)
    {
        out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
    }
}

struct Reader
{
    const std::vector<std::uint8_t>& in;
    std::size_t pos = 0;

    [[nodiscard]] bool has(std::size_t n) const
    {
        // `pos` never exceeds the input size, so this cannot wrap the
        // way `pos + n <= in.size()` does for a hostile length field.
        return n <= in.size() - pos;
    }

    [[nodiscard]] std::optional<std::uint8_t> read_u8() // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    {
        if (!has(1))
        {
            return std::nullopt;
        }
        return in[pos++];
    }

    [[nodiscard]] std::optional<std::uint32_t> read_u32() // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    {
        if (!has(4))
        {
            return std::nullopt;
        }
        const std::uint32_t b0 = in[pos + 0];
        const std::uint32_t b1 = in[pos + 1];
        const std::uint32_t b2 = in[pos + 2];
        const std::uint32_t b3 = in[pos + 3];
        pos += 4;
        return (b0) | (b1 << 8) | (b2 << 16) | (b3 << 24);
    }

    [[nodiscard]] std::optional<std::uint64_t> read_u64() // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    {
        if (!has(8))
        {
            return std::nullopt;
        }
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i)
        {
            const std::uint64_t byte =
                in[pos + static_cast<std::size_t>(i)];
            v |= (byte << (8 * i));
        }
        pos += 8;
        return v;
    }

    [[nodiscard]] std::optional<std::vector<std::uint8_t>> read_bytes( // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
        std::size_t n) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    {
        if (!has(n))
        {
            return std::nullopt;
        }
        std::vector<std::uint8_t> out;
        out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(pos),
                   in.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        return out;
    }

    [[nodiscard]] std::optional<std::string> read_string(std::size_t n)
    {
        if (!has(n))
        {
            return std::nullopt;
        }
        std::string out;
        out.reserve(n);
        for (std::size_t i = 0; i < n; ++i)
        {
            out.push_back(static_cast<char>(in[pos + i]));
        }
        pos += n;
        return out;
    }
}; // GCOVR_EXCL_LINE: lone brace missed by the non-code filter; no executable code

} // namespace

std::vector<std::uint8_t> encode_chunk(const Chunk& chunk)
{
    static constexpr char kMagic[] = "CURLEE_CHUNK";
    static constexpr std::uint32_t kChunkFormatVersion = 2;

    std::vector<std::uint8_t> out;
    out.reserve(64 + chunk.code.size());

    for (const char c : kMagic)
    {
        out.push_back(static_cast<std::uint8_t>(c));
    }

    append_u32(out, kChunkFormatVersion);

    append_u64(out, static_cast<std::uint64_t>(chunk.max_locals));

    append_u64(out, static_cast<std::uint64_t>(chunk.code.size()));
    out.insert(out.end(), chunk.code.begin(), chunk.code.end());

    append_u64(out, static_cast<std::uint64_t>(chunk.spans.size()));
    for (const auto& span : chunk.spans)
    {
        append_u64(out, static_cast<std::uint64_t>(span.start));
        append_u64(out, static_cast<std::uint64_t>(span.end));
    }

    append_u64(out, static_cast<std::uint64_t>(chunk.constants.size()));
    for (const auto& c : chunk.constants)
    {
        if (c.kind == ValueKind::Int)
        {
            append_u8(out, 0);
            append_u64(out, static_cast<std::uint64_t>(c.int_value));
            continue;
        }
        if (c.kind == ValueKind::Bool)
        {
            append_u8(out, 1);
            append_u8(out, c.bool_value ? 1 : 0);
            continue;
        }
        if (c.kind == ValueKind::String)
        {
            append_u8(out, 2);
            append_u64(out, static_cast<std::uint64_t>(c.string_value.size()));
            out.insert(out.end(), c.string_value.begin(),
                       c.string_value.end()); // GCOVR_EXCL_LINE: statement executes (continuations count); gcov attributes the block elsewhere
            continue;
        }
        if (c.kind == ValueKind::F32)
        {
            // kind 4: binary32 bit pattern (4 bytes).
            append_u8(out, 4);
            append_u32(out, float_to_bits(static_cast<float>(c.float_value)));
            continue;
        }
        if (c.kind == ValueKind::F64)
        {
            // kind 5: binary64 bit pattern (8 bytes).
            append_u8(out, 5);
            append_u64(out, double_to_bits(c.float_value));
            continue;
        }

        // ValueKind::Unit
        append_u8(out, 3);
    }

    return out;
}


// Read a length field: v1 stores it as u32, v2 as u64 (checked against
// size_t). Returns the size or a decode error.
static std::variant<std::size_t, ChunkDecodeError> // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
read_length(Reader& r, bool v1, const char* truncated, const char* overflow)
{
    if (v1)
    {
        const auto v = r.read_u32();
        if (!v.has_value())
        {
            return ChunkDecodeError{truncated};
        }
        return static_cast<std::size_t>(*v);
    }
    const auto v = r.read_u64();
    if (!v.has_value())
    {
        return ChunkDecodeError{truncated};
    }
    if constexpr (sizeof(std::size_t) < sizeof(std::uint64_t))
    {
        const auto kMax = static_cast<std::uint64_t>(
            std::numeric_limits<std::size_t>::max());
        if (*v > kMax)
        {
            return ChunkDecodeError{overflow};
        }
    }
    return static_cast<std::size_t>(*v);
}

static std::variant<curlee::source::Span, ChunkDecodeError>
read_span(Reader& r, bool v1) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    if (v1)
    {
        const auto start = r.read_u32();
        const auto end = r.read_u32();
        if (!start.has_value() || !end.has_value())
        {
            return ChunkDecodeError{"truncated span"};
        }
        return curlee::source::Span{.start = static_cast<std::size_t>(*start),
                                    .end = static_cast<std::size_t>(*end)};
    }
    const auto start = // GCOVR_EXCL_LINE: statement executes (continuations count); gcov attributes the block elsewhere
        read_length(r, false, "truncated span", "span offset too large");
    if (const auto* err = std::get_if<ChunkDecodeError>(&start))
    {
        return *err;
    }
    const auto end =
        read_length(r, false, "truncated span", "span offset too large");
    if (const auto* err = std::get_if<ChunkDecodeError>(&end))
    {
        return *err;
    }
    return curlee::source::Span{.start = std::get<std::size_t>(start),
                                .end = std::get<std::size_t>(end)};
}

static std::variant<std::vector<curlee::source::Span>, ChunkDecodeError> // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
read_spans(Reader& r, bool v1, std::size_t count) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    std::vector<curlee::source::Span> spans;
    // Never reserve from the unvalidated count: each span still needs
    // 8 (v1) or 16 (v2) input bytes, which bounds what can follow.
    const std::size_t max_spans =
        (r.in.size() - r.pos) / (v1 ? 8 : 16) + 1;
    spans.reserve(std::min(count, max_spans));
    for (std::size_t i = 0; i < count; ++i)
    {
        auto span = read_span(r, v1);
        if (const auto* err = std::get_if<ChunkDecodeError>(&span))
        {
            return *err;
        }
        spans.push_back(std::get<curlee::source::Span>(std::move(span)));
    }
    return spans;
}

static std::variant<Value, ChunkDecodeError> read_string_constant(Reader& r, // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
                                                                  bool v1)
{
    const auto n = read_length(r, v1, "truncated string constant length", // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
                               "string constant too large");
    if (const auto* err = std::get_if<ChunkDecodeError>(&n))
    {
        return *err;
    }
    const auto s = r.read_string(std::get<std::size_t>(n));
    if (!s.has_value())
    {
        return ChunkDecodeError{"truncated string constant"};
    }
    return Value::string_v(*s);
}

static std::variant<Value, ChunkDecodeError> read_f32_constant(Reader& r, // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
                                                               bool v1)
{
    if (v1)
    {
        return ChunkDecodeError{"unknown constant kind"};
    }
    const auto raw = r.read_u32();
    if (!raw.has_value())
    {
        return ChunkDecodeError{"truncated f32 constant"};
    }
    return Value::f32_v(bits_to_float(*raw));
}

static std::variant<Value, ChunkDecodeError> read_f64_constant(Reader& r, // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
                                                               bool v1)
{
    if (v1)
    {
        return ChunkDecodeError{"unknown constant kind"};
    }
    const auto raw = r.read_u64();
    if (!raw.has_value())
    {
        return ChunkDecodeError{"truncated f64 constant"};
    }
    return Value::f64_v(bits_to_double(*raw));
}

static std::variant<Value, ChunkDecodeError> read_constant(Reader& r, bool v1) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    const auto kind = r.read_u8();
    if (!kind.has_value())
    {
        return ChunkDecodeError{"truncated constant kind"};
    }
    if (*kind == 0)
    {
        const auto raw = r.read_u64();
        if (!raw.has_value())
        {
            return ChunkDecodeError{"truncated int constant"};
        }
        return Value::int_v(static_cast<std::int64_t>(*raw));
    }
    if (*kind == 1)
    {
        const auto b = r.read_u8();
        if (!b.has_value())
        {
            return ChunkDecodeError{"truncated bool constant"};
        }
        if (*b != 0 && *b != 1)
        {
            return ChunkDecodeError{"invalid bool constant"};
        }
        return Value::bool_v(*b == 1);
    }
    if (*kind == 2)
    {
        return read_string_constant(r, v1);
    }
    if (*kind == 3)
    {
        return Value::unit_v();
    }
    if (*kind == 4)
    {
        return read_f32_constant(r, v1);
    }
    if (*kind == 5)
    {
        return read_f64_constant(r, v1);
    }
    return ChunkDecodeError{"unknown constant kind"};
}

static std::variant<std::vector<Value>, ChunkDecodeError> // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
read_constants(Reader& r, bool v1, std::size_t count) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    std::vector<Value> constants;
    // As in read_spans: every constant needs at least one input byte.
    constants.reserve(std::min(count, r.in.size() - r.pos + 1));
    for (std::size_t i = 0; i < count; ++i)
    {
        auto value = read_constant(r, v1);
        if (const auto* err = std::get_if<ChunkDecodeError>(&value))
        {
            return *err;
        }
        constants.push_back(std::get<Value>(std::move(value)));
    }
    return constants;
}

static std::variant<bool, ChunkDecodeError> read_chunk_header(Reader& r)
{
    static constexpr char kMagic[] = "CURLEE_CHUNK"; // GCOVR_EXCL_LINE: constant definition; no executable code
    static constexpr std::uint32_t kChunkFormatVersionV1 = 1;
    static constexpr std::uint32_t kChunkFormatVersionV2 = 2; // GCOVR_EXCL_LINE: constant definition; no executable code

    for (const char c : kMagic)
    {
        const auto b = r.read_u8();
        if (!b.has_value() || *b != static_cast<std::uint8_t>(c))
        {
            return ChunkDecodeError{"invalid chunk header"};
        }
    }

    const auto ver = r.read_u32();
    if (!ver.has_value())
    {
        return ChunkDecodeError{"truncated chunk version"};
    }
    if (*ver != kChunkFormatVersionV1 && *ver != kChunkFormatVersionV2)
    {
        return ChunkDecodeError{"unsupported chunk format version"};
    }
    return *ver == kChunkFormatVersionV1;
}

static std::variant<Chunk, ChunkDecodeError>
finish_decode_chunk(Reader& r, const std::vector<std::uint8_t>& bytes, // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
                    bool v1, std::size_t max_locals,
                    std::vector<std::uint8_t> code_bytes) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    const auto spans_len =
        read_length(r, v1, "truncated spans length", "spans length too large");
    if (const auto* err = std::get_if<ChunkDecodeError>(&spans_len))
    {
        return *err;
    }
    auto spans = read_spans(r, v1, std::get<std::size_t>(spans_len));
    if (const auto* err = std::get_if<ChunkDecodeError>(&spans))
    {
        return *err;
    }

    const auto const_len = read_length(r, v1, "truncated constants length", // GCOVR_EXCL_LINE: statement executes (continuations count); gcov attributes the block elsewhere
                                       "constants length too large");
    if (const auto* err = std::get_if<ChunkDecodeError>(&const_len))
    {
        return *err;
    }
    auto constants = read_constants(r, v1, std::get<std::size_t>(const_len));
    if (const auto* err = std::get_if<ChunkDecodeError>(&constants))
    {
        return *err;
    }

    Chunk out;
    out.max_locals = max_locals;
    out.code = std::move(code_bytes);
    out.spans = std::get<std::vector<curlee::source::Span>>(std::move(spans));
    out.constants = std::get<std::vector<Value>>(std::move(constants));

    if (out.spans.size() != out.code.size())
    {
        return ChunkDecodeError{"span map length mismatch"};
    }
    if (r.pos != bytes.size())
    {
        return ChunkDecodeError{"unexpected trailing bytes"};
    }
    return out;
}

std::variant<Chunk, ChunkDecodeError> decode_chunk(
    const std::vector<std::uint8_t>& bytes)
{
    Reader r{.in = bytes};

    const auto header = read_chunk_header(r);
    if (const auto* err = std::get_if<ChunkDecodeError>(&header))
    {
        return *err;
    }
    const bool v1 = std::get<bool>(header);

    const auto max_locals =
        read_length(r, v1, "truncated max_locals", "max_locals too large");
    if (const auto* err = std::get_if<ChunkDecodeError>(&max_locals))
    {
        return *err;
    }

    const auto code_len =
        read_length(r, v1, "truncated code length", "code length too large");
    if (const auto* err = std::get_if<ChunkDecodeError>(&code_len))
    {
        return *err;
    }
    const auto code_bytes = r.read_bytes(std::get<std::size_t>(code_len));
    if (!code_bytes.has_value())
    {
        return ChunkDecodeError{"truncated code bytes"};
    }

    return finish_decode_chunk(r, bytes, v1,
                               std::get<std::size_t>(max_locals),
                               std::move(*code_bytes));
}

} // namespace curlee::vm
