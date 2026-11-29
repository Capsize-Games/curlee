// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/lexer/token.h>
#include <curlee/source/span.h>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

/**
 * @file ast_pred.h
 * @brief Predicate (contract) AST nodes.
 */

namespace curlee::parser
{

/** Forward declaration for predicate nodes. */
struct Pred;

/**
 * @brief Integer literal predicate (lexeme preserved). Owning, like
 * IntExpr::lexeme, because a `--define`/`const` reference (this ticket)
 * folds to this node with a SYNTHESIZED decimal string that does not
 * alias the source buffer — a `std::string_view` here would dangle the
 * moment the temporary that built it is destroyed.
 */
struct PredInt
{
    std::string lexeme;
};

/**
 * @brief Decimal float literal predicate (lexeme preserved, issue #305 F3).
 *
 * The verifier lowers it to the `(r, e)` carrier of
 * `verification/predicate_lowering.h`: `r` the exact decimal value, `e` the
 * exact rounding residual in the target format. It is contextually typed — the
 * sibling operand's format decides F32 vs F64, defaulting to F64.
 */
struct PredFloat
{
    std::string_view lexeme;
};

/** @brief Boolean literal predicate. */
struct PredBool
{
    bool value = false;
};

/**
 * @brief String literal predicate (lexeme includes quotes, like StringExpr).
 */
struct PredString
{
    std::string_view lexeme;
};

/** @brief Named predicate (identifier). */
struct PredName
{
    std::string_view name;
};

/**
 * @brief Function call predicate (e.g. `old_sum(v)`).
 *
 * Calls in predicates are restricted to ghost functions (verification-only).
 * They are lowered to uninterpreted function applications by the verifier,
 * mirroring the phys_read machinery.
 */
struct PredCall
{
    std::string_view callee;
    std::vector<Pred> args;
};

/** @brief Unary predicate (e.g. `!p`). */
struct PredUnary
{
    curlee::lexer::TokenKind op;
    std::unique_ptr<Pred> rhs;
};

/** @brief Binary predicate (e.g. `a == b`). */
struct PredBinary
{
    curlee::lexer::TokenKind op;
    std::unique_ptr<Pred> lhs;
    std::unique_ptr<Pred> rhs;
};

/** @brief Parenthesized predicate. */
struct PredGroup
{
    std::unique_ptr<Pred> inner;
};

/**
 * @brief Struct field access inside a predicate (e.g. `p.x`, `result.x`).
 *
 * `base` must lower to a struct-typed value: a parameter, or `result` when
 * the enclosing function's return type is a struct. The verifier tracks a
 * struct value as one Z3 symbol per scalar field (see
 * LoweringContext::struct_field_vars), so this looks up the field's own
 * symbol rather than modeling the struct as a single opaque term.
 */
struct PredMember
{
    std::unique_ptr<Pred> base;
    std::string_view field;
};

/**
 * @brief Array element read inside a predicate (e.g. `level[i]`).
 *
 * `array` names a static array or a `&[T; N]` parameter. The verifier proves
 * `0 <= index < N` wherever the read is evaluated, under the conditions of
 * the `&&`/`||` operands that guard it.
 */
struct PredIndex
{
    std::string_view array;
    std::unique_ptr<Pred> index;
};

/**
 * @brief `old(e)` inside an `ensures` clause: `e` evaluated in the state the
 * function was entered in. Only array elements can differ between entry and
 * exit (parameters cannot be assigned), so this is how a postcondition
 * compares a static array with its earlier contents.
 */
struct PredOld
{
    std::unique_ptr<Pred> inner;
};

/**
 * @brief `forall v in lo..hi: body`: `body` holds for every integer `v` with
 * `lo <= v < hi`. `v` is visible only in `body`.
 */
struct PredForall
{
    std::string_view var;
    std::unique_ptr<Pred> lo;
    std::unique_ptr<Pred> hi;
    std::unique_ptr<Pred> body;
};

/**
 * @brief A predicate node with source span and concrete variant.
 */
struct Pred
{
    curlee::source::Span span;
    std::variant<PredInt, PredBool, PredFloat, PredString, PredName, PredCall,
                 PredUnary, PredBinary, PredGroup, PredMember, PredIndex,
                 PredOld, PredForall>
        node;
};

} // namespace curlee::parser
