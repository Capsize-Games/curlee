// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/parser/ast_expr.h>
#include <curlee/parser/ast_pred.h>
#include <curlee/parser/ast_stmt.h>
#include <curlee/parser/ast_type.h>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file ast_decl.h
 * @brief Top-level declaration and program AST nodes.
 */

namespace curlee::parser
{

/** @brief One name in a `modifies` clause. */
struct ModifiesName
{
    curlee::source::Span span;
    std::string_view name;
};

/**
 * @brief One `phys[START..END]` range in a `modifies` clause (issue #341).
 *
 * A half-open byte interval `[start, end)`: a physical write at address `a`
 * with access width `w` is covered exactly when some listed range has
 * `start <= a` and `a + w <= end`. The lexemes preserve the source spelling
 * (`len_lexeme` is empty unless the `START..BASE+LEN` form was used) so the
 * dumper round-trips; `end` is already the exclusive bound in both forms.
 */
struct ModifiesPhysRange
{
    curlee::source::Span span;
    std::string_view start_lexeme;
    std::string_view end_lexeme;
    std::string_view len_lexeme;
    std::uint64_t start = 0;
    std::uint64_t end = 0;
};

/** @brief One entry in a `modifies` clause: a static name or a phys range. */
using ModifiesEntry = std::variant<ModifiesName, ModifiesPhysRange>;

/**
 * @brief Top-level function definition with parameters, body and contracts.
 */
struct Function
{
    curlee::source::Span span;
    std::string_view name;
    Block body;

    // True when this is an `extern fn` declaration (no body; its code
    // is provided at link time by a host stub/runtime). Extern functions are a
    // trusted boundary: their contracts are assumed, not verified, and the VM
    // cannot execute them (freestanding build --link only).
    bool is_extern = false;

    // True when this is a `ghost fn` (verification-only). Ghost functions are
    // type-checked and verified like normal functions, but their bodies are
    // erased from codegen: they are never emitted to VM bytecode or
    // freestanding C, and they cannot be `main`.
    bool is_ghost = false;

    struct Param
    {
        curlee::source::Span span;
        std::string_view name;
        TypeName type;
        std::optional<Pred> refinement;
        // True for an `@linear` parameter (issue #263 M4): the value must
        // be consumed exactly once on every control-flow path. Double-use
        // and non-consumption are type errors. Erased after checking.
        // Set only by `parse_param`.
        bool is_linear = false;
    };

    std::vector<Param> params;
    std::vector<Pred> requires_clauses;
    std::vector<Pred> ensures;

    // Contract-block ghost snapshots: `ghost let name[: Type] = expr;` clauses
    // written inside the `[...]` contract block, before the body. Each
    // snapshot freezes the pre-state value of `expr` into `name` so the
    // function's own
    // `ensures` (and, via call-site post-state inheritance, its callers) can
    // reference it. Like all ghost code, snapshots are verification-only and
    // erased from codegen.
    std::vector<GhostLetStmt> ghost_lets;

    // Optional static fuel bound (WCET) contract clause: `fuel <pred>;` inside
    // the contract block. `<pred>` is an Int-valued expression over the
    // function's inputs that bounds the worst-case execution cost (in abstract
    // fuel units). For extern functions the bound is a *trusted* annotation of
    // the opaque body's cost. When absent, a function is not subject to a
    // static fuel obligation (backward-compatible).
    std::optional<Pred> fuel_bound;

    // Optional frame clause `modifies a, b;`: the module-level statics this
    // function may write, directly or through the functions it calls. Entries
    // may also be `phys[START..END]` (or `phys[START..BASE+LEN]`) physical
    // byte ranges covering `phys` writes (issue #341). Present (possibly
    // empty) when the clause appears. The verifier rejects a body that
    // writes anything else, and callers treat every other static as
    // unchanged by a call. For an `extern fn` the list is a *trusted*
    // annotation of the opaque body's effect.
    std::optional<std::vector<ModifiesEntry>> modifies;

