// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/types/type.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>
#include <z3++.h>

/**
 * @file predicate_lowering.h
 * @brief Lower parser predicates into Z3 expressions for verification.
 */

namespace curlee::verification
{

/**
 * @brief Signature of a ghost function callable from within predicates.
 *
 * Ghost functions referenced in predicates (e.g. `ensures result ==
 * old_sum(v);`) are lowered to uninterpreted function applications, mirroring
 * the phys_read machinery, unless the function's body is a single unfoldable
 * `return` expression (see ghost_unfold.h), in which case the call is expanded
 * in place. The signature describes the Z3-visible parameter/result kinds.
 */
struct GhostFnSig
{
    curlee::types::TypeKind result = curlee::types::TypeKind::Unit;
    std::vector<curlee::types::TypeKind> params;
    /// Parameter names, in order. Only meaningful together with `body`.
    std::vector<std::string_view> param_names;
    /// The function's `return` expression as a predicate over `param_names`
    /// (see unfoldable_ghost_bodies). When set, a call is replaced by this
    /// body with the arguments substituted instead of becoming an
    /// uninterpreted function application.
    std::shared_ptr<const curlee::parser::Pred> body;
};

/** @brief Table of ghost function signatures: name -> signature. */
using GhostFnTable = std::unordered_map<std::string_view, GhostFnSig>;

/**
 * @brief The floating-point verification carrier (issue #305 phase F3, §4.3
 * step 1).
 *
 * A distinctly-tagged carrier for an `F32`/`F64` term: `r` is a Z3 `Real`
 * term,
 * the mathematical value the computation is intended to denote, and `e` is a
 * Z3 `Real` term (constrained `e >= 0` by every consumer) with the invariant
 *
 *     |value_actual − r| <= e
 *
 * for the runtime IEEE-754 value. The carrier is never an `Int`-tagged term,
 * so
 * a float atom cannot pass an `Int`/`Bool` gate (equality compares tags,
 * ordering demands `Int`) and be silently proved with integer semantics.
 *
 * `kind` selects the format: it fixes the unit roundoff `u` (2^-24 for `F32`,
 * 2^-53 for `F64`), the largest finite magnitude `MAX(F)`, and the minimum
 * normal (below which a bound is a verification failure — the uniform relative
 * model does not hold in the subnormal range, §5.6 M14).
 *
 * `lexeme` is non-empty only while this term is still an unconsumed decimal
 * literal (nothing folded into it): a literal must be re-interpreted in the
 * *sibling operand's* format before an operation combines them, because the
 * rounding residual differs between `F32` and `F64` (§4.3 step 2).
 */
struct FloatTerm
{
    z3::expr r;
    z3::expr e;
    curlee::types::TypeKind kind = curlee::types::TypeKind::F64;
    /// True when the runtime value equals `r` exactly (`e` is the numeral 0):
    /// a parameter, or a literal whose decimal value is representable in the
    /// format. Only exact terms may be compared with `==`/`!=` (§5.2).
    bool exact = false;
    std::string_view lexeme{};
};

/**
 * @brief The three facts a verified Boolean formula carries (§4.3 step 6).
 *
 * `assume` is a *sound consequence* of the formula holding, used when the
 * formula is **assumed** (a `requires` clause, a loop invariant, a chosen
 * branch). `prove` is a *sufficient condition* for the formula to hold, used
 * when the formula must be discharged (an `ensures` clause, a refinement
 * obligation). `deny` is a sound consequence of the formula NOT holding, used
 * for the else/not-taken branch.
 *
 * For an exact `Int`/`Bool` formula all three are the same term (up to
 * negation). For a float comparison the three differ: assuming the exact
 * un-margined relation is *unsound* in one branch (§4.3 step 6, review B2), so
 * `assume`/`deny` carry the margin-widened relations.
 */
struct BranchFacts
{
    z3::expr assume;
    z3::expr prove;
    z3::expr deny;
};

/** @brief Diagnostic message for the §4.3 step-3 positive divisor floor. */
inline constexpr std::string_view kFloatDivisorFloorMessage =
    "floating-point division requires a positive divisor floor (|r_b| - e_b "
        ">= rho > 0): the "
    "divisor can reach zero and Inf is not modelled";

/* @brief Diagnostic message for the §5.2 Int -> float exactness obligation. */
inline constexpr std::string_view kIntToFloatExactnessMessage =
    "Int -> floating-point conversion is exact only for a value within the "
        "format's exact-integer "
    "limit";

/**
 * @brief A float obligation discovered while lowering, owed to the verifier
 * (issue #305 phase F3).
 *
 * `goal` must be proved from the facts in force; a SAT counterexample is a
 * verification failure. `message` names the obligation precisely (the divisor
 * floor vs. the Int -> float exactness limit) so the two are never conflated,
 * and `model_vars` are the variables a failure model should mention.
 */
struct FloatObligation
{
    z3::expr goal;
    std::string message;
    std::vector<z3::expr> model_vars;
};

/**
 * @brief One scalar field of a struct-typed value, tracked by the verifier
 * as its own Z3 symbol (see LoweringContext::struct_field_vars).
 *
 * `kind` is Int or Bool only in the MVP: an unsigned (U8-U64) field exists
 * structurally (codegen/the VM support it) but is not yet modeled here, so
 * it is never stored as a StructFieldValue — a contract mentioning it fails
 * closed the same way any other un-modeled name does.
 */
struct StructFieldValue
{
    z3::expr expr;
    curlee::types::TypeKind kind;
};

// Static metadata for a fixed-size array binding (issue #278): the element
// kind (determines the Z3 array sort and the type of element reads) and the
// compile-time length (determines the bounds obligation).
struct ArrayMeta
{
    curlee::types::TypeKind elem_kind = curlee::types::TypeKind::Int;
    std::uint64_t len = 0;
    // Present only for a borrowed slice parameter whose runtime length is a
    // symbolic verifier input rather than a fixed declaration length.
    std::optional<z3::expr> symbolic_len;
    // Per-function unique identity of THIS declaration (issue #286 review
    // round 1): every `let q: [T; N]` / `static q: [T; N]` binding gets its
    // own id, so `addr_of`'s opaque address constant is keyed by binding, not
    // by name. Two distinct arrays that share a name (a local shadowing a
    // static, or nested shadowed lets) then lower to DISTINCT constants and
    // the solver can no longer conflate their addresses. The id doubles as
    // the `@<n>` suffix of the array-sort symbol (`fresh_array_symbol`), so a
    // binding's array term and address constant are named consistently.
    std::uint64_t binding_id = 0;
    // For an ingested array or a `const` array (list or repeat literal):
    // the compile-time minimum and maximum element value. Every read of
    // THIS binding assumes `min <= a[j] <= max` instead of the element
    // kind's own width-based range fact — both an ingested array (the
    // resolver's ingestion pass is its only writer, and it runs once,
    // before verification) and a `const` array (immutable by
    // construction, enforced by the immutability checks below) never
    // change after this point, so a bound derived from the actual data
    // is sound and can be tighter than the declared element width.
    // std::nullopt for every other array (including a mutable `static`).
    std::optional<std::pair<std::int64_t, std::int64_t>> ingest_bounds;
    // For a `const` array with a list literal whose elements are all
    // compile-time constants only, or for an immutable
    // `ingest(...)`-initialised `static` array (issue #312): the exact
    // per-element values, in order. A read at a compile-time-constant
    // index uses the exact value directly instead of the weaker min/max
    // fact above. An ingested array qualifies only because every store
    // into it is rejected (the type checker's immutable_globals_ gate
    // and the verifier's immutable-store rejection), so the decoded
    // payload is constant for every function that verifies. Repeat
    // literals do not set this (their per-slot values are already
    // handled by check_narrowing_store, or check_array_let's own
    // per-slot facts for a local `let`); std::nullopt otherwise.
    // Float element kinds never qualify for `const_values` above (an
    // Int-sort fact cannot describe a Real element); the float fields
    // below are their Real counterparts, set only for an immutable
    // `ingest(...)`-initialised `[F32; N]`/`[F64; N]` static (phase I-B).
    std::optional<std::vector<std::int64_t>> const_values;
    // For an ingested float array: the payload's exact `[min, max]` as
    // finite doubles (promoted exactly from F32, native F64). A read at a
    // variable index assumes `min <= r <= max` on the `(r, e)` carrier's
    // ideal value; a read at a constant index uses the exact value from
    // `const_float_values` with `e = 0`. Nullopt for every non-float or
    // non-ingested array.
    std::optional<std::pair<double, double>> ingest_float_bounds;
    // For an ingested float array: the exact per-element values, in order
    // (same immutability argument as `const_values`). Nullopt otherwise.
    std::optional<std::vector<double>> const_float_values;
    // The element struct's name, set only when elem_kind == Struct — how a
    // struct-element array's field reads/writes find the field's own
    // declared type (struct_decls_.find(struct_name)).
    std::string_view struct_name{};
    // True while the name denotes a module-level `static` array (a local
    // that shadows it, or a parameter of the same name, is not global). A
    // call that may write the static rebinds it to a fresh array symbol; a
    // struct array's contents are additionally opaque on every read (see
    // struct_array_read_term), a local struct array is tracked exactly.
    bool global = false;
    // Box<[T]> owners (issue #351): `symbolic_len` is the actual length
    // (zero when `box_ok` is false), and `box_ok` is the allocation
    // success flag. Both stay unset for fixed arrays and slices.
    bool is_box = false;
    std::optional<z3::expr> box_ok;
};

/**
 * @brief One array element read met while lowering a predicate
 * (`level[i]`, `old(level[i])`).
 *
 * The predicate lowering builds the `select` term and records the read; the
 * verifier then proves the index in bounds and assumes what it knows about
 * the element (its width, an ingested array's value range, a `const`
 * array's value). `guard` is the condition under which the read is
 * evaluated: the earlier operands of the enclosing `&&` chain, or the
 * negation of the earlier operands of an `||` chain. `bound_vars` are the
 * quantified variables the read sits under, innermost last, whose range
 * conditions are already part of `guard`.
 */
struct ArrayRead
{
    std::string_view array;
    curlee::source::Span span;
    z3::expr index;
    z3::expr element;
    z3::expr guard;
    std::vector<z3::expr> bound_vars;
};

/**
 * @brief Context used when lowering predicates to Z3 expressions.
 *
 * Holds temporary results and symbol maps for int and bool variables.
 */
struct LoweringContext
{
    explicit LoweringContext(z3::context& context) : ctx(context) {}

