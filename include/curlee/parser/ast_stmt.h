// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/parser/ast_expr.h>
#include <curlee/parser/ast_pred.h>
#include <curlee/parser/ast_type.h>
#include <memory>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

/**
 * @file ast_stmt.h
 * @brief Statement and block AST nodes.
 */

namespace curlee::parser
{

/** @brief Let statement (local binding). */
struct LetStmt
{
    std::string_view name;
    TypeName type;
    std::optional<Pred> refinement;
    Expr value;
};

/**
 * @brief Ghost let statement (verification-only snapshot binding).
 *
 * `ghost let x = e;` freezes the current value of `e` into a fresh name `x`.
 * The binding is visible to verification (so later mutation of the source
 * binding does not affect the snapshot) but produces no runtime code: it is
 * erased from the emitted bytecode and freestanding C. The type annotation is
 * optional; when omitted it is inferred from the initializer expression.
 */
struct GhostLetStmt
{
    std::string_view name;
    std::optional<TypeName> type;
    Expr value;
};

/**
 * @brief Assignment statement (reassignment of an existing binding).
 *
 * `x = expr;` mutates the value of an already-declared binding `x` inside a
 * function body. The target must be an in-scope binding (a fresh declaration
 * is still a `let`); the binding's type is unchanged. The verifier rebinds
 * `x` to a fresh solver symbol so pre- and post-mutation values can be
 * reasoned about separately (loop `decreases` variants, invariant
 * preservation). This is the mechanism that makes loop-carried mutation
 * expressible (bounded sums, driver state machines).
 */
struct AssignStmt
{
    std::string_view name;
    Expr value;
};

/**
 * @brief Indexed element assignment: `arr[i] = expr;`, or, when `field` is
 * set, a struct array element's field: `arr[i].x = expr;`.
 *
 * Mutates one element of a fixed-size array binding (or one scalar field of
 * one element, for an array of structs). The target name must be an
 * in-scope array `let` binding; the index is an Int expression with the
 * same bounds obligation as `IndexExpr`; the value must match the element
 * (or field) type (Int literals adapt to unsigned element widths, mirroring
 * `port_outb(0x3F8, 0x48)`). `field` is empty for a plain `arr[i] = expr;`
 * on a scalar-element array.
 */
struct IndexAssignStmt
{
    std::string_view name;
    Expr index;
    Expr value;
    std::string_view field{};
};

/** @brief Return statement (optional return value). */
struct ReturnStmt
{
    std::optional<Expr> value;
};

/** @brief Expression statement. */
struct ExprStmt
{
    Expr expr;
};

/** Forward declaration for block nodes. */
struct Block;

/** @brief If statement with optional else block. */
struct IfStmt
{
    Expr cond;
    std::unique_ptr<Block> then_block;
    std::unique_ptr<Block> else_block;
};

/**
 * @brief While loop statement with optional loop contract clauses.
 *
 * A loop with an explicit contract block carries:
 *  - `invariants`: predicates that must hold at loop entry, be preserved by
 *    every iteration (under `invariant && cond`), and hold after the loop
 *    (alongside `!cond`).
 *  - `decreases`: an integer variant expression that must be non-negative at
 *    entry and strictly decrease each iteration, proving termination.
 *
 * Syntax:
 * @code
 * while (i < len)
 *   [ invariant 0 <= i && i <= len;
 *     decreases len - i; ]
 * { ... }
 * @endcode
 *
 * Loops without a contract block keep the legacy single-pass semantics (body
 * checked once with the condition assumed, everything after discarded).
 */
struct WhileStmt
{
    Expr cond;
    std::unique_ptr<Block> body;
    std::vector<Pred> invariants;
    std::optional<Pred> decreases;

    // Non-null only for a `for (i in a..b)` loop's desugared `while`
    // (see the parser's build_for_while): the induction variable's
    // generated `i = i + 1;` step, which a `continue` inside `body` must
    // still run before the condition is re-checked — unlike a
    // hand-written `while`'s `continue`, which re-checks `cond`
    // directly. Null for a hand-written `while`. Codegen emits a
    // `for (; cond; step)` in C (native `continue` already runs the
    // step) when this is set, instead of a plain `while (cond) { ... }`;
    // the bytecode emitter and the verifier's `continue` handling
    // likewise treat it as running after `body`. See
    // docs/loop-contracts.md's "`for` loops" section.
    std::unique_ptr<Block> continue_step;
};

/** @brief `break;` — exits the innermost enclosing loop. */
struct BreakStmt
{
};

/** @brief `continue;` — skips to the next iteration of the innermost
 *  enclosing loop (running its `continue_step`, if any, first). */
struct ContinueStmt
{
};

/** @brief Match arm pattern: `Enum::Variant` or `Enum::Variant(payload)`. */
struct MatchArmPattern
{
    curlee::source::Span span;
    std::string_view enum_name;
    std::string_view variant_name;
    std::optional<std::string_view> payload_name;
};

/** @brief One `match` arm with a variant pattern and block body. */
struct MatchArm
{
    curlee::source::Span span;
    MatchArmPattern pattern;
    std::unique_ptr<Block> body;
};

/** @brief Match statement over an enum value. */
struct MatchStmt
{
    Expr value;
    std::vector<MatchArm> arms;
};

/** @brief Unsafe block statement (MVP semantics for capabilities). */
struct UnsafeStmt
{
    std::unique_ptr<Block> body;
};

/** @brief Block statement wrapper. */
struct BlockStmt
{
    std::unique_ptr<Block> block;
};

/**
 * @brief General statement node with span and variant payload.
 */
struct Stmt
{
    curlee::source::Span span;
    std::variant<LetStmt, GhostLetStmt, AssignStmt, ReturnStmt, ExprStmt,
                 BlockStmt, IfStmt, WhileStmt, MatchStmt, UnsafeStmt,
                 IndexAssignStmt, BreakStmt, ContinueStmt>
        node;
};

/** @brief A sequence of statements with a source span. */
struct Block
{
    curlee::source::Span span;
    std::vector<Stmt> stmts;
};

} // namespace curlee::parser
