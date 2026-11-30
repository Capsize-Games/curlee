// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 2 for src/vm/chunk_codec.cpp: a systematic prefix-
// truncation sweep over a rich v2 blob (every truncation length must
// fail closed, never crash), an empty-string constant, extreme float
// bit patterns, and multi-byte-code alignment with spans.
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <curlee/source/span.h>
#include <curlee/vm/chunk_codec.h>
#include <curlee/vm/value.h>
#include <iostream>
#include <limits>
#include <string>
#include <variant>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

void expect(bool cond, const std::string& msg)
{
    if (!cond)
    {
        fail(msg);
    }
}

using curlee::vm::Chunk;
using curlee::vm::Value;

Chunk rich_chunk()
{
    Chunk chunk;
    chunk.max_locals = 3;
    chunk.code = {0x01, 0x02, 0x03, 0x04, 0x05};
    chunk.spans = {curlee::source::Span{0, 1}, curlee::source::Span{1, 2},
                   curlee::source::Span{2, 3}, curlee::source::Span{3, 4},
                   curlee::source::Span{4, 5}};
    chunk.constants = {
        Value::int_v(std::numeric_limits<std::int64_t>::min()),
        Value::bool_v(true), Value::bool_v(false),
        Value::string_v(""), Value::string_v("hello"),
        Value::f32_v(std::numeric_limits<float>::infinity()),
        Value::f64_v(-std::numeric_limits<double>::infinity()),
        Value::unit_v()};
    return chunk;
}

void check_prefix_truncation_sweep()
{
    const Chunk chunk = rich_chunk();
    const std::vector<std::uint8_t> bytes =
        curlee::vm::encode_chunk(chunk);
    expect(bytes.size() > 32, "rich blob has truncation room");
    for (std::size_t k = 0; k < bytes.size(); ++k)
    {
        const std::vector<std::uint8_t> prefix(bytes.begin(),
                                               bytes.begin() +
                                                   static_cast<std::ptrdiff_t>(
                                                       k));
        const auto decoded = curlee::vm::decode_chunk(prefix);
        if (!std::holds_alternative<curlee::vm::ChunkDecodeError>(decoded))
        {
            fail("truncated prefix of length " + std::to_string(k) +
                 " must not decode");
        }
    }
    const auto decoded = curlee::vm::decode_chunk(bytes);
    if (!std::holds_alternative<Chunk>(decoded))
    {
        fail("full rich blob must decode");
    }
    const Chunk& got = std::get<Chunk>(decoded);
    expect(got.constants.size() == chunk.constants.size(),
           "rich constant count round-trips");
    expect(got.constants[0].int_value ==
               std::numeric_limits<std::int64_t>::min(),
           "int64 min round-trips");
    expect(got.constants[3].string_value.empty(), "empty string round-trips");
    expect(std::isinf(got.constants[5].float_value), "f32 inf round-trips");
}

void check_single_byte_code()
{
    // One code byte with one span: minimal span-map alignment.
    Chunk chunk;
    chunk.max_locals = 0;
    chunk.code = {0x00};
    chunk.spans = {curlee::source::Span{0, 0}};
    chunk.constants = {};
    const auto bytes = curlee::vm::encode_chunk(chunk);
    const auto decoded = curlee::vm::decode_chunk(bytes);
    if (!std::holds_alternative<Chunk>(decoded))
    {
        fail("single-byte chunk must decode");
    }
    expect(std::get<Chunk>(decoded).code.size() == 1, "code size 1");
}

void check_all_int_byte_widths()
{
    // Payload bytes above 127 exercise the unsigned decode path.
    Chunk chunk;
    chunk.max_locals = 0;
    chunk.code = {};
    chunk.spans = {};
    chunk.constants = {Value::int_v(-1), Value::int_v(0x7FFFFFFFFFFFFFFFLL)};
    const auto bytes = curlee::vm::encode_chunk(chunk);
    const auto decoded = curlee::vm::decode_chunk(bytes);
    if (!std::holds_alternative<Chunk>(decoded))
    {
        fail("int widths must decode");
    }
    const Chunk& got = std::get<Chunk>(decoded);
    expect(got.constants[0].int_value == -1, "negative int round-trips");
    expect(got.constants[1].int_value == 0x7FFFFFFFFFFFFFFFLL,
           "int64 max round-trips");
}

} // namespace

int main()
{
    check_prefix_truncation_sweep();
    check_single_byte_code();
    check_all_int_byte_widths();
    std::cout << "chunk_codec_cov2_tests: all passed\n";
    return 0;
}