    z3::context& ctx;
    std::optional<z3::expr> result_int;
    std::optional<z3::expr> result_bool;
    std::optional<z3::expr> result_string;
    std::unordered_map<std::string_view, z3::expr> string_vars;
    std::unordered_map<std::string_view, z3::expr> old_string_vars;
    /// The `(r, e)` carrier of the returned value when the function's result
    /// is
    /// F32/F64 (`ensures` clauses mentioning `result` lower through it).
    std::optional<FloatTerm> result_float;
    std::unordered_map<std::string_view, z3::expr> int_vars;
    std::unordered_map<std::string_view, z3::expr> bool_vars;

    // Fixed-size array bindings (`let q: [T; N] = ...`): name -> array-sort
    // Z3 term (`(Array Int Int)` for the MVP element kinds). Array reads lower
    // to `select`, writes to `store`, so read-over-write coherence is exact.
    // The verifier's expression lowering uses it, and a predicate reads an
    // element of one of these arrays when `array_reads` is set.
    std::unordered_map<std::string_view, z3::expr> array_vars;

    // Length and element kind of the arrays a predicate may read, by name.
    // Null (with `array_reads`) when the clause being lowered may not read
    // array elements.
    const std::unordered_map<std::string_view, ArrayMeta>* array_meta =
        nullptr;

