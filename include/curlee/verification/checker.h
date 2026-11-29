// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include <curlee/types/type_check.h>
#include <fstream>
#include <sstream>
#include <variant>
#include <vector>

/**
 * @file checker.h
 * @brief Public API for program verification.
 */

namespace curlee::verification
{

/** @brief Marker type indicating verification succeeded. */
struct Verified
{
};

/**
 * @brief A store into an unsigned array element (`U8`/`U16`/`U32`/`U64`)
 * whose in-range proof is not sound for every loop iteration — the same
 * single-pass soundness model as `out_unproven_array_accesses` below, for
 * the narrowing-store obligation `0 <= v <= 2^k - 1` instead of the
 * array-bounds obligation. `elem_kind` travels with the span so a codegen
 * consumer can build the right-width runtime guard without its own copy of
 * the array's declared element type.
 */
struct UnprovenNarrowingStore
{
    curlee::source::Span span;
    curlee::types::TypeKind elem_kind = curlee::types::TypeKind::U8;
};

/** @brief Result of verification: success marker or diagnostics. */
using VerificationResult = std::variant<Verified,
     std::vector<curlee::diag::Diagnostic>>;

/**
 * @brief Project-level strict-overflow mode (issue #355).
 *
 * `Off` (the default) preserves the per-function `strict_overflow` marker
 * exactly: only marked functions carry range obligations. `Warn`/`Error`
 * additionally treat every other function as overflow-checked and report
 * each operation whose overflow cannot be disproved; `Warn` reports without
 * failing while `Error` fails the check.
 */
enum class StrictOverflowMode
{
    Off,
    Warn,
    Error,
};

/**
 * @brief Verify the program using provided type information; returns
 * diagnostics on failure.
 *
 * Note-severity diagnostics (e.g. the "extern boundary: contract assumed, not
 * verified"
 * notice for extern declarations) are non-fatal: when the only diagnostics
 * produced are
 * Notes, verification succeeds and the Notes are appended to `out_notes` (when
 * non-null).
 * Error/Warning diagnostics still fail verification as before.
 *
 * @param out_unproven_array_accesses When non-null, filled with the source
 *   span of every array index access (read or write) whose in-bounds proof
 *   is not sound for every loop iteration: one checked exactly once with the
 *   loop-entry state (a `while` with no `invariant`/`decreases` contract
 *   block, or an access nested inside one — see docs/loop-contracts.md) is
 *   not a general proof, even when the solver finds no counterexample
 *   against that single entry state. A constant index that is in range is
 *   always excluded, regardless of loop context. Populated even when
 *   verification otherwise succeeds; callers decide what to do with it (a
 *   strict check mode, or a codegen consumer that inserts a runtime guard at
 *   each listed access).
 * @param out_unproven_narrowing_stores When non-null, filled the same way as
 *   `out_unproven_array_accesses`, for the narrowing-store obligation (see
 *   `UnprovenNarrowingStore`).
 * @param enforce_interfaces When true (the default), explicit `interface`
 *   declarations are proved against the merged implementation. Pass false
 *   when verifying a single imported module bottom-up (issue #265): its
 *   interfaces name functions that only become visible after merging, so
 *   conformance is deferred to the merged verification.
 * @param strict_overflow_mode Project-level overflow mode (issue #355).
 *   When not `Off`, every function is overflow-checked like a
 *   `strict_overflow` function, but unprovable operations in unmarked
 *   functions are collected into `out_strict_overflow_reliance` instead of
 *   failing: the caller decides whether they warn (`Warn`) or fail
 *   (`Error`). Marked functions still fail as before in every mode.
 * @param out_strict_overflow_reliance When non-null, filled with the span of
 *   every executed arithmetic operation in an unmarked function whose
 *   64-bit overflow cannot be disproved. Populated only when
 *   `strict_overflow_mode` is not `Off`; empty means no reliance.
 */
[[nodiscard]] VerificationResult verify(
    const curlee::parser::Program& program,
    const curlee::types::TypeInfo& type_info,
    std::vector<curlee::diag::Diagnostic>* out_notes = nullptr,
    std::vector<curlee::source::Span>* out_unproven_array_accesses = nullptr,
    std::vector<UnprovenNarrowingStore>* out_unproven_narrowing_stores =
        nullptr,
    bool enforce_interfaces = true,
    StrictOverflowMode strict_overflow_mode = StrictOverflowMode::Off,
    std::vector<curlee::source::Span>* out_strict_overflow_reliance = nullptr);

} // namespace curlee::verification
