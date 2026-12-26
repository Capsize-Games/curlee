// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal note/report builders for the verifier (issue #327, first
// extraction cluster). The pure message/note constructors live here so
// checker.cpp keeps only the solver-coupled queries (push/check,
// model_for) and the diagnostic sinks (diags_). Not a public interface.
//
// Namespace checker_detail matches checker_pred_text.h,
// checker_call_helpers.h and checker_numeric.h. Callers reach these
// through using-declarations inside checker.cpp's anonymous namespace,
// or through the thin Verifier member wrappers kept for the existing
// internal-test call sites; new unit tests qualify checker_detail
// explicitly.
//
// The GCOVR_EXCL_* markers on the moved lines are verbatim copies of the
// checker.cpp originals, so the coverage accounting for these lines is
// unchanged by the move.
//
// Size gates (scripts/quality_audit.py): max_function_loc is 60 and
// max_file_loc is 500; every function below stays well under both.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <curlee/verification/static_effects.h>

#include "checker_pred_text.h"

namespace curlee::verification::checker_detail
{

// Attaches the "goal: <pred>" note naming the contract that failed.
inline void add_goal_note(curlee::diag::Diagnostic& d,
                          const curlee::parser::Pred& pred) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
{
    curlee::diag::Related note; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    note.message = "goal: " + pred_to_string(pred); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    note.span = std::nullopt; // GCOVR_EXCL_BR_LINE: r14b inlined
    d.notes.push_back(std::move(note));
}

// Attaches the stock "hint: ..." note suggesting stronger contracts.
inline void add_hint_note(curlee::diag::Diagnostic& d) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
{
    curlee::diag::Related note; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    note.message = "hint: add or strengthen preconditions/refinements to satisfy this contract";
    note.span = std::nullopt; d.notes.push_back(std::move(note));
}

// Attaches the note saying WHY a contract mentioning an opaque read is
// unprovable (MMIO, port I/O, or module-level mutable state).
inline void add_opaque_read_note(curlee::diag::Diagnostic& d, bool is_port,
                                 bool is_global)
{
    curlee::diag::Related note;
    if (is_global)
    {
        note.message = "module-level mutable state is opaque to the verifier; " // GCOVR_EXCL_LINE: r13 merge
                       "cannot prove this contract";
    }
    else
    {
        note.message = is_port ? "port I/O read is opaque; cannot prove this contract" // GCOVR_EXCL_LINE: r13 merge
                               : "MMIO read is opaque; cannot prove this contract";
    }
    note.span = std::nullopt; // GCOVR_EXCL_BR_LINE: r14 inlined
    d.notes.push_back(std::move(note)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
}

// Picks the opaque-contract message for a clause kind ("refinement",
// "ensures", "contract", "call contract") and the
// Module-level mutable state (issue #287) gets its own
// diagnostic says WHY the contract is unprovable, not
// noun preserves the wording the opaque-read
// #287: "argument" for call-contract checks (the value
// boundary as an argument), "result" for
// "value" elsewhere.
inline std::string opaque_contract_message(std::string_view clause,
                                           bool is_port, bool is_global,
                                           const char* noun = "value")
{
    if (is_global) // GCOVR_EXCL_BR_LINE: r14 shadowed
    {
        return "cannot prove " + std::string(clause) + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
               " on module-level mutable state (opaque to the verifier)";
    }
    return is_port // GCOVR_EXCL_LINE: r9 shadowed
               ? "cannot prove " + std::string(clause) + " on opaque port I/O read " + noun // GCOVR_EXCL_BR_LINE: inl
               : "cannot prove " + std::string(clause) + " on opaque MMIO read " + noun; // GCOVR_EXCL_BR_LINE: inl
}

// Hard diagnostic for an array name that resolves to no known binding.
inline curlee::diag::Diagnostic
unknown_array_error(curlee::source::Span span, std::string_view array_name)
{
    return curlee::diag::make_error(span,
                                    "unknown array '" + std::string(array_name) + "'"); // GCOVR_EXCL_BR_LINE: inlined
}

// Message half of the strict-overflow diagnostic; the solver
// push/check that decides whether to emit it stays in checker.cpp.
inline std::string strict_overflow_message()
{
    return "possible integer overflow in 'strict_overflow' function";
}

// Message half of the contract array-read out-of-bounds diagnostic,
// including the solver-unknown suffix. The bounds proof (push/check)
// and the model-note decision stay in checker.cpp.
inline std::string read_out_of_bounds_message(const ArrayRead& read,
                                              const ArrayMeta& meta,
                                              CheckResult res)
{
    std::string message = // GCOVR_EXCL_LINE: non-code line
        "array index out of bounds for '" + std::string(read.array) +
        "' in a contract (" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        (meta.symbolic_len.has_value() ? "slice length is not sufficient" : // GCOVR_EXCL_BR_LINE: gcc13 string dup edge
         "array length " + std::to_string(meta.len)) + ")"; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    // The solver is only queried on decidable fragments
    // (quantifier-free linear integer/real arithmetic with arrays),
    // but resource exhaustion still surfaces as
    // with the suffix rather than silently passing.
    if (res == CheckResult::Unknown) // GCOVR_EXCL_BR_LINE: r9 shadowed
    {
        message += " (solver returned unknown)";
    }
    return message;
}

// Guard-hint half of the same diagnostic: the len() form for symbolic
// (slice) lengths, the concrete-bound form otherwise.
inline curlee::diag::Related
read_out_of_bounds_guard_hint(const ArrayRead& read, const ArrayMeta& meta)
{
    return curlee::diag::Related{
        .message = meta.symbolic_len.has_value() // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            ? "guard the read with `0 <= i && i < len(" + // GCOVR_EXCL_BR_LINE: r9 shadowed
                  std::string(read.array) + ")" // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            : "guard the read, e.g. `0 <= i && i < " + // GCOVR_EXCL_BR_LINE: r9 shadowed
                  std::to_string(meta.len) + " && " + // GCOVR_EXCL_BR_LINE: r9 inlined
                  std::string(read.array) + "[i] ...`", // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        .span = std::nullopt}; // GCOVR_EXCL_LINE: non-code line
}

// Pure formatting half of add_model_note: renders an already-fetched
// solver model as a "model:" note. The model_for query and its
// empty-model early return stay in checker.cpp.
inline curlee::diag::Related format_model_note(const Model& model)
{
    curlee::diag::Related note;
    note.message = "model:\n" + Solver::format_model(model);
    note.span = std::nullopt;
    return note;
}

// Physical frame violations (issue #341 / #394): a constant write names
// its half-open interval; an unknown-address write explains the extern
// window pattern instead of implying a wider range would cover it.
inline curlee::diag::Diagnostic
phys_frame_violation_diagnostic(const FrameViolation& v)
{
    const std::string fn(v.function);
    std::string what = "an unknown physical address";
    if (!v.range_unknown)
    {
        what = "physical addresses [";
        what += std::to_string(v.range_start); // GCOVR_EXCL_BR_LINE: cov5a
        what += "..";
        what += std::to_string(v.range_end); // GCOVR_EXCL_BR_LINE: cov5a
        what += ")";
    }
    std::string message;
    if (v.callee.empty())
    {
        message = "'" + fn + "' writes " + what; // GCOVR_EXCL_BR_LINE: cov5a
        message += ", which its 'modifies' clause does not cover";
    }
    else
    {
        message = "'" + fn + "' calls '"; // GCOVR_EXCL_BR_LINE: cov5a
        message += std::string(v.callee); // GCOVR_EXCL_BR_LINE: cov5a
        message += "', which may write " + what; // GCOVR_EXCL_BR_LINE: cov5a
        message += ", and its 'modifies' clause does not cover it";
    }
    curlee::diag::Diagnostic d = curlee::diag::make_error(v.span, message);
    curlee::diag::Related hint;
    hint.message = "list a covering 'phys[START..END]' range in the "
                   "'modifies' clause, or stop writing it";
    hint.span = std::nullopt;
    d.notes.push_back(std::move(hint)); // GCOVR_EXCL_BR_LINE: cov5a
    if (v.range_unknown)
    {
        std::string extra =
            "a runtime address is not a constant, so no "
            "'phys[START..END]' range can cover it: use a "
            "literal address here, or declare the write on "
            "an 'extern fn' with a 'modifies "
            "phys[START..END]' window and list that window here";
        if (!v.callee.empty())
        {
            extra = "'";
            extra += std::string(v.callee);
            extra += "' declares no 'modifies phys[START..END]' "
                     "window, so its writes are unknown: add one "
                     "to its declaration and list a covering range here";
        }
        curlee::diag::Related note;
        note.message = std::move(extra);
        note.span = std::nullopt;
        d.notes.push_back(std::move(note));
    }
    return d;
}

} // namespace curlee::verification::checker_detail