    // The arrays and scalars as they were when the function was entered, for
    // `old(...)`. Parameters cannot be assigned, so they are the same as in
    // `int_vars`/`bool_vars`; a module-level scalar may have changed.
    std::unordered_map<std::string_view, z3::expr> old_array_vars;
    std::unordered_map<std::string_view, z3::expr> old_int_vars;
    std::unordered_map<std::string_view, z3::expr> old_bool_vars;

    // Receives every array element read the predicate makes. Null when the
    // clause being lowered may not read array elements: such a read is then
    // a diagnostic instead of an unchecked `select`.
    std::vector<ArrayRead>* array_reads = nullptr;

    // While lowering the right operand of `&&`/`||`: the condition under
    // which it is evaluated (see ArrayRead::guard).
    std::optional<z3::expr> read_guard;

    // A struct-typed value's fields, tracked one Z3 symbol per scalar field
    // rather than as a single opaque term: binding name -> field name ->
    // value (and its kind, since a struct can mix Int and Bool fields).
    // Populated for a struct parameter at function entry (fresh, otherwise
    // unconstrained symbols) and for a `let`/assignment whose value is a
    // struct literal or another struct-typed name. Read by PredMember
    // (`p.x`) and by the verifier's own MemberExpr lowering.
    std::unordered_map<std::string_view,
                       std::unordered_map<std::string_view, StructFieldValue>>
        struct_field_vars;