    // Optional `strict_overflow;` marker (issue #338): every executed
    // `Int` expression in the function body (`+`, `-`, `*`, `/`, `%`,
    // unary `-`, including conditions, indices, arguments, and return
    // values) carries an overflow obligation proved in Z3 against the
    // 64-bit range. Contracts are specifications, not executed code,
    // and keep the unbounded model. Absent, arithmetic keeps the
    // default unbounded-`Int` model and overflow is unchecked.
    bool strict_overflow = false;

    // Optional return type (MVP: identifier only). Present when `->` appears.
    std::optional<TypeName> return_type;
};

/** @brief Import declaration (module path and optional alias). */
struct ImportDecl
{
    curlee::source::Span span;
    std::vector<std::string_view> path;
    std::optional<std::string_view> alias;
};

/**
 * @brief Explicit contract interface for an imported module (issue #265).
 *
 * `interface std.vec { fn get_int(v: Vec, i: Int) -> Int [ requires ...; ]; }`
 * states the contracts the importer relies on. Entries are body-less
 * `Function` declarations (parsed exactly like `extern fn` signatures, with
 * an empty body and `is_extern` set): downstream passes treat them uniformly
 * as signatures plus contracts. The verifier proves each entry against the
 * merged implementation (requires-contravariance, ensures-covariance), so
 * boundary correctness composes across modules.
 */
struct InterfaceDecl
{
    curlee::source::Span span;
    std::vector<std::string_view> path;
    std::vector<Function> entries;
};

/** @brief Field declaration inside a struct. */
struct StructDeclField
{
    curlee::source::Span span;
    std::string_view name;
    TypeName type;
};

/** @brief Struct declaration with fields. */
struct StructDecl
{
    curlee::source::Span span;
    std::string_view name;
    std::vector<StructDeclField> fields;
};

/** @brief Variant of an enum type, optionally carrying a payload type. */
struct EnumDeclVariant
{
    curlee::source::Span span;
    std::string_view name;
    std::optional<TypeName> payload;
};

/** @brief Enum declaration with named variants. */
struct EnumDecl
{
    curlee::source::Span span;
    std::string_view name;
    std::vector<EnumDeclVariant> variants;
};

/**
 * @brief Typestate declaration: `state File { Open, Closed }` (issue #263 M4).
 *
 * Declares a state-tracked nominal type. `File<Open>` and `File<Closed>`
 * are distinct compile-time types: the type checker resolves the `<State>`
 * argument (parsed into `TypeName::type_arg`) against this declaration,
 * and use-in-the-wrong-state is a type error raised before verification.
 * Codegen and the VM never see states (erased, like ghost code).
 */
struct StateDecl
{
    curlee::source::Span span;
    std::string_view name;
    std::vector<std::string_view> states;
    std::vector<curlee::source::Span> state_spans{};
};

/**
 * @brief Module-level mutable state declaration: `static name: Type = expr;`.
 *
 * Declares a file-scope mutable binding initialized exactly once, readable
 * and assignable (via #268's assignment mechanism) from any function in
 * the module, and persisting across separate top-level calls into the
 * module (issue #287 —
 * the C `static`/global-variable equivalent). MVP types are the storable
 * scalars (Int/Bool/U8/U16/U32/U64) and fixed-size arrays `[T; N]` (#278), so
 * the joeos driver patterns (`vbe_state.c`'s four scalar framebuffer globals,
 * `net_stack.c`'s phase/seq/port scalars + 256-byte response body) are
 * expressible. The initializer must be a compile-time literal (an Int/Bool
 * literal for scalars, an `[v; N]` repeat literal for arrays), mirroring C
 * `static` initializers. Module-private: there is no cross-module extern
 * mechanism in the MVP.
 *
 * `extern static name: Type = expr;` (issue #297) is the same binding with
 * EXTERNAL linkage: the codegen emits a plain file-scope C global (no
 * `static` keyword) under the identifier verbatim (no `curlee_` mangle), so
 * hand-written boot assembly or C linked into the same final image can write
 * it before `curlee_main` runs and Curlee reads it back via a normal name
 * reference — the external-linkage handoff for boot-time values like the
 * multiboot2 info pointer captured by boot.S. The initializer is the default
 * value (e.g. 0 for builds without a boot stub). Extern statics are
 * freestanding-only: the VM has no external code/linker, so `curlee run`
 * rejects them (mirroring extern functions).
 */
struct StaticVarDecl
{
    curlee::source::Span span;
    std::string_view name;
    TypeName type;
    Expr value;

