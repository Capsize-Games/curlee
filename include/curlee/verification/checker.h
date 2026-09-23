// SPDX-License-Identifier: MIT
#pragma once

#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include <curlee/types/type_check.h>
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

/** @brief Result of verification: success marker or diagnostics. */
using VerificationResult = std::variant<Verified, std::vector<curlee::diag::Diagnostic>>;

/**
 * @brief Verify the program using provided type information; returns diagnostics on failure.
 *
 * Note-severity diagnostics (e.g. the "extern boundary: contract assumed, not verified"
 * notice for extern declarations) are non-fatal: when the only diagnostics produced are
 * Notes, verification succeeds and the Notes are appended to `out_notes` (when non-null).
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
 */
[[nodiscard]] VerificationResult verify(
    const curlee::parser::Program& program,
    const curlee::types::TypeInfo& type_info,
    std::vector<curlee::diag::Diagnostic>* out_notes = nullptr,
    std::vector<curlee::source::Span>* out_unproven_array_accesses = nullptr);

} // namespace curlee::verification