    // The returned value's fields when the function's result type is a
    // struct: field name -> value, mirroring result_int/result_bool. Set
    // by check_return when the return expression's fields are known (a
    // struct literal, or a name already tracked in struct_field_vars);
    // left empty otherwise, so `result.x` fails closed rather than
    // silently proving nothing.
    std::unordered_map<std::string_view,
         StructFieldValue> result_struct_fields;

    // Fixed-size array-of-structs bindings (`let a: [P; N] = ...`), one Z3
    // array-sort term per scalar field: array name -> field name -> term.
    // The struct-of-arrays decomposition reuses the existing Int/Bool array
    // theory per field instead of a new Z3 datatype sort. Bounds obligations
    // are unaffected (they depend only on the index and the array's length,
    // both tracked the same way as a scalar-element array).
    std::unordered_map<std::string_view,
                       std::unordered_map<std::string_view, z3::expr>>
        array_field_vars;

    // Names whose type is F32/F64 in the current scope that the carrier CANNOT
    // model (issue #305 phase F3). This set is the *fail-closed guard* only:
    // it
    // supersedes nothing, but a name is registered here when no `(r, e)` pair
    // exists for it, so predicate lowering reports an explicit float
    // diagnostic
    // instead of an incidental "unknown predicate name".
    std::unordered_set<std::string_view> float_vars;

    // Names whose F32/F64 type the carrier DOES model: name -> `(r, e)`. A
    // float
    // binding whose value the fragment can lower is registered here (and NOT
    // in
    // float_vars), which is what lets a contract/predicate/condition mention
    // it.
    std::unordered_map<std::string_view, FloatTerm> float_terms;

    // Every float term created while lowering the current clause, in creation
    // order. The verifier drains this to raise the per-term
    // magnitude/finiteness
    // obligation (§4.3 step 4, B1): `|r| <= MAX(F)` is proved for every float
    // term that a contract, comparison or return uses, and an unprovable
    // magnitude is a verification failure, never an assumption.
    std::vector<FloatTerm>* float_term_log = nullptr;

    // Extra obligations the float lowering itself discovered and that the
    // verifier must discharge with the ordinary solver path — the §4.3 step-3
    // positive divisor floor `|r_b| − e_b > 0` of a float division, and the
    // §5.2 Int -> float exactness limit of `f32(x)`/`f64(x)`. Each carries its
    // own diagnostic message so the two are never conflated. A SAT answer is a
    // *verification failure* (with a model), not a hard error: the construct
    // is
    // in fragment, its proof obligation just fails.
    std::vector<FloatObligation>* float_extra_obligations = nullptr;

