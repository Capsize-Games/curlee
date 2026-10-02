// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <cstdint>
#include <curlee/vm/bytecode.h>
#include <string>
#include <variant>
#include <vector>

/**
 * @file chunk_codec.h
 * @brief Stable encoding/decoding of VM chunks for bundle payloads.
 */

namespace curlee::vm
{

struct ChunkDecodeError
{
    std::string message;
};

/**
 * @brief Encode a VM Chunk into a stable byte representation.
 *
 * Format (little-endian):
 * - magic: "CURLEE_CHUNK" (11 bytes)
 * - u32 chunk_format_version
 *
 * Version 1 (legacy):
 * - u32 max_locals
 * - u32 code_len, then code bytes
 * - u32 spans_len, then spans: (u32 start, u32 end) repeated
 * - u32 constants_len, then constants:
 *     - u8 kind (0=int,1=bool,2=string,3=unit)
 *     - payload depending on kind
 *
 * Version 2 (current):
 * - u64 max_locals
 * - u64 code_len, then code bytes
 * - u64 spans_len, then spans: (u64 start, u64 end) repeated
 * - u64 constants_len, then constants:
 *     - u8 kind (0=int,1=bool,2=string,3=unit,4=f32,5=f64)
 *     - payload depending on kind
 *     - kinds 4/5 are v2-only: a v1 chunk carrying one is rejected as an
 *       "unknown constant kind" (the pre-F2 behaviour), never decoded
 *     - string payload is: u64 len, then bytes
 *     - f32 payload is: u32 IEEE-754 binary32 bit pattern
 *     - f64 payload is: u64 IEEE-754 binary64 bit pattern
 *
 * The float kinds (issue #305 phase F2) are an ADDITIVE change: the chunk
 * format version stays 2, every previously-encoded chunk still decodes, and no
 * existing constant kind changed meaning or width. Only bundles produced by
 * this revision that actually contain a float constant are unreadable by an
 * older decoder — that direction is not what
 * `bundle_format_backward_compatibility_within_major` promises, and
 * `internal_vm_bytecode_layout` is an explicit non-guarantee
 * (.github/compatibility-policy.json). `bundle.format_version` is untouched.
 */
[[nodiscard]] std::vector<std::uint8_t> encode_chunk(const Chunk& chunk);

/** @brief Decode a Chunk previously produced by encode_chunk. */
[[nodiscard]] std::variant<Chunk, ChunkDecodeError>
decode_chunk(const std::vector<std::uint8_t>& bytes);

} // namespace curlee::vm