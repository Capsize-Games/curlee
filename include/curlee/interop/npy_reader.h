// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

/**
 * @file npy_reader.h
 * @brief Strict, fail-closed reader for the accepted NumPy `.npy` subset
 *        (issue #306 track 1; phases I-A integer kinds and I-B float kinds).
 *
 * This is a **pure byte reader**: it performs no file I/O, holds no global
 * state, and depends on nothing above the `interop` layer, so it is
 * deterministic and trivially unit-testable. The pipeline that owns file
 * resolution (the resolver layer, see `resolver/ingest.h`) reads the file and
 * hands the bytes here.
 *
 * Accepted subset (spec `plans/issues/11-constant-array-ingestion.md` §3.1):
 * `.npy` version 1.0, little-endian `u16` header length, ASCII Python-dict
 * header padded to a 64-byte-aligned block and terminated by `\n`,
 * `descr ∈ {|u1, <u2, <u4, <u8, <i8, <f4, <f8}`, `fortran_order` false,
 * rank 1 or 2, and a payload of exactly `prod(shape) * itemsize` bytes with
 * no trailing bytes. Everything else is a hard error carrying the full
 * diagnostic text (the caller attaches the source span).
 *
 * Float payloads (`<f4` = IEEE-754 binary32, `<f8` = binary64) are subject
 * to strict finiteness rejection at decode time: a `NaN` (quiet or
 * signaling, either sign) or an infinity (`+Inf`/`-Inf`) element is a hard
 * error, so a non-finite weight can never enter a verified program through
 * ingestion. `-0.0` and subnormal values are finite and accepted.
 *
 * What this reader does NOT do: the element/byte ceilings, the declared-type
 * agreement (shape and element kind) and the `U64` value domain are policy
 * enforced by the resolver-level ingestion pass, because they need the
 * declared `[T; N]` and because "blob does not match the declaration" is a
 * more specific error than "blob is too large".
 */

namespace curlee::interop
{

/** @brief Element kinds accepted in phases I-A (integer) and I-B (float). */
enum class NpyKind : std::uint8_t
{
    U8,  ///< `|u1`
    U16, ///< `<u2`
    U32, ///< `<u4`
    U64, ///< `<u8`
    I64, ///< `<i8`
    F32, ///< `<f4` (IEEE-754 binary32)
    F64, ///< `<f8` (IEEE-754 binary64)
};

/**
 * @brief The `.npy` preamble: everything needed before the payload is decoded.
 *
 * `element_count`, `itemsize` and `payload_bytes` are derived from the header
 * and already cross-checked against the actual byte count (truncated and
 * over-long files fail here, so `payload_bytes` always equals the bytes
 * remaining after `payload_offset` on success).
 */
struct NpyHeader
{
    NpyKind kind = NpyKind::U8;
    /** @brief The `descr` spelling exactly as written in the header. */
    std::string descr;
    /** @brief `shape` rank: 1 or 2 (rank 0 / rank > 2 are rejected). */
    std::uint32_t rank = 0;
    /** @brief Rank 2: `shape[0]`. Rank 1: `1`. */
    std::uint64_t rows = 0;
    /** @brief Rank 2: `shape[1]`. Rank 1: the element count. */
    std::uint64_t cols = 0;
    /** @brief `prod(shape)`. */
    std::uint64_t element_count = 0;
    /** @brief Bytes per element (1, 2, 4 or 8). */
    std::uint64_t itemsize = 0;
    /** @brief Offset of the payload (10 + header length). */
    std::size_t payload_offset = 0;
    /** @brief Expected payload size (`element_count * itemsize`). */
    std::uint64_t payload_bytes = 0;
};

/**
 * @brief Parse and validate the `.npy` preamble (magic, version, header dict).
 *
 * The payload *length* is deliberately NOT checked here. The ingestion pass
 * compares the declared `[T; N]` first (element kind, then shape), then
 * enforces the element/byte ceilings, and only then calls
 * `verify_npy_payload_size`. That ordering is what makes an oversized blob
 * report the ceiling rather than a truncation, and it keeps the ceilings
 * decidable from the header alone: an oversized blob needs no payload at all
 * before it is rejected.
 *
 * @param bytes The whole file (or at least its preamble).
 * @return The validated header, or the full diagnostic message on failure.
 */
[[nodiscard]] std::expected<NpyHeader, std::string>
parse_npy_header(std::span<const std::uint8_t> bytes);

/**
 * @brief Check that the payload is exactly `prod(shape) * itemsize` bytes.
 *
 * @param bytes The whole file.
 * @param header A header produced by `parse_npy_header` for `bytes`.
 * @return `std::nullopt` when the length is exact, otherwise the diagnostic
 *         (truncated payload, or unexpected trailing bytes).
 */
[[nodiscard]] std::optional<std::string> verify_npy_payload_size(
    std::span<const std::uint8_t> bytes, const NpyHeader& header);

/**
 * @brief Decode the payload into row-major little-endian bit patterns.
 *
 * Each element is returned as its raw `itemsize`-wide little-endian value in
 * the low bits of a `uint64_t`. Interpretation is the caller's job: `|u1`,
 * `<u2`, `<u4` and `<u8` are unsigned magnitudes, while `<i8` is a two's
 * complement `int64_t` bit pattern that codegen prints as a signed decimal and
 * the VM reinterprets with `static_cast<std::int64_t>`. `<f4`/`<f8` elements
 * are the IEEE-754 bit patterns in the low 32/64 bits, reinterpreted with
 * `std::bit_cast` by callers.
 *
 * For float kinds this function additionally enforces strict finiteness:
 * the first `NaN`/infinite element makes the whole decode fail, so no
 * partially decoded float payload is ever observable.
 *
 * @param bytes The whole file.
 * @param header A header produced by `parse_npy_header` for `bytes`.
 * @return The elements in row-major order, or the diagnostic message.
 */
[[nodiscard]] std::expected<std::vector<std::uint64_t>, std::string>
read_npy_elements(std::span<const std::uint8_t> bytes,
                  const NpyHeader& header);

/**
 * @brief The finite value of one decoded float element, as a `double`.
 *
 * `<f4` bit patterns are reinterpreted as `float` and promoted to `double`
 * (exact); `<f8` patterns are reinterpreted as `double`. The caller must
 * pass a float kind (`F32`/`F64`) and a raw element that
 * `read_npy_elements` accepted — i.e. a finite value, since non-finite
 * payloads fail decoding. Integer kinds yield `0.0` (defensive default;
 * callers dispatch on the kind first).
 */
[[nodiscard]] inline double npy_float_element_value(std::uint64_t raw_bits,
                                                    NpyKind kind)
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

/** @brief True for the accepted descriptor spellings (exact match). */
[[nodiscard]] bool is_accepted_npy_descr(std::string_view descr);

} // namespace curlee::interop