    // Ghost function signatures used to lower predicate calls to uninterpreted
    // function applications. Null when the context is not wired to a verifier
    // (predicate calls are then rejected with a diagnostic).
    const GhostFnTable* ghost_fns = nullptr;

    // Typestate tracking (issues #263 M4). `state_vars` maps a state-tracked
    // binding to its current state-code symbol (an Int constant the verifier
    // rebinds at transitions); `state_codes` maps a declared state name
    // (`Open`) to its integer code, so `state(f) == Open` lowers to an Int
    // equality. Both are empty when the function uses no states.
    std::unordered_map<std::string_view, z3::expr> state_vars;
    std::unordered_map<std::string_view, z3::expr> state_codes;
};

/** @brief Decode a quoted string literal lexeme (escapes \n \t \r \\ \"). */
[[nodiscard]] std::optional<std::string>
     decode_string_literal(std::string_view lexeme,
                                                               std::string&
                                                                    error);

/** @brief Result of lowering: either a z3::expr or a diagnostic on error. */
using LoweringResult = std::variant<z3::expr, curlee::diag::Diagnostic>;

/**
 * @brief A clause lowered for proof (issue #305 §4.3 step 5).
 *
 * `goal` is a *sufficient* condition for the clause to hold at runtime: for an
 * exact `Int`/`Bool` clause it IS the lowered predicate; for a float
 * comparison
 * it is the margin-dominated relation (`r_a + e_a <= r_b − e_b` style) that
 * implies the IEEE relation. `terms` collects every float term the clause
 * depends on, for the per-term magnitude obligation of §4.3 step 4.
 */
struct FloatClauseObligation
{
    z3::expr goal;
    std::vector<FloatTerm> terms;
};

/** @brief Result of proof-lowering a clause. */
using ClauseLoweringResult = std::variant<FloatClauseObligation,
     curlee::diag::Diagnostic>;

/**
 * @brief True when `pred` (or `result`, when `ctx.result_float` is set)
 * mentions
 * a floating-point carrier term — i.e. whether the clause needs the
 * float-aware
 * proof path instead of the exact `Int`/`Bool` one.
 */
[[nodiscard]] bool predicate_mentions_float(const curlee::parser::Pred& pred,
                                            const LoweringContext& ctx);

/**
 * @brief Lower a clause into the sufficient-condition form used to *prove* it.
 *
 * Exact `Int`/`Bool` sub-clauses lower exactly as `lower_predicate` does;
 * float
 * comparisons lower to their §4.3 step-5 margin form and a `==`/`!=` on a
 * computed float is a span-precise hard error, unless the issue #309 opt-in
 * exact path (`CURLEE_VERIFY_FP=1`, see `fp_exact_enabled`) relaxes it to an
 * exact, margin-free obligation.
 */
[[nodiscard]] ClauseLoweringResult lower_predicate_obligation(
    const curlee::parser::Pred& pred, const LoweringContext& ctx);

/* @brief Result of lowering a float operation: a carrier term or a
 * diagnostic. */
using FloatTermLowerResult = std::variant<FloatTerm, curlee::diag::Diagnostic>;

/* @brief Result of lowering a float relation: its branch facts or a
 * diagnostic. */
using FloatFactResult = std::variant<BranchFacts, curlee::diag::Diagnostic>;

/**
 * @brief Lower a float `+`/`-`/`*`/`/` into the §4.3 step-3 carrier.
 *
 * Shared by the predicate path (contracts, refinements) and the expression
 * path
 * (`if`/`while` conditions, float bindings and returns) so the two cannot
 * drift
 * apart. A symbolic product and a non-constant divisor are hard errors.
 */
[[nodiscard]] FloatTermLowerResult float_binary_op(const LoweringContext& ctx,
                                                   curlee::lexer::TokenKind op,
                                                   curlee::source::Span span,
                                                        const FloatTerm& a,
                                                   const FloatTerm& b);

/**
 * @brief The §4.3 step-6 branch facts of a float ordering comparison.
 *
 * `assume` is the margin-widened relation the runtime comparison implies, the
 * only side that may be asserted in a taken branch; `deny` is the mirrored
 * side
 * for the not-taken branch; `prove` is the margin-dominated relation required
 * to
 * *establish* the comparison. The exact un-margined relation never appears
 * (B2).
 */
[[nodiscard]] FloatFactResult float_relation(const LoweringContext& ctx,
                                             curlee::lexer::TokenKind op,
                                             curlee::source::Span span,
                                                  const FloatTerm& a,
                                             const FloatTerm& b);

/**
 * @brief The branch facts of a float `==`/`!=`.
 *
 * Legal only when both operands are exact terms (a parameter or a
 * representable
 * literal, `e == 0`), in which case the result is decided at lowering time. A
 * computed operand has no margin argument and is a span-precise hard error,
 * unless the issue #309 opt-in exact path (`CURLEE_VERIFY_FP=1`, see
 * `fp_exact_enabled`) relaxes it to an exact, margin-free obligation.
 */
[[nodiscard]] FloatFactResult float_equality_facts(const LoweringContext& ctx,
                                                   curlee::lexer::TokenKind op,
                                                   curlee::source::Span span,
                                                        const FloatTerm& a,
                                                   const FloatTerm& b);

/* @brief The largest integer magnitude exactly representable in the format:
 * 2^24 / 2^53. */
[[nodiscard]] z3::expr float_exact_int_limit(z3::context& ctx,
     curlee::types::TypeKind kind);

/**
 * @brief Append `term` to `ctx.float_term_log` (when wired), de-duplicated.
 *
 * A caller that constructs a carrier outside the predicate lowering (the
 * verifier's expression path) must record it so the §4.3 step-4 magnitude
 * obligation covers it.
 */
void record_float_term(const LoweringContext& ctx, const FloatTerm& term);

/* @brief `2^k` as an exact Real numeral; `simplify`-ed so it stays a
 * numeral. */
[[nodiscard]] z3::expr float_pow2(z3::context& ctx, int k);

/** @brief `|x|` as a piecewise-linear Real term (never a new theory). */
[[nodiscard]] z3::expr float_abs(const z3::expr& x);

/* @brief The RNE unit roundoff `u` as an exact rational: 2^-24 (F32) /
 * 2^-53 (F64). */
[[nodiscard]] z3::expr float_unit_roundoff(z3::context& ctx,
     curlee::types::TypeKind kind);

/** @brief The largest finite value `MAX(F)` as an exact rational Real. */
[[nodiscard]] z3::expr float_max_finite(z3::context& ctx,
     curlee::types::TypeKind kind);

/* @brief The smallest positive normal (2^-126 for F32, 2^-1022 for F64) as
 * an exact Real. */
[[nodiscard]] z3::expr float_min_normal(z3::context& ctx,
     curlee::types::TypeKind kind);

/**
 * @brief Truncating integer division: `a / b` rounds toward zero (C11
 * 6.5.5), matching the VM and freestanding C codegen. Z3's own `/` on the
 * Int sort is Euclidean instead (SMT-LIB Ints: `0 <= (a mod b) < |b|` for
 * any `b != 0`, regardless of `b`'s sign), which agrees with truncation
 * only when `a >= 0 && b > 0`. Built from Z3's `/`/`mod` (still the
 * primitive used per branch) with the sign correction C11 requires;
 * derived and checked against native C++ `/` (truncating since C++11)
 * across a broad sign/magnitude table — see the ticket for the identity.
 * `b == 0` is not special-cased here: Z3's own `/` is likewise a total
 * but underspecified function at `b == 0`, matching the pre-existing
 * behavior this function replaces. Shared by the predicate path
 * (contracts, refinements, loop clauses) and the expression path (`if`/
 * `while` conditions, returns, bindings) so the two cannot drift apart.
 */
[[nodiscard]] z3::expr trunc_div(const z3::expr& a, const z3::expr& b);

/**
 * @brief `value >> amount` as floor division, when `amount` is a constant
 * from 0 to 62; nothing for any other amount.
 *
 * Right shift by a constant is an arithmetic shift, which is `floor(value /
 * 2^amount)`. Lowering it that way keeps it in linear integer arithmetic;
 * through Z3's bit-vector conversion the same shift made `curlee check` of a
 * large program run for minutes (issue curlee-retro#64). The two agree for
 * every value that fits a 64-bit `Int`, and the division is also right for
 * an unsigned value above 2^63, which the bit-vector form read as negative.
 * Shared by the predicate path (contracts) and the expression path (bodies)
 * so the two cannot drift apart.
 */
[[nodiscard]] std::optional<z3::expr>
constant_shift_right(const z3::expr& value, const z3::expr& amount);

/**
 * @brief Truncating integer remainder: `a % b` takes the sign of `a` (or
 * is zero), matching the VM and freestanding C codegen (C11 6.5.5:
 * `(a / b) * b + a % b == a`). Built directly from Z3's `mod` rather than
 * `a - b * trunc_div(a, b)`, so lowering `%` never introduces a
 * multiplication of two non-constant terms. Shared with `trunc_div` for
 * the same reason (see its comment).
 */
[[nodiscard]] z3::expr trunc_rem(const z3::expr& a, const z3::expr& b);

/**
 * @brief Lower a decimal float literal lexeme into its `(r, e)` carrier (§4.3
 * step 2).
 *
 * `r` is the *exact* rational value of the decimal text; `e` is the exact
 * rounding residual `|fl(literal) − literal|` in the target format (0 when the
 * value is representable). A non-finite value, a value outside the format's
 * range, and a subnormal-range literal are rejected via `error` (§5.6 M14).
 */
[[nodiscard]] std::optional<FloatTerm>
lower_float_literal(z3::context& ctx, std::string_view lexeme,
                    curlee::types::TypeKind kind, std::string& error);

/**
 * @brief The exact Real numeral for a finite IEEE-754 `double` value.
 *
 * Decomposes the value with `frexp` into an integer mantissa times a power
 * of two — the same exact construction `lower_float_literal` uses for the
 * rounded literal — so the result denotes the binary value exactly,
 * including subnormals (finite by precondition: ingested float payloads
 * reject NaN/Inf at decode, and `-0.0` maps to the numeral `0`). Used to
 * expose an ingested float array's exact values and `[min, max]` bounds to
 * the `(r, e)` carrier.
 */
[[nodiscard]] z3::expr exact_real_from_double(z3::context& ctx, double value);

/* @brief Lower a parsed predicate into a Z3 expression using the given
 * context. */
[[nodiscard]] LoweringResult lower_predicate(const curlee::parser::Pred& pred,
                                             const LoweringContext& ctx);

/**
 * @brief Lower a parsed predicate into an Int Z3 expression.
 *
 * Used for integer-valued clauses such as the `decreases` variant expression
 * in loop contracts. Unlike `lower_predicate`, the predicate must resolve to
 * an Int (not Bool) term.
 */
[[nodiscard]] LoweringResult lower_predicate_int(const curlee::parser::Pred&
     pred,
                                                 const LoweringContext& ctx);

/**
 * @brief Lower a parsed predicate into an Int Z3 expression, naming the
 * clause.
 *
 * Same as `lower_predicate_int` but allows the caller to supply the clause
 * name used in the "… clause must resolve to Int" diagnostic (e.g. "fuel" for
 * static WCET bounds).
 */
[[nodiscard]] LoweringResult lower_predicate_int_named(
    const curlee::parser::Pred& pred, const LoweringContext& ctx,
    std::string_view clause_name);

} // namespace curlee::verification