    // True for the `extern static name: Type = expr;` form (issue #297):
    // external linkage in the emitted C (no `static`, verbatim symbol name).
    // False for the module-private `static` form.
    bool is_extern = false;

    // True for a module-level `const name: Type = expr;` array (this
    // ticket) — the same binding shape as `static`, but immutable: a
    // store into it is a hard error, and the verifier may assume its
    // element values (or at least their minimum and maximum) exactly as
    // it does for an ingested array. Never true together with
    // `is_extern`. A SCALAR const does not use this struct at all — it
    // is evaluated by the parser and folds at every reference site, so
    // it never reaches the Program (see parser.cpp's `consts_`).
    bool is_const = false;

    // `static a: [T; N] = init invariant <pred> ...;`: predicates that
    // hold for the initial value, are preserved by every function that
    // writes `a`, and may be assumed by every function that reads it. Each is
    // usually `forall i in 0..N: ...`, and may read only `a` itself. Empty
    // when the static declares none. For an `extern static` they are a
    // trusted annotation of what the host code leaves in it.
    std::vector<Pred> invariants{};
};

/**
 * @brief Relational equivalence declaration (issue #264, M5).
 *
 * `equiv lhs == rhs forall x, y where guard;` (the `==` may also be
 * written `≡`) claims the two named functions are behaviorally
 * equivalent on every shared input: a compile-time replacement for a
 * regression test. `bound_vars` positionally covers both parameter
 * lists (entry `i` stands for parameter `i` of each side); `guard`
 * (after `where`) is assumed on both sides. The verifier discharges
 * the claim by product construction and reports a span-precise
 * counterexample input when the bodies differ.
 */
/**
 * @brief One bound variable of an `equiv` declaration.
 *
 * Bare `forall x` (issue #264) binds by position with no annotation;
 * `forall v: Int` (issue #266) additionally records the admitted type,
 * checked for consistency against both sides' signatures.
 */
struct EquivBoundVar
{
    curlee::source::Span span;
    std::string_view name;
    std::optional<TypeName> type;
};

struct EquivDecl
{
    curlee::source::Span span;
    curlee::source::Span lhs_span;
    std::string_view lhs;
    std::string_view rhs;
    std::vector<EquivBoundVar> bound_vars;
    std::optional<Pred> guard;
};

/** @brief Full parsed program (imports, types, module state and functions). */
struct Program
{
    std::vector<ImportDecl> imports;
    std::vector<StructDecl> structs;
    std::vector<EnumDecl> enums;
    // Typestate machines (`state File { Open, Closed }`, issue #263), in
    // declaration order. Ignored by stages that do not track states.
    std::vector<StateDecl> states;
    // Module-level mutable state (`static name: Type = expr;`), in declaration
    // order (initializers are emitted in this order in the freestanding C
    // output).
    std::vector<StaticVarDecl> statics;
    std::vector<Function> functions;
    // Relational equivalence claims (issue #264): checked by the
    // verifier, erased before codegen like ghost functions.
    std::vector<EquivDecl> equivs;
    // Explicit imported-module contract interfaces (issue #265). Kept
    // separate from `functions` so signature collection, codegen and the
    // verifier's per-function passes only see real definitions; the
    // verifier's interface-conformance pass consumes these.
    std::vector<InterfaceDecl> interfaces;
};

} // namespace curlee::parser
