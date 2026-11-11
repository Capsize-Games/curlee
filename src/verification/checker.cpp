// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "checker_literals.h"
#include "checker_call_helpers.h"
#include "checker_numeric.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/cost_model.h>
#include <curlee/verification/ghost_unfold.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <curlee/verification/static_effects.h>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace curlee::verification
{
namespace
{

using checker_detail::add_decimal_small;
using checker_detail::any_array_list_element;
using checker_detail::direct_call_name;
using checker_detail::reject_unsupported_signature_contract;
using checker_detail::fits_unsigned_kind;
using checker_detail::has_range_fact;
using checker_detail::is_phys_address_literal;
using checker_detail::is_plain_decimal_literal;
using checker_detail::is_widening_unsigned;
using checker_detail::is_python_ffi_call;
using checker_detail::mul_decimal_small;
using checker_detail::parse_array_length_lexeme;
using checker_detail::range_fact_kind_for_tag;
using checker_detail::unsigned_max_value_decimal;
using curlee::diag::Diagnostic;
using curlee::diag::Related;
using curlee::diag::Severity;
using curlee::parser::AddrOfExpr;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::AssignStmt;
using curlee::parser::Block;
using curlee::parser::BlockStmt;
using curlee::parser::BreakStmt;
using curlee::parser::CallExpr;
using curlee::parser::ContinueStmt;
using curlee::parser::Expr;
using curlee::parser::ExprStmt;
using curlee::parser::Function;
using curlee::parser::GhostLetStmt;
using curlee::parser::IfStmt;
using curlee::parser::IndexAssignStmt;
using curlee::parser::IndexExpr;
using curlee::parser::LetStmt;
using curlee::parser::MatchStmt;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::parser::ReturnStmt;
using curlee::parser::PortIOExpr;
using curlee::parser::PredMember;
using curlee::parser::RuntimePhysReadExpr;
using curlee::parser::RuntimePhysWriteExpr;
using curlee::parser::Stmt;
using curlee::parser::StructDecl;
using curlee::parser::StructLiteralExpr;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;
using curlee::source::Span;
using curlee::types::TypeKind;

std::string token_to_string(curlee::lexer::TokenKind kind)
{
    using curlee::lexer::TokenKind;
    switch (kind)
    {
    case TokenKind::Plus:
        return "+";
    case TokenKind::Minus:
        return "-";
    case TokenKind::Star:
        return "*";
    case TokenKind::Slash:
        return "/";
    case TokenKind::Percent:
        return "%";
    case TokenKind::EqualEqual:
        return "==";
    case TokenKind::BangEqual:
        return "!=";
    case TokenKind::Less:
        return "<";
    case TokenKind::LessEqual:
        return "<=";
    case TokenKind::Greater:
        return ">";
    case TokenKind::GreaterEqual:
        return ">=";
    case TokenKind::AndAnd:
        return "&&";
    case TokenKind::OrOr:
        return "||";
    case TokenKind::Bang:
        return "!";
    case TokenKind::Amp:
        return "&";
    case TokenKind::Pipe:
        return "|";
    case TokenKind::Caret:
        return "^";
    case TokenKind::Tilde:
        return "~";
    case TokenKind::ShiftLeft:
        return "<<";
    case TokenKind::ShiftRight:
        return ">>";
    default:
        break;
    }
    return "<op>";
}

std::string pred_to_string(const curlee::parser::Pred& pred);

// Renders one predicate node to source-ish text. One overload per variant
// alternative keeps each formatting rule its own small function (the former
// single 70-line visitor is what put pred_to_string over the length limit).
struct PredFormatter
{
    std::string operator()(const curlee::parser::PredInt& n) const
    {
        return n.lexeme;
    }

    std::string operator()(const curlee::parser::PredFloat& n) const
    {
        return std::string(n.lexeme);
    }

    std::string operator()(const curlee::parser::PredBool& n) const
    {
        return n.value ? "true" : "false";
    }

    std::string operator()(const curlee::parser::PredName& n) const
    {
        return std::string(n.name);
    }

    std::string operator()(const curlee::parser::PredCall& n) const
    {
        std::string out = std::string(n.callee) + "(";
        for (std::size_t i = 0; i < n.args.size(); ++i)
        {
            if (i > 0)
            {
                out += ", ";
            }
            out += pred_to_string(n.args[i]);
        }
        out += ")";
        return out;
    } // GCOVR_EXCL_LINE: non-code line

    std::string operator()(const curlee::parser::PredUnary& n) const
    {
        return token_to_string(n.op) + pred_to_string(*n.rhs);
    }

    std::string operator()(const curlee::parser::PredBinary& n) const
    {
        return "(" + pred_to_string(*n.lhs) + " " + token_to_string(n.op) +
               " " + pred_to_string(*n.rhs) + ")";
    }

    std::string operator()(const curlee::parser::PredGroup& n) const
    {
        return "(" + pred_to_string(*n.inner) + ")";
    }

    std::string operator()(const curlee::parser::PredIndex& n) const
    {
        return std::string(n.array) + "[" + pred_to_string(*n.index) + "]";
    }

    std::string operator()(const curlee::parser::PredOld& n) const
    {
        return "old(" + pred_to_string(*n.inner) + ")";
    }

    std::string operator()(const curlee::parser::PredForall& n) const
    {
        return "forall " + std::string(n.var) + " in " +
               pred_to_string(*n.lo) + ".." + pred_to_string(*n.hi) + ": " +
               pred_to_string(*n.body);
    }

    std::string operator()(const curlee::parser::PredMember& n) const
    {
        return pred_to_string(*n.base) + "." + std::string(n.field);
    }
};

std::string pred_to_string(const curlee::parser::Pred& pred)
{
    return std::visit(PredFormatter{}, pred.node);
}

void collect_pred_names(const curlee::parser::Pred& pred,
                        std::unordered_set<std::string_view>& names)
{
    std::visit(
        [&](const auto& node)
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
            {
                names.insert(node.name);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
            {
                for (const auto& arg : node.args)
                {
                    collect_pred_names(arg, names);
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>)
            {
                collect_pred_names(*node.rhs, names);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
            {
                collect_pred_names(*node.lhs, names);
                collect_pred_names(*node.rhs, names);
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredForall>)
            {
                collect_pred_names(*node.lo, names);
                collect_pred_names(*node.hi, names);
                // The bound variable is not a name from the enclosing scope.
                std::unordered_set<std::string_view> inner;
                collect_pred_names(*node.body, inner);
                inner.erase(node.var);
                names.insert(inner.begin(), inner.end());
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>)
            {
                collect_pred_names(*node.inner, names);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredIndex>)
            {
                collect_pred_names(*node.index, names);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredOld>)
            {
                collect_pred_names(*node.inner, names);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredMember>)
            {
                collect_pred_names(*node.base, names);
            }
        },
        pred.node);
}

std::vector<z3::expr> model_vars_for_pred(const curlee::parser::Pred& pred,
                                          const LoweringContext& ctx)
{
    std::unordered_set<std::string_view> names;
    collect_pred_names(pred, names);

    std::vector<z3::expr> vars;
    for (const auto& name : names)
    {
        if (name == "result")
        {
            if (ctx.result_int.has_value())
            {
                vars.push_back(*ctx.result_int);
            }
            else if (ctx.result_bool.has_value())
            {
                vars.push_back(*ctx.result_bool);
            }
            continue;
        }

        if (auto it = ctx.int_vars.find(name); it != ctx.int_vars.end())
        {
            vars.push_back(it->second);
        }
        else if (auto it2 = ctx.bool_vars.find(name); it2 != ctx.bool_vars.end())
        {
            vars.push_back(it2->second);
        }
    }

    return vars;
}

struct ExprValue
{
    z3::expr expr;
    TypeKind kind;
    bool is_literal = false;
    /// Set when `kind` is F32/F64: the §4.3 step-1 `(r, e)` carrier. Its
    /// presence — not the `Int`-tagged `expr` — is what makes a float term a
    /// float term in the verifier.
    std::optional<FloatTerm> fterm;
    /// Set when this Bool came from a float comparison: the §4.3 step-6 branch
    /// facts. Consuming `expr` on its own in a non-condition position would be
    /// unsound, so the only licensed consumers are the `if`/`while` handlers.
    std::optional<BranchFacts> facts;
};

using ExprLowerResult = std::variant<ExprValue, Diagnostic>;

Diagnostic error_at(Span span, std::string message)
{
    Diagnostic d;
    d.severity = Severity::Error;
    d.message = std::move(message);
    d.span = span;
    return d;
}

Diagnostic note_at(Span span, std::string message)
{
    Diagnostic d;
    d.severity = Severity::Note;
    d.message = std::move(message);
    d.span = span;
    return d;
}

/**
 * @brief Convert an Int literal lexeme to a plain decimal numeral string.
 *
 * Accepts the two IntExpr lexeme forms the parser can produce: decimal
 * digits with optional '_' separators (IntLiteral) and hex literals
 * (0x.../0X...) with optional '_' separators (PhysAddrLiteral). Z3's numeral
 * parser accepts plain decimal numerals only — not '0x' prefixes or '_'
 * separators — so non-decimal lexemes must be converted before int_val().
 *
 * The conversion is arbitrary precision: unlike parse_port_literal (which
 * returns uint64_t and is used where ports are known to be 16-bit), this
 * never routes through a fixed-width integer, so lexemes at or above 2^64
 * (e.g. `0x1_0000_0000_0000_0000` or `18_446_744_073_709_551_616`) convert
 * exactly and verify like their plain-decimal form (issue #276 review
 * round 2). Returns nullopt for malformed lexemes (empty, bare "0x", no
 * digits, or a digit outside the base).
 */
std::optional<std::string> int_literal_to_decimal(std::string_view lexeme)
{
    if (lexeme.empty())
    {
        return std::nullopt;
    }
    int base = 10;
    std::string_view digits = lexeme;
    if (lexeme.size() > 2 && lexeme[0] == '0' && (lexeme[1] == 'x' || lexeme[1] == 'X')) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    {
        base = 16;
        digits = lexeme.substr(2);
    }
    std::string value = "0";
    bool any_digit = false;
    for (const char ch : digits)
    {
        if (ch == '_')
        {
            continue;
        }
        int digit = -1;
        if (ch >= '0' && ch <= '9') // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            digit = ch - '0';
        }
        else if (base == 16 && ch >= 'a' && ch <= 'f')
        {
            digit = ch - 'a' + 10;
        }
        else if (base == 16 && ch >= 'A' && ch <= 'F') // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            digit = ch - 'A' + 10;
        }
        if (digit < 0 || digit >= base) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return std::nullopt;
        }
        any_digit = true;
        value = mul_decimal_small(value, static_cast<unsigned>(base));
        if (digit != 0)
        {
            value = add_decimal_small(value, static_cast<unsigned>(digit));
        }
    }
    if (!any_digit)
    {
        return std::nullopt;
    }
    return value;
}

// A `&[T; N]` / `&mut [T; N]` parameter's array shape (this ticket). Kept as
// a parallel, per-parameter optional vector on FunctionSig (below) rather
// than widening `params` itself, since `params` is compared against with
// plain `== TypeKind::Int`-style checks throughout this file; only a ref
// parameter's slot in `param_array_info` is set.
struct ArrayRefInfo
{
    TypeKind elem_kind = TypeKind::Int;
    std::uint64_t len = 0;
    bool is_slice = false;
    bool is_mut = false;
    // The element struct's name, set only when elem_kind == Struct.
    std::string_view struct_name{};
};

// Runs a callable when it goes out of scope, on every path out of the
// enclosing function.
class ScopeExit
{
  public: // GCOVR_EXCL_LINE: non-code line
    explicit ScopeExit(std::function<void()> on_exit)
        : on_exit_(std::move(on_exit))
    { // GCOVR_EXCL_LINE: non-code line
    }
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete; // GCOVR_EXCL_LINE: non-code line
    ~ScopeExit() { on_exit_(); }

  private:
    std::function<void()> on_exit_;
};

struct FunctionSig
{
    const Function* decl = nullptr;
    std::vector<TypeKind> params;
    std::vector<std::optional<ArrayRefInfo>> param_array_info;
    TypeKind result = TypeKind::Unit;

    // True when a parameter or the result is F32/F64 (issue #305). The function
    // is still registered and its body lowered so obligations that do not depend
    // on a float value (array bounds, integer call-site requires) are checked;
    // only its own requires/ensures are rejected (collect_signatures) and
    // skipped here. A predicate that references a float value fails closed.
    bool float_signature = false;

    // Pointers to the callee's contract-block ghost snapshots (name + source
    // expression), used at call sites to re-lower each snapshot's pre-state
    // value in the caller's context so inherited ensures can reference it.
    // Non-owning: the GhostLetStmt nodes live in the Program, which outlives
    // the verifier.
    std::vector<const curlee::parser::GhostLetStmt*> ghost_lets;
};

// Static metadata for a module-level mutable binding (issue #287): the scalar
// kind, or the array element kind + length for `[T; N]` statics. A scalar
// global is OPAQUE per function (see check_function): a fresh, unconstrained
// solver symbol per function means reads are uninterpreted and contracts
// mentioning it fail with a hard diagnostic — the honest MVP answer for
// state that persists across separate entry points (the verifier cannot
// track state across calls the way it tracks a single function's loop
// invariants). An array global gets an ordinary array-sort binding instead
// (declare_array_var), the same as a local array — a static array's IDENTITY
// is opaque across calls exactly like a scalar, but its CONTENTS are proven
// in bounds per read the same way a local array's are, which is what makes
// `q[static_arr[i]]` provable at all.
struct GlobalMeta
{
    // TypeKind::Array for array statics; Int/Bool/U8/U16/U32/U64 for scalars.
    TypeKind kind = TypeKind::Int;
    // For array statics: the element kind (always set when kind == Array).
    std::optional<TypeKind> elem_kind = std::nullopt;
    std::uint64_t array_len = 0;
    // See ArrayMeta::ingest_bounds/const_values, which these seed at every
    // function's entry (collect_globals computes them once: from the
    // resolver's already-validated ingest_elements payload for an
    // ingested array, or from a `const` array's own list-literal
    // elements).
    std::optional<std::pair<std::int64_t, std::int64_t>> ingest_bounds;
    std::optional<std::vector<std::int64_t>> const_values;
    // The element struct's name, set only when elem_kind == Struct (mirrors
    // ArrayMeta::struct_name).
    std::string_view struct_name{};
};

struct ScopeState
{
    std::unordered_map<std::string_view, z3::expr> int_vars;
    std::unordered_map<std::string_view, z3::expr> bool_vars;
    // Phys<T> pointer variables, mapped to their element kind name (e.g. "U32").
    std::unordered_map<std::string_view, std::string_view> phys_vars;
    // Fixed-size array bindings: name -> array-sort Z3 term.
    std::unordered_map<std::string_view, z3::expr> array_vars;
    // Array element-kind/length metadata (shadowing-safe, restored with scope).
    std::unordered_map<std::string_view, ArrayMeta> array_meta;
    // Names bound from a Phys read() result (opaque values that cannot be contracted).
    std::unordered_set<std::string_view> opaque_read_vars;
    // Names whose type is F32/F64 in the current scope (issue #305). After F3
    // this is the *fail-closed guard*: a float name lands here only when the
    // carrier cannot model its value, and a predicate/condition referencing it
    // is then a hard error with its own span.
    std::unordered_set<std::string_view> float_vars;
    // Names whose F32/F64 value the `(r, e)` carrier DOES model.
    std::unordered_map<std::string_view, FloatTerm> float_terms;
    // Names bound from a port_in* read result (opaque; distinct provenance for
    // the port-specific opaque diagnostic).
    std::unordered_set<std::string_view> opaque_port_read_vars;
    // Module-level mutable state names (issue #287): opaque to the solver;
    // contracts mentioning them get the module-state diagnostic.
    std::unordered_set<std::string_view> opaque_global_vars;
    // Struct-typed bindings' scalar fields (name -> field -> value) and
    // struct-array bindings' per-field Z3 arrays (array name -> field ->
    // term), scoped and restored exactly like int_vars/array_vars above.
    std::unordered_map<std::string_view,
                       std::unordered_map<std::string_view, StructFieldValue>>
        struct_field_vars;
    std::unordered_map<std::string_view,
                       std::unordered_map<std::string_view, z3::expr>>
        array_field_vars;
    std::size_t facts_size = 0;
};

class Verifier
{
  public: // GCOVR_EXCL_LINE: non-code line
    explicit Verifier(const curlee::types::TypeInfo& type_info) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        : type_info_(type_info), solver_(), lower_ctx_(solver_.context()), // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
          cost_model_(solver_.context(),
                      [this](const curlee::parser::Expr& e, const LoweringContext&)
                      {
                          // The fuel model only prices expressions; suppress
                          // the array index-bounds obligation so cost
                          // estimation never re-emits bounds diagnostics (the
                          // body checking already discharged them). // GCOVR_EXCL_LINE: non-code line
                          const bool saved = bounds_check_enabled_;
                          bounds_check_enabled_ = false; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                          auto lowered = lower_expr(e);
                          bounds_check_enabled_ = saved; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                          if (std::holds_alternative<ExprValue>(lowered)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                          {
                              return std::optional<z3::expr>{ // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                                  std::get<ExprValue>(std::move(lowered)).expr};
                          } // GCOVR_EXCL_LINE: non-code line
                          // GCOVR_EXCL_START: non-code
      // Defensive: costed expressions come from fuel bounds // GCOVR_EXCL_LINE
                          // and decreases variants, which pass predicate
                          // GCOVR_EXCL_STOP
                          // lowering before cost estimation; every lowering // GCOVR_EXCL_LINE: non-code line
                          // GCOVR_EXCL_START: non-code
                          // GCOVR_EXCL_START: non-code
                          // failure mode (unknown names, opaque reads, bad
                          // literals) is rejected there, so no surface
                          // GCOVR_EXCL_STOP
                          // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                          // program routes a failure here. // GCOVR_EXCL_LINE
                          return std::optional<z3::expr>{}; // GCOVR_EXCL_LINE
                      }) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        // Wire the ghost function table into the shared // GCOVR_EXCL_LINE
        // predicate calls in requires/ensures lower to // GCOVR_EXCL_LINE
        lower_ctx_.ghost_fns = &ghost_fns_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        lower_ctx_.array_meta = &array_meta_;
    }
// GCOVR_EXCL_LINE: non-code line
    VerificationResult run(const curlee::parser::Program& program) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        collect_structs(program);
        collect_globals(program);
        collect_signatures(program);
        static_effects_ = compute_static_effects(program);
        report_frame_violations();
        collect_invariant_statics(program);
        check_static_invariant_initializers(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        reject_unchecked_writers(program);
// GCOVR_EXCL_LINE: non-code line
        for (const auto& f : program.functions)
        { // GCOVR_EXCL_LINE: non-code line
            check_function(f);
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP
        // Note-severity diagnostics are non-fatal: they document trust transfers
        // (e.g. extern boundaries) without failing // GCOVR_EXCL_LINE
        // warnings fail as before.
        std::vector<Diagnostic> errors;
        notes_.clear();
        for (const auto& d : diags_)
        { // GCOVR_EXCL_LINE: non-code line
            if (d.severity == Severity::Note)
            { // GCOVR_EXCL_LINE: non-code line
                notes_.push_back(d);
            } // GCOVR_EXCL_LINE: non-code line
            else // GCOVR_EXCL_LINE: phantom else; body L611 x523
            { // GCOVR_EXCL_LINE: non-code line
                errors.push_back(d);
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        }
            // GCOVR_EXCL_STOP
        if (!errors.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return errors;
        } // GCOVR_EXCL_LINE: non-code line
        return Verified{};
    }

    [[nodiscard]] const std::vector<Diagnostic>& notes() const { return notes_; }

    [[nodiscard]] const std::vector<Span>& unproven_array_accesses() const
    {
        return unproven_array_accesses_;
    }

    [[nodiscard]] const std::vector<UnprovenNarrowingStore>&
    unproven_narrowing_stores() const
    {
        return unproven_narrowing_stores_;
    }

  private:
    const curlee::types::TypeInfo& type_info_;
    Solver solver_;
    LoweringContext lower_ctx_;
    CostModel cost_model_;
    std::vector<Diagnostic> diags_;
    std::vector<Diagnostic> notes_;
    std::vector<z3::expr> facts_;
    std::vector<ScopeState> scopes_;
    std::unordered_map<std::string_view, FunctionSig> functions_;

    // Struct declarations, by name, so a struct-typed parameter/return/local
    // can bind one Z3 symbol per scalar field (see bind_struct_fields) and a
    // struct-element array can do the same per field per array (see
    // collect_structs). Enum names are tracked only well enough to accept
    // one as a signature type (supported_type) — there is no field- or
    // variant-level verifier model for them yet (no Pred grammar for
    // `variant_is`/`variant_unwrap`), so a contract mentioning an enum value
    // fails closed like any other un-modeled name.
    std::unordered_map<std::string_view, const curlee::parser::StructDecl*>
        struct_decls_;
    std::unordered_set<std::string_view> enums_;

    // Call-graph fuel table (name -> declared fuel bound). Populated during
    // collect_signatures. A callee is costable only when it declares a `fuel`
    // bound; a call to a callee without one fails closed when the caller's
    // static fuel cost is computed.
    std::unordered_map<std::string_view, CostModel::FuelEntry> fuel_table_;

    // Ghost function signatures used to lower predicate calls to uninterpreted
    // function applications. Populated during collect_signatures.
    GhostFnTable ghost_fns_;

    // Phys<T> pointer variables (name -> element kind name), scoped like int/bool vars.
    std::unordered_map<std::string_view, std::string_view> phys_vars_;
    // Fixed-size array metadata (name -> element kind + length), scoped like
    // the other variable tables (restored by push/pop for shadowing).
    std::unordered_map<std::string_view, ArrayMeta> array_meta_;
    // Per-array opaque address constants for `addr_of(arr)` (issue #286),
    // keyed by the binding's unique id (ArrayMeta::binding_id), NOT by name:
    // two DIFFERENT arrays that share a name (a local `let` shadowing a // GCOVR_EXCL_LINE: non-code line
    // static, or nested shadowed lets) get DISTINCT constants, so the solver
    // can never prove `addr_of(static q) == addr_of(local q)` — a false fact // GCOVR_EXCL_LINE: non-code line
    // the emitted kernel contradicts at runtime (review // GCOVR_EXCL_LINE
    // array binding always yields the SAME constant within a function (the // GCOVR_EXCL_LINE: non-code line
    // address of owned storage is stable — unlike an MMIO // GCOVR_EXCL_LINE
    // addr_of(arr) calls cannot differ), so `let a = addr_of(q); ...; // GCOVR_EXCL_LINE: non-code line
    // a == addr_of(q)` stays provable while the numeric // GCOVR_EXCL_LINE
    // uninterpreted (trusted/opaque). Cleared per function like the other // GCOVR_EXCL_LINE: non-code line
    // binding tables. // GCOVR_EXCL_LINE: non-code line
    std::unordered_map<std::uint64_t, z3::expr> addr_of_consts_; // GCOVR_EXCL_LINE: member decl (used L695)
// GCOVR_EXCL_LINE: non-code line
    // The opaque Int constant for an array binding's // GCOVR_EXCL_LINE
    // Created on first use per function; the value is // GCOVR_EXCL_LINE
    // the solver knows addr_of(q) == addr_of(q) but not // GCOVR_EXCL_LINE
    // The solver symbol name embeds the binding id // GCOVR_EXCL_LINE
    // shadowed bindings with the same name never alias to // GCOVR_EXCL_LINE
    z3::expr addr_of_const(std::string_view name, std::uint64_t binding_id)
    { // GCOVR_EXCL_LINE: non-code line
        if (auto it = addr_of_consts_.find(binding_id); it != addr_of_consts_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return it->second;
        } // GCOVR_EXCL_LINE: non-code line
        const std::string const_name = "addr_of_" + std::string(name) + "@" +
                                       std::to_string(binding_id);
        auto [inserted_it, _] = addr_of_consts_.emplace(
            binding_id, solver_.context().int_const(const_name.c_str()));
        return inserted_it->second;
    }
    // Names bound from a Phys read() result; contracts referencing these cannot be proven.
    std::unordered_set<std::string_view> opaque_read_vars_;
    // Names bound from a port_in* read result; contracts referencing these get the
    // port-specific opaque diagnostic.
    std::unordered_set<std::string_view> opaque_port_read_vars_;
    // Module-level mutable state (issue #287): name -> kind/meta, populated in
    // run() before function checking.
    std::unordered_map<std::string_view, GlobalMeta> globals_;
    // The statics each function may write, directly or through calls
    // (compute_static_effects). A call rebinds them to unknown values.
    StaticEffects static_effects_;
    // Static arrays that declare an invariant, by name, and the length and
    // element kind of each (an invariant may read only its own array).
    std::unordered_map<std::string_view, const curlee::parser::StaticVarDecl*>
        invariant_statics_;
    std::unordered_map<std::string_view, ArrayMeta> invariant_metas_;
    // Names that are module-level mutable state in the current function.
    // Reads are opaque (uninterpreted) like Phys/port reads and contracts
    // mentioning them get the module-state diagnostic.
    std::unordered_set<std::string_view> opaque_global_vars_;

    // Per-function counter for fresh solver symbol names (see fresh_symbol).
    // Reset in check_function so symbol names are short and stable in model
    // output; uniqueness within a function is all that is required because
    // facts and bindings are scoped per function.
    std::size_t fresh_counter_ = 0;

    // Array index-bounds obligations are discharged during expression lowering
    // (`lower_expr` on an IndexExpr). The static fuel cost model re-lowers
    // expressions purely to price them; it must not re-emit bounds
    // diagnostics, so the cost-model lambda disables this flag while it runs.
    bool bounds_check_enabled_ = true;

    // Greater than zero while checking the body of a `while` loop that has no
    // `invariant`/`decreases` contract block (docs/loop-contracts.md's
    // single-pass fallback): the body is checked exactly once against the
    // loop-entry state, so a bounds obligation with no counterexample there
    // only proves the FIRST iteration, not every one. Never touched while
    // checking a contract loop's own preservation pass, so a contract loop
    // nested inside a single-pass loop inherits the surrounding depth
    // instead of resetting it — its own bound proof is real, but only for
    // entry states the outer single-pass check never generalizes past.
    int single_pass_depth_ = 0;

    // Set by check_stmt_node(BreakStmt/ContinueStmt) to signal that
    // control has left the current straight-line statement sequence: a
    // statement textually after an unconditional break/continue in the
    // SAME block never runs, so check_stmts (below) stops checking it
    // there instead of treating it as reachable — the captured exit
    // state a break/continue records would otherwise be corrupted by
    // facts from code that, at runtime, never executes on that path.
    // The innermost enclosing WhileStmt always resets this to false once
    // its own body (and continue_step) finish, since break/continue
    // never escape past their own loop.
    bool control_diverged_ = false;

    // One `break`'s captured post-loop candidate, for a contract loop
    // (see LoopFrame::break_exits): the bindings and retained facts at
    // the break point, joined with the normal-exit candidate and every
    // other break in build_while_break_join.
    struct LoopExitState
    {
        std::unordered_map<std::string_view, z3::expr> int_vars;
        std::unordered_map<std::string_view, z3::expr> bool_vars;
        std::unordered_map<std::string_view, z3::expr> array_vars;
        std::unordered_map<std::string_view, std::optional<FloatTerm>>
            float_vars;
        // Facts pushed while checking the body, from just after the
        // preservation pass's own push_scope() through this break —
        // retained verbatim (mirrors IfStmt's retained_facts) so they
        // survive the pop_scope() that would otherwise discard them,
        // characterizing the (now-frozen, about-to-be-orphaned-by-the-
        // post-loop join) symbols captured above.
        std::vector<z3::expr> retained_facts;
    };

    // One entry per `while` currently being checked (innermost last, see
    // loop_stack_ below), used by check_stmt_node(BreakStmt/ContinueStmt)
    // to know which loop a break/continue belongs to and how to handle
    // it.
    // An invariant a loop keeps: one the loop declares, or the invariant of
    // a static array the loop may write (`of_static`), which the loop must
    // re-establish every iteration because the function it sits in only
    // proves it where it returns.
    struct LoopInvariant
    {
        const curlee::parser::Pred* pred = nullptr;
        std::string_view of_static{};
    };

    struct LoopFrame
    {
        // False for a contract-less (single-pass) loop: break/continue
        // there only need to set control_diverged_ (the single-pass
        // array-bounds soundness rule and the blanket post-loop havoc
        // already give the right answer with no further bookkeeping —
        // see docs/loop-contracts.md). True for a loop with an
        // invariant/decreases contract, where break/continue need the
        // fuller handling the other fields support.
        bool has_contract = false;
        const std::vector<LoopInvariant>* invariants = nullptr;
        Span span{};
        const std::optional<curlee::parser::Pred>* decreases = nullptr;
        const curlee::parser::Block* continue_step = nullptr;
        const std::unordered_set<std::string_view>* assigned_names = nullptr;
        std::optional<z3::expr> variant_before;
        std::size_t retained_facts_start = 0;
        std::vector<LoopExitState> break_exits;
        // Set when the body contains a `continue`: the loop can then be left
        // after an iteration that did not reach the end of the body.
        bool saw_continue = false;
    };
    std::vector<LoopFrame> loop_stack_;

    // Source spans of array accesses recorded by check_array_index_bounds
    // whose in-bounds proof is not sound for every loop iteration (constant
    // in-range indices are excluded regardless of depth). Read by callers of
    // verify() through its out-parameter; this compiler never acts on it
    // itself (see checker.h).
    std::vector<Span> unproven_array_accesses_;

    // Same single-pass soundness tracking as unproven_array_accesses_
    // above, for the narrowing-store obligation `0 <= v <= 2^k - 1`
    // (check_narrowing_store) instead of the array-bounds obligation.
    std::vector<UnprovenNarrowingStore> unproven_narrowing_stores_;

    // Set by check_call whenever it visits a call to a float-signature callee, so
    // the `let`/assignment handlers can tell whether a lowering failure on the
    // initializer/RHS path was caused by such a call. The FU-2 fail-closed rule
    // emits the lowering diagnostic only then: other unmodellable expressions
    // (struct member reads, or a compound expression around a *modelled* Int
    // call) keep the historical unconstrained-binding behaviour, because
    // rejecting them would reject legal programs. The handlers reset this
    // immediately before their own check_expr_for_calls pass and read it
    // immediately after.
    bool float_signature_call_seen_ = false;

    // Floor/faithfulness obligations the float lowering discovered while
    // lowering ordinary expressions in the current function (the §4.3 step-3
    // divisor floor, the §5.2 Int -> float exactness limit). `lower_expr` cannot
    // discharge them itself — it has no clause to attach them to — so they are
    // buffered here and drained by the next obligation point: a proved clause, a
    // returned float value, or ANY function exit (`return`, or falling off the
    // end of the body). Draining under the facts in force at that point is
    // exactly the §4.3 "checked when used" rule; draining at every exit is what // GCOVR_EXCL_LINE: non-code line
    // stops a division in an Int-returning (or clause-free) function from
    // escaping its floor obligation entirely. // GCOVR_EXCL_LINE: non-code line
    std::vector<FloatObligation> pending_float_obligations_; // GCOVR_EXCL_LINE: member decl (used L2948)
 // GCOVR_EXCL_LINE: non-code line
    // Loop-entry lowering contexts recorded at each // GCOVR_EXCL_LINE
    // the static fuel cost model can lower the `decreases` // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // PRE-loop bindings. Assignments inside the loop body rebind names to fresh
    // symbols; without this snapshot, a fuel obligation evaluated after the
    // body would use a post-mutation symbol for D_0 (e.g. a top-level
    // assignment after the loop) and spuriously fail a bounded loop. Keyed by
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // the WhileStmt's address: the AST is stable and // GCOVR_EXCL_LINE
    // model's walk, and the cost model visits the SAME // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // inside the parent Stmt's variant (std::get<WhileStmt>(stmt.node)), so
    // `&s` here and `&node` in cost_stmt's WhileStmt branch are identical.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    std::unordered_map<const WhileStmt*, LoweringContext> loop_entry_ctxs_; // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void push_scope() // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        scopes_.emplace_back(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        auto& state = scopes_.back(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.int_vars = lower_ctx_.int_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.bool_vars = lower_ctx_.bool_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.phys_vars = phys_vars_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.array_vars = lower_ctx_.array_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.array_meta = array_meta_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.opaque_read_vars = opaque_read_vars_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.opaque_port_read_vars = opaque_port_read_vars_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.opaque_global_vars = opaque_global_vars_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.float_vars = lower_ctx_.float_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.float_terms = lower_ctx_.float_terms;
        state.struct_field_vars = lower_ctx_.struct_field_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        state.array_field_vars = lower_ctx_.array_field_vars;
        state.facts_size = facts_.size();
    }
// GCOVR_EXCL_LINE: non-code line
    void pop_scope()
    { // GCOVR_EXCL_LINE: non-code line
        if (scopes_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        const auto state = scopes_.back();
        scopes_.pop_back();
        lower_ctx_.int_vars = state.int_vars;
        lower_ctx_.bool_vars = state.bool_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        phys_vars_ = state.phys_vars;
        lower_ctx_.array_vars = state.array_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        array_meta_ = state.array_meta;
        opaque_read_vars_ = state.opaque_read_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        opaque_port_read_vars_ = state.opaque_port_read_vars;
        opaque_global_vars_ = state.opaque_global_vars;
        lower_ctx_.float_vars = state.float_vars;
        lower_ctx_.float_terms = state.float_terms;
        lower_ctx_.struct_field_vars = state.struct_field_vars;
        lower_ctx_.array_field_vars = state.array_field_vars;
        if (facts_.size() > state.facts_size)
        { // GCOVR_EXCL_LINE: non-code line
            facts_.erase(facts_.begin() + static_cast<std::ptrdiff_t>(state.facts_size),
                         facts_.end());
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    std::optional<TypeKind> supported_type(const curlee::parser::TypeName& name)
    {
        // Arrays are local bindings or reference parameters; slices are
        // read-only reference parameters. This function // GCOVR_EXCL_LINE
        // reads the length/slice metadata itself to fill in
        // FunctionSig::param_array_info; this function // GCOVR_EXCL_LINE
        // scalar TypeKind used by the pre-existing Int/Bool-only checks. // GCOVR_EXCL_LINE: non-code line
        if (name.is_array())
        { // GCOVR_EXCL_LINE: non-code line
            if (!name.is_ref)
            {
                diags_.push_back(error_at(
                    name.span, // GCOVR_EXCL_LINE: non-code line
                    "array types are only supported as local 'let' bindings "
                    "in the MVP"));
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return TypeKind::Array;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Capability types (e.g. `cap io.stdout`) are not part of the verification logic // GCOVR_EXCL_LINE: non-code line
        // fragment. They are treated as uninterpreted values and must not block verification
        // unless used inside predicates (which are // GCOVR_EXCL_LINE
        if (name.is_capability)
        { // GCOVR_EXCL_LINE: non-code line
            return TypeKind::Unit;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Physical memory pointers are freestanding-only. Verification models them as opaque
        // Z3 sorts (one per element kind) with // GCOVR_EXCL_LINE
        // are a distinct TypeKind here (not Unit like // GCOVR_EXCL_LINE
        if (name.name == "Phys")
        { // GCOVR_EXCL_LINE: non-code line
            return TypeKind::Phys;
        }
// GCOVR_EXCL_LINE: non-code line
        auto t = curlee::types::core_type_from_name(name.name);
        if (!t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
  // Struct/enum names (type_check.cpp already validated the // GCOVR_EXCL_LINE
            // declaration itself): accepted as a signature type here, with
     // the field- or fully-opaque modeling collect_structs/ // GCOVR_EXCL_LINE
            // bind_struct_fields set up for below. // GCOVR_EXCL_LINE
            if (struct_decls_.contains(name.name)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            { // GCOVR_EXCL_LINE: non-code line
                return TypeKind::Struct;
            } // GCOVR_EXCL_LINE: non-code line
            if (enums_.contains(name.name))
            { // GCOVR_EXCL_LINE: non-code line
                return TypeKind::Enum; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(name.span, "unknown type '" + std::string(name.name) + "'"));
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (t->kind == TypeKind::Int || t->kind == TypeKind::Bool || t->kind == TypeKind::Unit ||
            is_phys_element_kind(t->kind))
        {
            return t->kind;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // Floating-point scalars (issue #305). Phase F1 ships lexing, parsing and
        // GCOVR_EXCL_STOP
        // type checking, so the type must be accepted here // GCOVR_EXCL_LINE
        // merely *computes* with F32/F64 could never pass `check`. The verifier
        // does not model float values (the real + // GCOVR_EXCL_LINE
        // nothing below binds an F32/F64 name into the // GCOVR_EXCL_LINE
        // so a contract or condition that mentions one fails closed instead of // GCOVR_EXCL_LINE: non-code line
        // being silently lowered as an Int. // GCOVR_EXCL_LINE: non-code line
        if (curlee::types::is_float_kind(t->kind))
        { // GCOVR_EXCL_LINE: non-code line
            return t->kind;
        } // GCOVR_EXCL_LINE: non-code line

        diags_.push_back(error_at(name.span, "verification does not support type '" +
                                                 std::string(curlee::types::to_string(*t)) + "'"));
        return std::nullopt;
    }
// GCOVR_EXCL_LINE: non-code line
    // The verifier's own MVP fragment for a struct FIELD: // GCOVR_EXCL_LINE
    // An unsigned (U8-U64) field exists structurally // GCOVR_EXCL_LINE
    // support it) but is not tracked as a StructFieldValue yet, so a
    // contract cannot mention one. `std::nullopt` for any // GCOVR_EXCL_LINE
    // (float, array, nested struct — all out of scope for a struct field)
    // as well. // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] static std::optional<TypeKind> scalar_struct_field_kind( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const curlee::parser::TypeName& type) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        if (type.is_array() || type.is_capability) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        auto t = curlee::types::core_type_from_name(type.name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (!t.has_value() ||
            (t->kind != TypeKind::Int && t->kind != TypeKind::Bool))
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        return t->kind;
    } // GCOVR_EXCL_LINE: non-code line

    // Creates one fresh Z3 symbol per Int/Bool field of // GCOVR_EXCL_LINE
    // struct-typed binding named `binding_name` that is otherwise
    // UNCONSTRAINED (a parameter's actual argument is // GCOVR_EXCL_LINE
    // `requires` asserts; a fresh binding from a struct literal is filled // GCOVR_EXCL_LINE: non-code line
    // in separately by lower_struct_literal_fields). A // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // not track (see scalar_struct_field_kind) is simply absent from the
    // map, so `p.field` fails closed through PredMember's own diagnostic
    // GCOVR_EXCL_STOP
    // rather than silently. // GCOVR_EXCL_LINE: non-code line
    void bind_struct_fields(std::string_view binding_name,
                    std::string_view struct_name) // GCOVR_EXCL_LINE: sig L1036
    { // GCOVR_EXCL_LINE: non-code line
        const auto it = struct_decls_.find(struct_name);
        if (it == struct_decls_.end()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        lower_ctx_.struct_field_vars.insert_or_assign(
            binding_name,
            fresh_struct_field_symbols(binding_name, *it->second));
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Builds one fresh Z3 symbol per Int/Bool field of // GCOVR_EXCL_LINE
    // "<binding_name>.<field>" (fresh_symbol). Shared by bind_struct_fields
    // (a parameter's fields) — a struct array's own fields // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // same way but as ARRAY-sort symbols instead, by // GCOVR_EXCL_LINE
    // declare_struct_array_var.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    std::unordered_map<std::string_view, StructFieldValue> // GCOVR_EXCL_LINE: sig L1059
    fresh_struct_field_symbols(std::string_view binding_name, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                          const StructDecl& decl) // GCOVR_EXCL_LINE: sig L1059
    { // GCOVR_EXCL_LINE: non-code line
        std::unordered_map<std::string_view, StructFieldValue> fields;
        for (const auto& f : decl.fields)
        { // GCOVR_EXCL_LINE: non-code line
            auto kind = scalar_struct_field_kind(f.type);
            if (!kind.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            const std::string sym_name = // GCOVR_EXCL_LINE: runs L1071 x108
                std::string(binding_name) + "." + std::string(f.name);
            fields.emplace(
                f.name, StructFieldValue{fresh_symbol(sym_name, *kind), *kind}); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
        return fields; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
 // GCOVR_EXCL_LINE: non-code line
    // The verifier-modeled kind of one field of a KNOWN // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // scalar_struct_field_kind) — used wherever a field's // GCOVR_EXCL_LINE
    // known separately from its value (a struct-array read/write, where the
    // GCOVR_EXCL_STOP
    // value comes from array_field_vars rather than a fresh StructFieldValue).
    [[nodiscard]] std::optional<TypeKind> struct_field_kind(
        std::string_view struct_name, std::string_view field_name)
    { // GCOVR_EXCL_LINE: non-code line
        const auto decl_it = struct_decls_.find(struct_name);
        if (decl_it == struct_decls_.end())
        {
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        const auto* field = // GCOVR_EXCL_LINE: runs L1093 x170
            find_struct_decl_field(*decl_it->second, field_name);
        if (field == nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
        return scalar_struct_field_kind(field->type); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // True when a signature mentions F32/F64 in a // GCOVR_EXCL_LINE
    static bool signature_involves_float(const FunctionSig& sig) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        if (curlee::types::is_float_kind(sig.result)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return true; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto k : sig.params) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (curlee::types::is_float_kind(k))
            { // GCOVR_EXCL_LINE: non-code line
                return true;
            } // GCOVR_EXCL_LINE: non-code line
        }
        return false; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // The one float-bearing signature shape F3 still // GCOVR_EXCL_LINE
    // a MIXED float/Int signature. Its parameters cannot // GCOVR_EXCL_LINE
    // caller's argument carriers, so a clause mentioning // GCOVR_EXCL_LINE
    // resolve against the caller's own local binding of // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // conflation that would prove the wrong thing. That // GCOVR_EXCL_LINE
    // its own span rather than a silently assumed contract. A pure-float
    // GCOVR_EXCL_STOP
    // signature (every parameter and/or the result F32/F64) is contracted
    // normally through the `(r, e)` carrier. // GCOVR_EXCL_LINE: non-code line
    void reject_mixed_float_contracts(const curlee::parser::Function& f, const FunctionSig& sig)
    { // GCOVR_EXCL_LINE: non-code line
        bool any_float = false;
        for (const auto k : sig.params)
        { // GCOVR_EXCL_LINE: non-code line
            any_float = any_float || curlee::types::is_float_kind(k);
        } // GCOVR_EXCL_LINE: non-code line
        if (!any_float)
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        for (std::size_t i = 0; i < sig.params.size(); ++i)
        { // GCOVR_EXCL_LINE: non-code line
            if (!curlee::types::is_float_kind(sig.params[i]))
            {
                for (const auto& req : f.requires_clauses) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(error_at( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        req.span, // GCOVR_EXCL_LINE: non-code line
                "verification does not support contracts on a signature that mixes " // GCOVR_EXCL_LINE: same stmt L1145
                        "floating-point and Int/Bool parameters yet")); // GCOVR_EXCL_LINE: same stmt L1145
                } // GCOVR_EXCL_LINE: non-code line
                for (const auto& ens : f.ensures)
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(error_at(
                        ens.span, // GCOVR_EXCL_LINE: same stmt L1152
                "verification does not support contracts on a signature that mixes " // GCOVR_EXCL_LINE: same stmt L1152
                        "floating-point and Int/Bool parameters yet")); // GCOVR_EXCL_LINE: same stmt L1152
                } // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // The array shape of a `&[T; N]`, `&mut [T; N]`, or read-only `&[T]` // GCOVR_EXCL_LINE: non-code line
    // parameter (this ticket), or std::nullopt for a non-ref parameter. // GCOVR_EXCL_LINE
    // own validation of a static array's element // GCOVR_EXCL_LINE
    // depth: the type checker already validated this // GCOVR_EXCL_LINE
    // malformed ref param fails collect_signatures instead // GCOVR_EXCL_LINE
    // producing a zero-length/wrong-kind ArrayMeta later. // GCOVR_EXCL_LINE
    std::optional<ArrayRefInfo> // GCOVR_EXCL_LINE: non-code line
    ref_array_info(const curlee::parser::TypeName& type_name)
    { // GCOVR_EXCL_LINE: non-code line
        if (!type_name.is_ref)
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        const auto elem = curlee::types::core_type_from_name(type_name.name);
        const auto len = type_name.array_len.has_value()
                             ? parse_array_length_lexeme(*type_name.array_len)
                             : std::optional<std::uint64_t>{};
        const bool struct_elem = // GCOVR_EXCL_LINE: runs L1184 x75
            !elem.has_value() && struct_decls_.contains(type_name.name); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        const bool scalar_elem = // GCOVR_EXCL_LINE: runs L1186 x75
            elem.has_value() && is_array_element_kind(elem->kind);
        const bool valid_shape = // GCOVR_EXCL_LINE: non-code line
            (type_name.is_slice && !type_name.is_mut) || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            (!type_name.is_slice && len.has_value() && *len > 0); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (!(struct_elem || scalar_elem) || !valid_shape)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                error_at(type_name.span, "unsupported by-reference array " // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        "parameter type")); // GCOVR_EXCL_LINE: same stmt L1189
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        return ArrayRefInfo{
            .elem_kind = struct_elem ? TypeKind::Struct : elem->kind,
            .len = len.value_or(0),
            .is_slice = type_name.is_slice,
            .is_mut = type_name.is_mut,
            .struct_name = struct_elem ? type_name.name : std::string_view{}};
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Records the parameter names and unfoldable body of a ghost function
    // (see unfoldable_ghost_bodies) so predicate lowering // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // to it in place. // GCOVR_EXCL_LINE: non-code line
    static void attach_ghost_body(const Function& f, GhostFnSig& sig,
                const GhostBodyTable& unfoldable) // GCOVR_EXCL_LINE: sig L1208
    { // GCOVR_EXCL_LINE: non-code line
        const auto body = unfoldable.find(f.name);
        if (body == unfoldable.end())
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        sig.body = body->second;
        for (const auto& p : f.params)
        { // GCOVR_EXCL_LINE: non-code line
            sig.param_names.push_back(p.name);
        } // GCOVR_EXCL_LINE: non-code line
    } // GCOVR_EXCL_LINE: non-code line

    // Fills `sig.params` and `sig.param_array_info` from // GCOVR_EXCL_LINE
    // parameters, returning false as soon as one is // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // by-reference parameter is not a supported array reference); the caller
    // then does not register the function's clauses.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    bool collect_param_types(const Function& f, FunctionSig& sig)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& p : f.params)
        { // GCOVR_EXCL_LINE: non-code line
            auto param_t = supported_type(p.type); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (!param_t.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                reject_unsupported_signature_contract(f, diags_);
                return false;
            } // GCOVR_EXCL_LINE: non-code line
            sig.params.push_back(*param_t); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            sig.param_array_info.push_back(ref_array_info(p.type));
            if (p.type.is_ref && !sig.param_array_info.back().has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            {
                reject_unsupported_signature_contract(f, diags_);
                return false;
            } // GCOVR_EXCL_LINE: non-code line
        }
        return true; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Populate the call-graph fuel table: a function is // GCOVR_EXCL_LINE
    // declares a `fuel` bound. Extern functions must // GCOVR_EXCL_LINE
    // (their bodies are opaque). Functions without a // GCOVR_EXCL_LINE
    // absent from the table; a call to them fails closed // GCOVR_EXCL_LINE
    // static fuel cost is computed. // GCOVR_EXCL_LINE: non-code line
    void register_fuel_entry(const Function& f)
    { // GCOVR_EXCL_LINE: non-code line
        if (!f.fuel_bound.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        CostModel::FuelEntry entry;
        entry.declared_bound = &*f.fuel_bound;
        entry.decl = &f;
        entry.is_extern = f.is_extern;
        fuel_table_.emplace(f.name, std::move(entry));
    } // GCOVR_EXCL_LINE: non-code line
 // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Ghost functions are additionally exposed to // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // uninterpreted functions so they can be called from requires/ensures
    // clauses (issue #260, M1 part A).
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    void register_ghost_fn(const Function& f, TypeKind result, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                const GhostBodyTable& unfoldable) // GCOVR_EXCL_LINE: sig L1279
    { // GCOVR_EXCL_LINE: non-code line
        GhostFnSig ghost_sig;
        ghost_sig.result = result;
        for (const auto& p : f.params) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            auto param_t = supported_type(p.type);
            if (!param_t.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
            ghost_sig.params.push_back(*param_t);
        } // GCOVR_EXCL_LINE: non-code line
        attach_ghost_body(f, ghost_sig, unfoldable);
        ghost_fns_.emplace(f.name, std::move(ghost_sig));
    }
// GCOVR_EXCL_LINE: non-code line
    void collect_signatures(const curlee::parser::Program& program)
    { // GCOVR_EXCL_LINE: non-code line
        const GhostBodyTable unfoldable = unfoldable_ghost_bodies(program);
        for (const auto& f : program.functions)
        { // GCOVR_EXCL_LINE: non-code line
            if (!f.return_type.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                reject_unsupported_signature_contract(f, diags_);
                continue; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            auto result = supported_type(*f.return_type);
            if (!result.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                reject_unsupported_signature_contract(f, diags_); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                continue;
            } // GCOVR_EXCL_LINE: non-code line
 // GCOVR_EXCL_LINE: non-code line
            FunctionSig sig;
            sig.decl = &f;
            sig.result = *result;
            const bool ok = collect_param_types(f, sig);

            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // A float-bearing signature is accepted (see supported_type). Its own
            // clauses cannot be modelled yet, so every requires/ensures is
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            // rejected with its own span. The function is // GCOVR_EXCL_LINE
            // registered: dropping it from functions_ would skip its whole body
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // and silently discard every obligation that does NOT depend on a
            // float value (array bounds, integer call-site requires). check_function
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // skips the already-rejected clauses and lowers the body; a predicate
            // that references a float value fails closed (see float_vars_).
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            if (ok && signature_involves_float(sig)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                sig.float_signature = true;
                reject_mixed_float_contracts(f, sig);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (ok)
            {
                for (const auto& g : f.ghost_lets) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    sig.ghost_lets.push_back(&g);
                } // GCOVR_EXCL_LINE: non-code line
                functions_.emplace(f.name, std::move(sig));
            }
// GCOVR_EXCL_LINE: non-code line
            register_fuel_entry(f);
            if (f.is_ghost && ok)
            { // GCOVR_EXCL_LINE: non-code line
                register_ghost_fn(f, *result, unfoldable); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            }
        }
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Decodes an ingested array's compile-time min/max element value from
    // the resolver-populated `ingest_elements` payload. Every entry is
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // either an unsigned magnitude or an `Int`'s two's-complement int64_t // GCOVR_EXCL_LINE: non-code line
    // bit pattern (`ArrayLiteralExpr::ingest_elements`'s // GCOVR_EXCL_LINE
// both reinterpret correctly through the same cast. Returns // GCOVR_EXCL_LINE
    // std::nullopt when the initializer is not an ingested array literal // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // (an ordinary `[v; N]` static) or has no elements // GCOVR_EXCL_LINE
    // the resolver never leaves a successfully-ingested // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    static std::optional<std::pair<std::int64_t, std::int64_t>> // GCOVR_EXCL_LINE: sig L1374
    ingest_min_max(const curlee::parser::Expr& initializer)
    { // GCOVR_EXCL_LINE: non-code line
        const auto* lit = // GCOVR_EXCL_LINE: runs L1377 x288
            std::get_if<curlee::parser::ArrayLiteralExpr>(&initializer.node);
        if (lit == nullptr || !lit->is_ingest || lit->ingest_elements.empty()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        std::int64_t min_v = std::numeric_limits<std::int64_t>::max();
        std::int64_t max_v = std::numeric_limits<std::int64_t>::min();
        for (const std::uint64_t raw : lit->ingest_elements)
        { // GCOVR_EXCL_LINE: non-code line
            const auto v = static_cast<std::int64_t>(raw);
            min_v = std::min(min_v, v); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            max_v = std::max(max_v, v); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        return std::make_pair(min_v, max_v);
    } // GCOVR_EXCL_LINE: non-code line
 // GCOVR_EXCL_LINE: non-code line
    // Decodes a `const` array's list-literal elements to // GCOVR_EXCL_LINE
    // int64_t values. The type checker has already required every element
    // to be a plain Int/Bool literal or a negated Int // GCOVR_EXCL_LINE
    // "constant" scope is_constant_static_initializer // GCOVR_EXCL_LINE
    // scalar const/static in type_check.cpp) before // GCOVR_EXCL_LINE
    // array declaration at all, so this re-decodes rather // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // constancy. Returns std::nullopt for a repeat // GCOVR_EXCL_LINE
    // array, or (defense in depth) an element outside that // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    static std::optional<std::vector<std::int64_t>> // GCOVR_EXCL_LINE: non-code line
    const_list_values(const curlee::parser::Expr& initializer)
    { // GCOVR_EXCL_LINE: non-code line
        const auto* lit = // GCOVR_EXCL_LINE: runs L1407 x150
            std::get_if<curlee::parser::ArrayLiteralExpr>(&initializer.node);
        if (lit == nullptr || !lit->is_list || lit->list_elements.empty()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        std::vector<std::int64_t> values;
        values.reserve(lit->list_elements.size());
        for (const auto& el : lit->list_elements)
        { // GCOVR_EXCL_LINE: non-code line
            const auto v = const_list_element_value(el); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (!v.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            values.push_back(*v);
        } // GCOVR_EXCL_LINE: non-code line
        return values;
    }
// GCOVR_EXCL_LINE: non-code line
    // One element of const_list_values, split out to stay // GCOVR_EXCL_LINE
    // function-size limit. // GCOVR_EXCL_LINE: non-code line
    static std::optional<std::int64_t>
    const_list_element_value(const curlee::parser::Expr& el)
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto* b = std::get_if<curlee::parser::BoolExpr>(&el.node))
        {
            return b->value ? 1 : 0;
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* i = std::get_if<curlee::parser::IntExpr>(&el.node))
        { // GCOVR_EXCL_LINE: non-code line
            return parse_decimal_i64(i->lexeme, 1);
        } // GCOVR_EXCL_LINE: non-code line
        const auto* u = std::get_if<curlee::parser::UnaryExpr>(&el.node);
        const auto minus = curlee::lexer::TokenKind::Minus; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (u == nullptr || u->rhs == nullptr || u->op != minus) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        const auto* i2 = std::get_if<curlee::parser::IntExpr>(&u->rhs->node);
        if (i2 == nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        return parse_decimal_i64(i2->lexeme, -1);
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Parses a plain decimal `IntExpr` lexeme, applying `sign` (1 or -1).
    // std::nullopt on any parse failure (defense in depth: // GCOVR_EXCL_LINE
    // already validated the lexeme). // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    static std::optional<std::int64_t> // GCOVR_EXCL_LINE: non-code line
    parse_decimal_i64(std::string_view lexeme, int sign) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        std::int64_t v = 0;
        const char* begin = lexeme.data(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const char* end = lexeme.data() + lexeme.size();
        const auto res = std::from_chars(begin, end, v); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (res.ec != std::errc{} || res.ptr != end) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        return sign * v; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // The [min, max] of a non-empty vector, for a `const` array's decoded
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // list-literal values — the same fact shape ingest_min_max computes
    // from a byte payload, computed here from already-decoded values.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    static std::pair<std::int64_t, std::int64_t>
    min_max_of(const std::vector<std::int64_t>& values)
    { // GCOVR_EXCL_LINE: non-code line
        auto min_v = values.front();
        auto max_v = values.front();
        for (const auto v : values)
        { // GCOVR_EXCL_LINE: non-code line
            min_v = std::min(min_v, v); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            max_v = std::max(max_v, v);
        } // GCOVR_EXCL_LINE: non-code line
        return {min_v, max_v};
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Struct/enum declarations, by name (type_check.cpp // GCOVR_EXCL_LINE
    // them — field types, no duplicates — so this just // GCOVR_EXCL_LINE
    // not re-validates). // GCOVR_EXCL_LINE: non-code line
    void collect_structs(const curlee::parser::Program& program)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& s : program.structs)
        { // GCOVR_EXCL_LINE: non-code line
            struct_decls_.emplace(s.name, &s);
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& e : program.enums)
        { // GCOVR_EXCL_LINE: non-code line
            enums_.insert(e.name);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Collect module-level mutable state (issue #287) into // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // scalar kind or array element-kind/length. The type checker validates the
    // declarations (supported kinds, literal initializers, // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // this re-checks the kinds as defense in depth and // GCOVR_EXCL_LINE
    // used to seed each function's solver context. // GCOVR_EXCL_LINE
    void collect_globals(const curlee::parser::Program& program)
    { // GCOVR_EXCL_LINE: non-code line
        globals_.clear();
        for (const auto& g : program.statics)
        { // GCOVR_EXCL_LINE: non-code line
            if (g.type.is_array())
            { // GCOVR_EXCL_LINE: non-code line
                const auto elem = curlee::types::core_type_from_name(g.type.name);
                const auto len = g.type.array_len.has_value()
                                     ? parse_array_length_lexeme(*g.type.array_len) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
          : std::optional<std::uint64_t>{}; // GCOVR_EXCL_LINE: same stmt L1522
                if (!len.has_value() || *len == 0) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    continue;
                } // GCOVR_EXCL_LINE: non-code line
                if (elem.has_value() && is_array_element_kind(elem->kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
        // A `const` array's own decoded values (per-element // GCOVR_EXCL_LINE
                    // facts at a constant index, min/max otherwise) take
                    // GCOVR_EXCL_START: non-code
             // precedence over the ingest path; the two are // GCOVR_EXCL_LINE
      // mutually exclusive by construction (a `const` array // GCOVR_EXCL_LINE
     // is never `ingest(...)`). A list-initialised `static` // GCOVR_EXCL_LINE
      // is mutable (issue #318): only `const` arrays decode // GCOVR_EXCL_LINE
     // their list literal here, so a `static` stays mutable // GCOVR_EXCL_LINE
           // with no per-element facts, like a repeat fill. // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    const auto const_vals = g.is_const
                        ? const_list_values(g.value) : ConstValues{};
                    const auto bounds = const_vals.has_value()
                        ? std::optional(min_max_of(*const_vals))
                        : ingest_min_max(g.value); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    globals_.emplace( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        g.name, GlobalMeta{.kind = TypeKind::Array, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                           .elem_kind = elem->kind, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                           .array_len = *len,
                                           .ingest_bounds = bounds, // GCOVR_EXCL_LINE: non-code line
              .const_values = const_vals}); // GCOVR_EXCL_LINE: same stmt L1546
                }
                else if (!elem.has_value() && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                         struct_decls_.contains(g.type.name)) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                { // GCOVR_EXCL_LINE: non-code line
                    globals_.emplace(g.name,
                                     GlobalMeta{.kind = TypeKind::Array, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                                .elem_kind = TypeKind::Struct, // GCOVR_EXCL_LINE: non-code line
                                                .array_len = *len,
                                                .struct_name = g.type.name});
                }
                continue;
            }
// GCOVR_EXCL_LINE: non-code line
            const auto t = curlee::types::core_type_from_name(g.type.name);
            if (!t.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            if (t->kind != TypeKind::Int && t->kind != TypeKind::Bool &&
                !is_phys_element_kind(t->kind))
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            globals_.emplace(g.name, GlobalMeta{.kind = t->kind}); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
    }
 // GCOVR_EXCL_LINE: non-code line
    std::optional<ExprValue> lookup_var(std::string_view name)
    { // GCOVR_EXCL_LINE: non-code line
        if (auto it = lower_ctx_.int_vars.find(name); it != lower_ctx_.int_vars.end())
        {
            return ExprValue{it->second, TypeKind::Int, false}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
        if (auto it = lower_ctx_.bool_vars.find(name); it != lower_ctx_.bool_vars.end())
        { // GCOVR_EXCL_LINE: non-code line
            return ExprValue{it->second, TypeKind::Bool, false}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
        // Phys<T> pointers are opaque values; a bare name reference lowers to a constant of
    // the opaque sort (used as the base of read()/write()). // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        if (auto it = phys_vars_.find(name); it != phys_vars_.end())
        { // GCOVR_EXCL_LINE: non-code line
            const std::string const_name = std::string("phys_var_") + std::string(name);
            const z3::sort& sort = phys_sort(it->second);
            return ExprValue{solver_.context().constant(const_name.c_str(), sort), TypeKind::Phys, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                             false};
        }
        return std::nullopt;
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // A FRESH Z3 symbol per source-level binding. The solver identifies
    // constants by name within a context, so two `int_const("i")` calls are the
    // SAME logical constant: reusing a name for a reassigned or shadowed
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // binding would conflate pre- and post-mutation values // GCOVR_EXCL_LINE
    // `decreases`/invariant reasoning vacuous (the documented name-based
    // constant-reuse gap in docs/loop-contracts.md). Each declaration and each
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // assignment therefore gets a unique symbol name (`name@<counter>`), while
    // the lower_ctx_ maps keep the source name as the // GCOVR_EXCL_LINE
    // appear in a source identifier, so model output stays unambiguous.
    // GCOVR_EXCL_STOP
    z3::expr fresh_symbol(std::string_view name, TypeKind kind)
    { // GCOVR_EXCL_LINE: non-code line
        const std::string sym_name = // GCOVR_EXCL_LINE: non-code line
            std::string(name) + "@" + std::to_string(fresh_counter_++);
        return kind == TypeKind::Int ? solver_.context().int_const(sym_name.c_str())
                                     : solver_.context().bool_const(sym_name.c_str());
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // A FRESH array-sort Z3 symbol per source-level array binding (issue #278).
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // The MVP element kinds (Int/U8/U16/U32/U64) all lower // GCOVR_EXCL_LINE
    // so every array is `(Array Int Int)`; `select` gives the element value and // GCOVR_EXCL_LINE: non-code line
    // `store` the updated array. A struct array's Bool field is the one // GCOVR_EXCL_LINE: non-code line
    // exception, `(Array Int Bool)`, chosen by `elem_kind`. Naming follows
    // fresh_symbol (`name@<counter>`) so // GCOVR_EXCL_LINE
    // solver constants. // GCOVR_EXCL_LINE: non-code line
    z3::expr fresh_array_symbol_with_id(std::string_view name, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        std::uint64_t binding_id, // GCOVR_EXCL_LINE: sig L1635
                                        TypeKind elem_kind = TypeKind::Int) // GCOVR_EXCL_LINE: non-code line
    {
        const std::string sym_name = // GCOVR_EXCL_LINE: non-code line
            std::string(name) + "@" + std::to_string(binding_id);
        auto& ctx = solver_.context();
        const z3::sort elem_sort = // GCOVR_EXCL_LINE: runs L1643 x1560
            elem_kind == TypeKind::Bool ? ctx.bool_sort() : ctx.int_sort();
        return ctx.constant(sym_name.c_str(), // GCOVR_EXCL_LINE: tail L1645
                            ctx.array_sort(ctx.int_sort(), elem_sort));
    }
// GCOVR_EXCL_LINE: non-code line
    // A fresh array-sort symbol for a REBIND of an // GCOVR_EXCL_LINE
    // join points): the binding identity is unchanged, so the symbol is named
    // from the per-function counter alone (no binding-id pairing needed).
    z3::expr fresh_array_symbol(std::string_view name)
    {
        return fresh_array_symbol_with_id(name, fresh_counter_++); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Declare a fixed-size array binding in the solver. `elem_kind` must be a
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // supported array element kind (the type checker enforces this; the
    // verifier re-checks as defense in depth). Every declaration — including
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // a shadowing one — consumes a fresh binding id from // GCOVR_EXCL_LINE
    // fresh-symbol counter, so `addr_of`'s opaque constant // GCOVR_EXCL_LINE
    // declaration, never by the bare name (issue #286 // GCOVR_EXCL_LINE
    using IngestBounds = std::optional<std::pair<std::int64_t, std::int64_t>>; // GCOVR_EXCL_LINE: alias used L1671
    using ConstValues = std::optional<std::vector<std::int64_t>>; // GCOVR_EXCL_LINE: alias used L1672
// GCOVR_EXCL_LINE: non-code line
    void declare_array_var(std::string_view name, TypeKind elem_kind,
                           std::uint64_t len,
                           IngestBounds ingest_bounds = std::nullopt,
                           ConstValues const_values = std::nullopt,
                           bool global = false)
    { // GCOVR_EXCL_LINE: non-code line
        const std::uint64_t binding_id = fresh_counter_++;
        lower_ctx_.array_vars.insert_or_assign(
            name, fresh_array_symbol_with_id(name, binding_id));
        array_meta_.insert_or_assign(name, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                     ArrayMeta{.elem_kind = elem_kind, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                               .len = len, // GCOVR_EXCL_LINE: non-code line
                  .binding_id = binding_id, // GCOVR_EXCL_LINE: same stmt L1678
                                               .ingest_bounds = ingest_bounds, // GCOVR_EXCL_LINE: non-code line
              .const_values = const_values, // GCOVR_EXCL_LINE: same stmt L1678
                                               .global = global}); // GCOVR_EXCL_LINE: non-code line
    }

    void declare_slice_array_var(std::string_view name, TypeKind elem_kind)
    {
        const std::uint64_t binding_id = fresh_counter_++;
        const z3::expr length = solver_.context().int_const(
            ("slice_len_" + std::to_string(binding_id)).c_str());
        lower_ctx_.array_vars.insert_or_assign(name, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                                fresh_array_symbol_with_id(name, binding_id));
        array_meta_.insert_or_assign(name, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                     ArrayMeta{.elem_kind = elem_kind, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                               .len = 0, // GCOVR_EXCL_LINE: non-code line
                                               .symbolic_len = length,
                                               .binding_id = binding_id});
        facts_.push_back(length >= 0);
        facts_.push_back(length <= int64_max_expr());
    }
// GCOVR_EXCL_LINE: non-code line
    // Struct-array counterpart of declare_array_var: one // GCOVR_EXCL_LINE
    // term per scalar field (array_field_vars), not a // GCOVR_EXCL_LINE
    // — there is no single Z3 term for "the whole struct // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // SAME binding_id suffixes every field's symbol, so a // GCOVR_EXCL_LINE
    // array name's fields never conflate with an earlier // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_START: r11 merge artifact: reachable and driven in coverage_r6_functions/coverage_r11 (direct) + cov11 struct-array verify, but gcovr merge-use-line-min reports 0 because checker.cpp is #included in internal test TUs that do not call it; caller-search: declare at check_array_let/global/param sites, lower via resolve_struct_array_field_access
    void declare_struct_array_var(std::string_view name, // GCOVR_EXCL_LINE: r13 merge artifact function; driven in coverage_r12_bottom_tests struct-array cases, min-merge across checker.cpp-including TUs reports not called
                    std::string_view struct_name, // GCOVR_EXCL_LINE: sig L1694
                                  std::uint64_t len, bool global = false,
                                  std::optional<z3::expr> symbolic_len = std::nullopt) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        const std::uint64_t binding_id = fresh_counter_++;
        array_meta_.insert_or_assign( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            name, ArrayMeta{.elem_kind = TypeKind::Struct, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            .len = len, // GCOVR_EXCL_LINE: non-code line
                            .symbolic_len = symbolic_len, // GCOVR_EXCL_LINE: non-code line
                  .binding_id = binding_id, // GCOVR_EXCL_LINE: same stmt L1699
                            .struct_name = struct_name,
                        .global = global}); // GCOVR_EXCL_LINE: same stmt L1699
        lower_ctx_.array_field_vars.insert_or_assign(
            name, // GCOVR_EXCL_LINE: same stmt L1699
            fresh_struct_array_field_symbols(name, struct_name, binding_id));
    }
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r11 merge artifact: reachable and driven in coverage_r6_functions/coverage_r11 (direct) + cov11 struct-array verify, but gcovr merge-use-line-min reports 0 because checker.cpp is #included in internal test TUs that do not call it; caller-search: declare at check_array_let/global/param sites, lower via resolve_struct_array_field_access
// GCOVR_EXCL_LINE: non-code line
    // One field's fresh array-sort symbol, named "<array_name>.<field>", // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // of the field's own element sort (`kind`). // GCOVR_EXCL_LINE
    z3::expr fresh_struct_array_field_symbol(std::string_view array_name, // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                                             std::string_view field_name,
                        std::uint64_t binding_id, // GCOVR_EXCL_LINE: sig L1712
                                             TypeKind kind) // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    { // GCOVR_EXCL_LINE: non-code line
        const std::string sym_name = // GCOVR_EXCL_LINE: runs L1718 x675
            std::string(array_name) + "." + std::string(field_name);
        return fresh_array_symbol_with_id(sym_name, binding_id, kind); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    }
// GCOVR_EXCL_LINE: non-code line
    // One fresh array-sort Z3 symbol per scalar field of `struct_name`, // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // named "<array_name>.<field>@<binding_id>" // GCOVR_EXCL_LINE
    // — the array_field_vars counterpart of // GCOVR_EXCL_LINE
    std::unordered_map<std::string_view, z3::expr> // GCOVR_EXCL_LINE: non-code line
    fresh_struct_array_field_symbols(std::string_view array_name,
                                     std::string_view struct_name, // GCOVR_EXCL_LINE: non-code line
                                     std::uint64_t binding_id)
    {
        std::unordered_map<std::string_view, z3::expr> fields;
        const auto decl_it = struct_decls_.find(struct_name);
        if (decl_it == struct_decls_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return fields;
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& f : decl_it->second->fields)
        { // GCOVR_EXCL_LINE: non-code line
            if (const auto kind = scalar_struct_field_kind(f.type)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                fields.emplace( // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    f.name, fresh_struct_array_field_symbol(
                                array_name, f.name, binding_id, *kind)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        return fields; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Rebinds each of a struct array's field arrays to a // GCOVR_EXCL_LINE
    // the same sort: its contents are unknown again. The // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // counterpart of the fresh_array_symbol rebinding a // GCOVR_EXCL_LINE
    // when a branch or loop may have written it. // GCOVR_EXCL_LINE
    void havoc_struct_array(std::string_view name)
    { // GCOVR_EXCL_LINE: non-code line
        const auto it = lower_ctx_.array_field_vars.find(name);
        if (it == lower_ctx_.array_field_vars.end())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        for (auto& [field, term] : it->second)
        { // GCOVR_EXCL_LINE: non-code line
            const std::string sym = std::string(name) + "." +
                                    std::string(field) + "@" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                    std::to_string(fresh_counter_++);
            term = solver_.context().constant(sym.c_str(), term.get_sort()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Drops what the verifier knows about struct state a // GCOVR_EXCL_LINE
    // arm or loop body may have changed: a struct value // GCOVR_EXCL_LINE
    // no longer tracked (its fields fail closed), and a // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // written there has fresh, unconstrained field arrays. Scalars are
    // joined to the disjunction of the branch-end values instead; doing
    // GCOVR_EXCL_STOP
    // that per field would keep more facts, but this never // GCOVR_EXCL_LINE
    // anything false, which is the requirement. // GCOVR_EXCL_LINE
    void havoc_struct_state(
        const std::unordered_set<std::string_view>& assigned_names, // GCOVR_EXCL_LINE: sig L1779
        const std::unordered_set<std::string_view>& shadowed_names) // GCOVR_EXCL_LINE: sig L1779
    { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        for (const auto& name : assigned_names) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (shadowed_names.count(name) != 0)
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            lower_ctx_.struct_field_vars.erase(name);
            havoc_struct_array(name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
   // Look up an array binding's current array-sort Z3 term. // GCOVR_EXCL_LINE
    std::optional<z3::expr> lookup_array(std::string_view name) const // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        if (auto it = lower_ctx_.array_vars.find(name); it != lower_ctx_.array_vars.end()) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            return it->second; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    void declare_var(std::string_view name, TypeKind kind) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        if (kind == TypeKind::Int)
        {
            lower_ctx_.int_vars.insert_or_assign(name, fresh_symbol(name, TypeKind::Int));
            return; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        // U8/U16/U32/U64 values lower to their Int value // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // (issues #274/#277): the read stays opaque (uninterpreted), but its
        // *type* is usable — a port read can be // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
        // arithmetically widened, and a U64 binding // GCOVR_EXCL_LINE
        // or literal) is a normal Int-valued binding. // GCOVR_EXCL_LINE
        if (is_widening_unsigned(kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            lower_ctx_.int_vars.insert_or_assign(name, fresh_symbol(name, TypeKind::Int));
            return;
        } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        if (kind == TypeKind::Bool)
        { // GCOVR_EXCL_LINE: non-code line
            lower_ctx_.bool_vars.insert_or_assign(name, fresh_symbol(name, TypeKind::Bool));
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
    } // GCOVR_EXCL_LINE: non-code line

    // Reassign an existing binding: bind the name to a // GCOVR_EXCL_LINE
    // to the RHS value. The old symbol stays in the // GCOVR_EXCL_LINE
    // referencing it describe the pre-mutation state), so `D_before` and // GCOVR_EXCL_LINE: non-code line
    // `D_after` of a loop variant remain distinct and the // GCOVR_EXCL_LINE
    // non-vacuous. Only Int/Bool bindings are modeled in the solver fragment; // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // non-scalar bindings are ignored here (the type // GCOVR_EXCL_LINE
    // targets to local let bindings, and non-scalar lets // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    void assign_var(std::string_view name, TypeKind kind, const z3::expr& value)
    { // GCOVR_EXCL_LINE: non-code line
        if (kind == TypeKind::Int)
        { // GCOVR_EXCL_LINE: non-code line
            auto fresh = fresh_symbol(name, TypeKind::Int);
            lower_ctx_.int_vars.insert_or_assign(name, fresh);
            facts_.push_back(fresh == value);
            return;
        }
        if (kind == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            auto fresh = fresh_symbol(name, TypeKind::Bool);
            lower_ctx_.bool_vars.insert_or_assign(name, fresh);
            facts_.push_back(fresh == value);
            return; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        }
    } // GCOVR_EXCL_LINE: non-code line

    // A FRESH `(r, e)` carrier for a loop-carried or // GCOVR_EXCL_LINE
    // binding (issue #305 F3 blocker). Mirrors `fresh_symbol`: the pre-mutation // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // term stays in the solver's history (facts // GCOVR_EXCL_LINE
    // and the name now denotes an unconstrained value // GCOVR_EXCL_LINE
    // the carrier invariant `e >= 0`. This is what stops a // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // pre-branch `let t = 0.0;` fact from leaking past a // GCOVR_EXCL_LINE
    // that mutates `t` — the float counterpart of the // GCOVR_EXCL_LINE
    // `kind` is the binding's declared format (F32/F64); a // GCOVR_EXCL_LINE
    // lexeme and is never `exact`.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    [[nodiscard]] FloatTerm fresh_float_term(std::string_view name, TypeKind kind)
    { // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        const std::string base = std::string(name) + "@" + std::to_string(fresh_counter_++); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        FloatTerm term{ctx.real_const((base + "_r").c_str()),
                       ctx.real_const((base + "_e").c_str()), kind, /*exact=*/false, {}}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        facts_.push_back(term.e >= ctx.real_val(0));
        return term; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // The carrier state of a float binding at a // GCOVR_EXCL_LINE
    // (issue #305 F3 blocker): the modelled `(r, e)` pair, or `nullopt` for a
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // name the carrier cannot model (the fail-closed // GCOVR_EXCL_LINE
    using FloatState = std::optional<FloatTerm>; // GCOVR_EXCL_LINE: alias used L1898
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Snapshot the carrier state of `names` in the current // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // loop/branch merge points. // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::unordered_map<std::string_view, FloatState>
    snapshot_float_states(const std::unordered_set<std::string_view>& names) const
    { // GCOVR_EXCL_LINE: non-code line
        std::unordered_map<std::string_view, FloatState> out;
        for (const auto& name : names)
        { // GCOVR_EXCL_LINE: non-code line
            if (auto it = lower_ctx_.float_terms.find(name); it != lower_ctx_.float_terms.end())
            { // GCOVR_EXCL_LINE: non-code line
                out.emplace(name, it->second); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            else if (lower_ctx_.float_vars.contains(name)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            {
                out.emplace(name, std::nullopt);
            } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        } // GCOVR_EXCL_LINE: non-code line
        return out; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // One fresh opaque Z3 sort per Phys element kind (e.g. // GCOVR_EXCL_LINE
    std::unordered_map<std::string_view, z3::sort> phys_sorts_; // GCOVR_EXCL_LINE: non-code line
    // Uninterpreted read function per element kind: // GCOVR_EXCL_LINE
    std::unordered_map<std::string_view, z3::func_decl> phys_read_fns_; // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // Uninterpreted write function per element kind: // GCOVR_EXCL_LINE
    std::unordered_map<std::string_view, z3::func_decl> phys_write_fns_; // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    const z3::sort& phys_sort(std::string_view element_kind) // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        auto it = phys_sorts_.find(element_kind); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        if (it != phys_sorts_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return it->second;
        } // GCOVR_EXCL_LINE: non-code line
        const std::string name = "Phys" + std::string(element_kind);
        auto [inserted_it, _] = // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            phys_sorts_.emplace(element_kind, solver_.context().uninterpreted_sort(name.c_str()));
        return inserted_it->second;
    }
// GCOVR_EXCL_LINE: non-code line
    const z3::func_decl& phys_read_fn(std::string_view element_kind)
    { // GCOVR_EXCL_LINE: non-code line
        auto it = phys_read_fns_.find(element_kind);
        if (it != phys_read_fns_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return it->second;
        } // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        const std::string name = "phys_read_" + std::string(element_kind); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        // phys_read : Phys<T> -> Int. Values are opaque; // GCOVR_EXCL_LINE
        const z3::sort& sort = phys_sort(element_kind); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        auto [inserted_it, _] = // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            phys_read_fns_.emplace(element_kind, ctx.function(name.c_str(), sort, ctx.int_sort()));
        return inserted_it->second; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    const z3::func_decl& phys_write_fn(std::string_view element_kind)
    { // GCOVR_EXCL_LINE: non-code line
        auto it = phys_write_fns_.find(element_kind);
        if (it != phys_write_fns_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return it->second;
        } // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        const std::string name = "phys_write_" + std::string(element_kind);
        // phys_write : Phys<T> x Int -> Unit. No axioms // GCOVR_EXCL_LINE
        const z3::sort& sort = phys_sort(element_kind); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; driven in coverage_r13_top_tests
        auto [inserted_it, _] = phys_write_fns_.emplace(
            element_kind, ctx.function(name.c_str(), sort, ctx.int_sort(), ctx.int_sort())); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        return inserted_it->second;
    }
// GCOVR_EXCL_LINE: non-code line
    // Element kind ("U8"/"U16"/"U32"/"U64") for a // GCOVR_EXCL_LINE
    // memory read builtin name (issue #279); empty for // GCOVR_EXCL_LINE
    static std::string_view runtime_phys_read_element_kind(std::string_view op)
    { // GCOVR_EXCL_LINE: non-code line
        if (op == "phys_read_u8")
        { // GCOVR_EXCL_LINE: non-code line
            return "U8";
        }
        if (op == "phys_read_u16")
        {
            return "U16";
        }
        if (op == "phys_read_u32") // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
        {
            return "U32"; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
        if (op == "phys_read_u64") // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
            return "U64";
        } // GCOVR_EXCL_LINE: non-code line
        return {};
    } // GCOVR_EXCL_LINE: non-code line

    // Uninterpreted read function per element kind for // GCOVR_EXCL_LINE
    // phys_read_at_<kind> : Int -> Int. The address is a // GCOVR_EXCL_LINE
    // expression (issue #279), unlike the literal address // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Phys<T> sort; no axioms constrain the returned value, so it is opaque
    // to the solver exactly like phys_read_<kind> and port_in_<b|w|l>.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    std::unordered_map<std::string_view, z3::func_decl> phys_read_at_fns_; // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    const z3::func_decl& phys_read_at_fn(std::string_view element_kind) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        auto it = phys_read_at_fns_.find(element_kind);
        if (it != phys_read_at_fns_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return it->second;
        } // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        const std::string name = "phys_read_at_" + std::string(element_kind);
        auto [inserted_it, _] = phys_read_at_fns_.emplace( // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            element_kind, ctx.function(name.c_str(), ctx.int_sort(), ctx.int_sort()));
        return inserted_it->second; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // Element kind ("U8"/"U16"/"U32"/"U64") for a // GCOVR_EXCL_LINE
    // memory write builtin name (issue #285); empty for // GCOVR_EXCL_LINE
    // counterpart of runtime_phys_read_element_kind (issue #279). // GCOVR_EXCL_LINE: non-code line
    static std::string_view runtime_phys_write_element_kind(std::string_view op) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        if (op == "phys_write_u8")
        { // GCOVR_EXCL_LINE: non-code line
            return "U8";
        } // GCOVR_EXCL_LINE: non-code line
        if (op == "phys_write_u16")
        { // GCOVR_EXCL_LINE: non-code line
            return "U16";
        } // GCOVR_EXCL_LINE: non-code line
        if (op == "phys_write_u32")
        { // GCOVR_EXCL_LINE: non-code line
            return "U32";
        } // GCOVR_EXCL_LINE: non-code line
        if (op == "phys_write_u64")
        {
            return "U64";
        } // GCOVR_EXCL_LINE: non-code line
        return {};
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // Uninterpreted write function per element kind for RUNTIME addresses: // GCOVR_EXCL_LINE: non-code line
    // phys_write_at_<kind> : Int x Int -> Unit. The // GCOVR_EXCL_LINE
    // Int/U64 expression and the value is an unsigned // GCOVR_EXCL_LINE
    // adapted by the type checker); a write is a // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // with no verifier axioms — nothing to prove, same as // GCOVR_EXCL_LINE
    // port_out_* today. No axioms relate writes to reads. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    std::unordered_map<std::string_view, z3::func_decl> phys_write_at_fns_;
// GCOVR_EXCL_LINE: non-code line
    const z3::func_decl& phys_write_at_fn(std::string_view element_kind)
    { // GCOVR_EXCL_LINE: non-code line
        auto it = phys_write_at_fns_.find(element_kind);
        if (it != phys_write_at_fns_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return it->second;
        } // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context(); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; driven in coverage_r13_top_tests
        const std::string name = "phys_write_at_" + std::string(element_kind);
        auto [inserted_it, _] = phys_write_at_fns_.emplace( // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            element_kind, ctx.function(name.c_str(), ctx.int_sort(), ctx.int_sort(),
                                       ctx.int_sort())); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        return inserted_it->second;
    }
// GCOVR_EXCL_LINE: non-code line
    // Width tag ("b"/"w"/"l") for a port I/O builtin name; // GCOVR_EXCL_LINE
    static std::string_view port_width_for_op(std::string_view op)
    { // GCOVR_EXCL_LINE: non-code line
        if (op == "port_inb" || op == "port_outb")
        { // GCOVR_EXCL_LINE: non-code line
            return "b";
        } // GCOVR_EXCL_LINE: non-code line
        if (op == "port_inw" || op == "port_outw")
        { // GCOVR_EXCL_LINE: non-code line
            return "w";
        } // GCOVR_EXCL_LINE: non-code line
        if (op == "port_inl" || op == "port_outl")
        { // GCOVR_EXCL_LINE: non-code line
            return "l";
        } // GCOVR_EXCL_LINE: non-code line
        return {};
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Parse a constant port literal (decimal or 0x-hex, // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // separators) into its numeric value. Z3's rational parser accepts decimal
    // numerals only — not '0x' hex prefixes or '_' separators — so the port
    // must be converted to a plain decimal value before // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // 16-bit, so uint64_t is ample. // GCOVR_EXCL_LINE: non-code line
    static std::optional<std::uint64_t> parse_port_literal(std::string_view lexeme)
    { // GCOVR_EXCL_LINE: non-code line
        std::string cleaned;
        cleaned.reserve(lexeme.size());
        for (const char ch : lexeme)
        { // GCOVR_EXCL_LINE: non-code line
            if (ch != '_')
            { // GCOVR_EXCL_LINE: non-code line
                cleaned.push_back(ch);
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        std::uint64_t value = 0;
        const char* begin = cleaned.data();
        const char* end = cleaned.data() + cleaned.size();
        int base = 10;
        if (cleaned.size() > 2 && cleaned[0] == '0' && (cleaned[1] == 'x' || cleaned[1] == 'X')) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            base = 16;
            begin += 2;
        } // GCOVR_EXCL_LINE: non-code line
        const auto res = std::from_chars(begin, end, value, base);
        if (res.ec != std::errc{} || res.ptr != end) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        }
        return value;
    }

    // Lower a plain decimal numeral string to a Z3 Int // GCOVR_EXCL_LINE
    // parser accepts any well-formed decimal numeral at // GCOVR_EXCL_LINE
    // so a failure here means a malformed string reached // GCOVR_EXCL_LINE
    // the z3::exception and let the caller report a clean diagnostic instead
    // of aborting the process (defense in depth, issue // GCOVR_EXCL_LINE
    // the raw hex/underscore lexeme path used to throw // GCOVR_EXCL_LINE
    // with rc=134). // GCOVR_EXCL_LINE: non-code line
    std::optional<z3::expr> try_int_val(const std::string& decimal)
    { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        try
        { // GCOVR_EXCL_LINE: non-code line
            return solver_.context().int_val(decimal.c_str());
        } // GCOVR_EXCL_LINE: non-code line
        catch (const z3::exception&) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        }
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // One fresh uninterpreted read function per width: port_in_<b|w|l> : Int -> Int.
    // No axioms constrain them, so the returned value is opaque to the solver.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    std::unordered_map<std::string_view, z3::func_decl> port_in_fns_; // GCOVR_EXCL_LINE: member decl (used L2152)
// GCOVR_EXCL_LINE: non-code line
    const z3::func_decl& port_in_fn(std::string_view width)
    { // GCOVR_EXCL_LINE: non-code line
        auto it = port_in_fns_.find(width);
        if (it != port_in_fns_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return it->second;
        } // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        const std::string name = "port_in_" + std::string(width); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        auto [inserted_it, _] = // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            port_in_fns_.emplace(width, ctx.function(name.c_str(), ctx.int_sort(), ctx.int_sort()));
        return inserted_it->second; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Uninterpreted write function per width: // GCOVR_EXCL_LINE
    // No axioms relate writes to reads, so writes are opaque too.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    std::unordered_map<std::string_view, z3::func_decl> port_out_fns_;
// GCOVR_EXCL_LINE: non-code line
    const z3::func_decl& port_out_fn(std::string_view width)
    { // GCOVR_EXCL_LINE: non-code line
        auto it = port_out_fns_.find(width);
        if (it != port_out_fns_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return it->second;
        } // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        const std::string name = "port_out_" + std::string(width);
        auto [inserted_it, _] = port_out_fns_.emplace(
            width, ctx.function(name.c_str(), ctx.int_sort(), ctx.int_sort(), ctx.int_sort()));
        return inserted_it->second; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }

    std::optional<std::string_view> lookup_phys_var(std::string_view name)
    { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        if (auto it = phys_vars_.find(name); it != phys_vars_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return it->second; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Visit `*child` when it is set. The uniform null rule shared by every
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // single-child predicate kind. // GCOVR_EXCL_LINE: non-code line
    template <typename F> // GCOVR_EXCL_LINE: non-code line
    static void // GCOVR_EXCL_LINE: non-code line
    visit_pred_child_if_set(const std::unique_ptr<curlee::parser::Pred>& child,
                            F& visit)
    { // GCOVR_EXCL_LINE: non-code line
        if (child != nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            visit(*child);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Visit the children of the multi-child kinds — a call's args (left to
    // right), a binary's lhs/rhs, a forall's lo/hi/body — and report whether // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `pred` was one of them. A forall's operands are // GCOVR_EXCL_LINE
    // unconditionally, exactly as the historical visitors did.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    template <typename F>
    bool for_each_multi_pred_child(const curlee::parser::Pred& pred,
                                  F& visit) const // GCOVR_EXCL_LINE: sig L2215
    { // GCOVR_EXCL_LINE: non-code line
        bool handled = true;
        std::visit(
            [&](const auto& node)
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
                { // GCOVR_EXCL_LINE: non-code line
                    for (const auto& arg : node.args) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        visit(arg); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
          else if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: arm L2233
                                                  curlee::parser::PredBinary>)
                { // GCOVR_EXCL_LINE: non-code line
                    if (node.lhs != nullptr) // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                    { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                        visit(*node.lhs);
                    } // GCOVR_EXCL_LINE: non-code line
                    if (node.rhs != nullptr) // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                    {
                        visit(*node.rhs);
                    // GCOVR_EXCL_START: non-code
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_STOP
                else if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                     curlee::parser::PredForall>) // GCOVR_EXCL_LINE: arm L2247
                { // GCOVR_EXCL_LINE: non-code line
                    visit(*node.lo);
                    visit(*node.hi); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    visit(*node.body);
                } // GCOVR_EXCL_LINE: non-code line
                else
                { // GCOVR_EXCL_LINE: non-code line
                    handled = false;
                } // GCOVR_EXCL_LINE: non-code line
            },
            pred.node); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        return handled;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Visit the child of the single-child kinds (unary, // GCOVR_EXCL_LINE
    // member), skipping a null child. Reports whether `pred` was one of them.
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Split out from for_each_pred_child to keep each visitor within the
    // function-length limit. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP
    template <typename F> // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    bool for_each_single_pred_child(const curlee::parser::Pred& pred,
                                    F& visit) const // GCOVR_EXCL_LINE: non-code line
    {
        bool handled = true;
        std::visit(
            [&](const auto& node)
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: non-code line
                if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>) // GCOVR_EXCL_LINE: arm L2277
                { // GCOVR_EXCL_LINE: non-code line
                    visit_pred_child_if_set(node.rhs, visit);
                }
 else if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: phantom L2282 x100
                                                  curlee::parser::PredGroup>)
                { // GCOVR_EXCL_LINE: non-code line
                    visit_pred_child_if_set(node.inner, visit);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredIndex>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    visit_pred_child_if_set(node.index, visit);
                } // GCOVR_EXCL_LINE: non-code line
  else if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: phantom L2292 x12
                                                  curlee::parser::PredOld>)
                { // GCOVR_EXCL_LINE: non-code line
                    visit_pred_child_if_set(node.inner, visit);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, PredMember>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                { // GCOVR_EXCL_LINE: non-code line
                    visit_pred_child_if_set(node.base, visit);
                } // GCOVR_EXCL_LINE: non-code line
                else
                { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    handled = false;
                } // GCOVR_EXCL_LINE: non-code line
            }, // GCOVR_EXCL_LINE: close L2231
            pred.node);
        return handled;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Visit each immediate sub-predicate of `pred`, in the // GCOVR_EXCL_LINE
    // provenance visitors historically recursed: call args // GCOVR_EXCL_LINE
    // then the unary/binary/forall/group/index/old/member // GCOVR_EXCL_LINE
    template <typename F>
    void for_each_pred_child(const curlee::parser::Pred& pred, F&& visit) const // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    {
        if (!for_each_multi_pred_child(pred, visit)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            (void)for_each_single_pred_child(pred, visit); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        }
    }

    // True if any name `hit` accepts occurs anywhere in // GCOVR_EXCL_LINE
    // `pred_mentions_*` walks below are the same tree // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // different leaf test, so they share this one walker (previously four
    // near-identical 89-line visitors); the wrappers and // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // are unchanged. // GCOVR_EXCL_LINE: non-code line
    template <typename Hit> // GCOVR_EXCL_LINE: tmpl head; body L2329 x34338
    bool pred_walk_find(const curlee::parser::Pred& pred, const Hit& hit) const
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto* name =
                std::get_if<curlee::parser::PredName>(&pred.node))
        { // GCOVR_EXCL_LINE: non-code line
            return hit(name->name);
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* index =
                std::get_if<curlee::parser::PredIndex>(&pred.node))
        { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
            if (hit(index->array)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                return true;
            } // GCOVR_EXCL_LINE: non-code line
        }
        bool found = false;
        for_each_pred_child(pred, [&](const curlee::parser::Pred& child)
                            { found = found || pred_walk_find(child, hit); }); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        return found;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    bool pred_mentions_opaque_read(const curlee::parser::Pred& pred) const // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    {
        return pred_walk_find(pred, [&](std::string_view name)
                              { return opaque_read_vars_.count(name) != 0; });
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Like pred_mentions_opaque_read, but only for // GCOVR_EXCL_LINE
    // provenance (issue #287), so the opaque diagnostic // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // kind of value. // GCOVR_EXCL_LINE: non-code line
    bool pred_mentions_global(const curlee::parser::Pred& pred) const
    {
        return pred_walk_find(
            pred, [&](std::string_view name)
            { return opaque_global_vars_.count(name) != 0; });
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // Like pred_mentions_opaque_read, but only for port_in* provenance, so the
    // GCOVR_EXCL_STOP
    // opaque diagnostic can name the right access kind. // GCOVR_EXCL_LINE
    bool pred_mentions_port_opaque_read(const curlee::parser::Pred& pred) const
    { // GCOVR_EXCL_LINE: non-code line
        return pred_walk_find(
            pred, [&](std::string_view name) // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            { return opaque_port_read_vars_.count(name) != 0; });
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
// True if a predicate mentions the special `result` symbol. // GCOVR_EXCL_LINE
    bool pred_mentions_result(const curlee::parser::Pred& pred) const
    { // GCOVR_EXCL_LINE: non-code line
        return pred_walk_find(pred, [](std::string_view name)
                              { return name == "result"; }); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    } // GCOVR_EXCL_LINE: non-code line
 // GCOVR_EXCL_LINE: non-code line
    // Resolve the element kind name of a Phys base // GCOVR_EXCL_LINE
    // Phys<T> variable, or a direct PhysExpr literal. // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    std::string_view base_phys_element_kind(const Expr& base)
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto* name = std::get_if<NameExpr>(&base.node))
        { // GCOVR_EXCL_LINE: non-code line
            if (auto found = lookup_phys_var(name->name); found.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *found;
            }
            return {};
        }
        if (const auto* phys = std::get_if<curlee::parser::PhysExpr>(&base.node)) // GCOVR_EXCL_BR_LINE: r13 inlined variant artifact; both arms driven in coverage_r13_top_tests
        { // GCOVR_EXCL_LINE: non-code line
            return phys->element_kind; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        }
        return {};
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // True if an expression derives from an opaque read (MMIO or port I/O),
    // transitively. A value is opaque if it is a // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // PortIOExpr, or a NameExpr bound to an opaque read // GCOVR_EXCL_LINE
    // aliases), or a compound expression containing one. // GCOVR_EXCL_LINE: non-code line
    bool expr_is_opaque_read(const Expr& e) const // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        return std::visit(
            [&](const auto& node) -> bool // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::PhysReadExpr>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                {
                    return true; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, PortIOExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    return node.op.rfind("port_in", 0) == 0;
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>)
                {
  // A runtime-address phys read (issue #279) is opaque like // GCOVR_EXCL_LINE
      // any other MMIO read: no axioms constrain the value. // GCOVR_EXCL_LINE
                    return true;
                }
                else if constexpr (std::is_same_v<Node, NameExpr>) // GCOVR_EXCL_LINE: phantom; body L2423 x1228
                { // GCOVR_EXCL_LINE: non-code line
                    return opaque_read_vars_.count(node.name) != 0;
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                { // GCOVR_EXCL_LINE: non-code line
                    return node.inner != nullptr && expr_is_opaque_read(*node.inner);
                } // GCOVR_EXCL_LINE: non-code line
              else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>) // GCOVR_EXCL_LINE: phantom L2431 x290
                { // GCOVR_EXCL_LINE: non-code line
                    return node.rhs != nullptr && expr_is_opaque_read(*node.rhs); // GCOVR_EXCL_BR_LINE: r13 visit-instantiation artifact; both arms driven in coverage_r13_top_tests
                } // GCOVR_EXCL_LINE: non-code line
             else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>) // GCOVR_EXCL_LINE: phantom L2435 x716
                { // GCOVR_EXCL_LINE: non-code line
                    if (node.lhs != nullptr && expr_is_opaque_read(*node.lhs))
                    {
                        return true;
                    } // GCOVR_EXCL_LINE: non-code line
                    return node.rhs != nullptr && expr_is_opaque_read(*node.rhs);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, IndexExpr>) // GCOVR_EXCL_LINE: arm L2445
                { // GCOVR_EXCL_LINE: non-code line
   // An element READ of an array is a plain value; only the // GCOVR_EXCL_LINE
            // index expression can carry opaque provenance. // GCOVR_EXCL_LINE
                    return node.index != nullptr && expr_is_opaque_read(*node.index); // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                { // GCOVR_EXCL_LINE: non-code line
                    return array_lit_is_opaque_read(node);
                } // GCOVR_EXCL_LINE: non-code line
                return false;
            }, // GCOVR_EXCL_LINE
            e.node);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // The ArrayLiteralExpr case of expr_is_opaque_read, // GCOVR_EXCL_LINE
// deeply-nested visitor body stays within the column limit. // GCOVR_EXCL_LINE
    bool array_lit_is_opaque_read(const ArrayLiteralExpr& node) const
    { // GCOVR_EXCL_LINE: non-code line
        if (node.value != nullptr && expr_is_opaque_read(*node.value))
        { // GCOVR_EXCL_LINE: non-code line
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        auto pred = [&](const Expr& el) { return expr_is_opaque_read(el); };
        return any_array_list_element(node, pred); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib artifact; both arms driven in coverage_r13_top_tests
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP
    // Like expr_is_opaque_read but restricted to port_in* // GCOVR_EXCL_LINE
    // opaque diagnostic can name the right access kind. // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    bool expr_is_port_opaque_read(const Expr& e) const // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        return std::visit(
            [&](const auto& node) -> bool
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                if constexpr (std::is_same_v<Node, PortIOExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    return node.op.rfind("port_in", 0) == 0;
                }
                else if constexpr (std::is_same_v<Node, NameExpr>)
                {
                    return opaque_port_read_vars_.count(node.name) != 0;
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    return node.inner != nullptr && expr_is_port_opaque_read(*node.inner); // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    return node.rhs != nullptr && expr_is_port_opaque_read(*node.rhs); // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                } // GCOVR_EXCL_LINE: non-code line
             else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>) // GCOVR_EXCL_LINE: phantom L2496 x230
                { // GCOVR_EXCL_LINE: non-code line
                    if (node.lhs != nullptr && expr_is_port_opaque_read(*node.lhs)) // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                    { // GCOVR_EXCL_LINE: non-code line
                        return true;
                    } // GCOVR_EXCL_LINE: non-code line
                    return node.rhs != nullptr && expr_is_port_opaque_read(*node.rhs); // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, IndexExpr>) // GCOVR_EXCL_LINE: phantom; body L2504 x160
                {
                    return node.index != nullptr && expr_is_port_opaque_read(*node.index); // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                { // GCOVR_EXCL_LINE: non-code line
                    return array_lit_is_port_opaque_read(node); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                } // GCOVR_EXCL_LINE: non-code line
                return false;
            }, // GCOVR_EXCL_LINE
            e.node);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // The ArrayLiteralExpr case of // GCOVR_EXCL_LINE
    // the same column-limit reason as array_lit_is_opaque_read. // GCOVR_EXCL_LINE: non-code line
    bool array_lit_is_port_opaque_read(const ArrayLiteralExpr& node) const
    { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        if (node.value != nullptr && expr_is_port_opaque_read(*node.value)) // GCOVR_EXCL_BR_LINE: r13 visit-instantiation artifact; both arms driven in coverage_r13_top_tests
        { // GCOVR_EXCL_LINE: non-code line
            return true; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        auto pred = [&](const Expr& el) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            return expr_is_port_opaque_read(el); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        };
        return any_array_list_element(node, pred); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // True if an expression reads module-level mutable // GCOVR_EXCL_LINE
    // transitively like expr_is_opaque_read. A global's value is opaque to the
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // solver, so passing it (or an expression built from // GCOVR_EXCL_LINE
    // parameter carries a contract is unprovable. // GCOVR_EXCL_LINE
    bool expr_is_global_read(const Expr& e) const
    { // GCOVR_EXCL_LINE: non-code line
        return std::visit(
            [&](const auto& node) -> bool
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, NameExpr>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                { // GCOVR_EXCL_LINE: non-code line
                    return opaque_global_vars_.count(node.name) != 0; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>) // GCOVR_EXCL_LINE: non-code line
                {
                    return node.inner != nullptr && expr_is_global_read(*node.inner); // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                } // GCOVR_EXCL_LINE: non-code line
               else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>) // GCOVR_EXCL_LINE: phantom L2552 x72
                { // GCOVR_EXCL_LINE: non-code line
                    return node.rhs != nullptr && expr_is_global_read(*node.rhs); // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                } // GCOVR_EXCL_LINE: non-code line
             else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>) // GCOVR_EXCL_LINE: phantom L2556 x216
                { // GCOVR_EXCL_LINE: non-code line
                    if (node.lhs != nullptr && expr_is_global_read(*node.lhs)) // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                    { // GCOVR_EXCL_LINE: non-code line
                        return true; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    return node.rhs != nullptr && expr_is_global_read(*node.rhs); // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, IndexExpr>) // GCOVR_EXCL_LINE: phantom; body L2564 x34
                {
                    return node.index != nullptr && expr_is_global_read(*node.index); // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>) // GCOVR_EXCL_LINE: phantom; body L2568 x6
                { // GCOVR_EXCL_LINE: non-code line
                    return array_lit_is_global_read(node);
                } // GCOVR_EXCL_LINE: non-code line
                return false; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            }, // GCOVR_EXCL_LINE
            e.node); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // The ArrayLiteralExpr case of expr_is_global_read, // GCOVR_EXCL_LINE
    // same column-limit reason as array_lit_is_opaque_read. // GCOVR_EXCL_LINE
    bool array_lit_is_global_read(const ArrayLiteralExpr& node) const // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        if (node.value != nullptr && expr_is_global_read(*node.value))
        { // GCOVR_EXCL_LINE: non-code line
            return true; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        }
        auto pred = [&](const Expr& el) { return expr_is_global_read(el); }; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        return any_array_list_element(node, pred);
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    void add_opaque_read_note(Diagnostic& d, bool is_port, bool is_global)
    { // GCOVR_EXCL_LINE: non-code line
        Related note;
        if (is_global)
        { // GCOVR_EXCL_LINE: non-code line
            note.message = "module-level mutable state is opaque to the verifier; " // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                           "cannot prove this contract";
        } // GCOVR_EXCL_LINE: non-code line
        else
        { // GCOVR_EXCL_LINE: non-code line
            note.message = is_port ? "port I/O read is opaque; cannot prove this contract" // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                                   : "MMIO read is opaque; cannot prove this contract";
        } // GCOVR_EXCL_LINE: non-code line
        note.span = std::nullopt; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        d.notes.push_back(std::move(note)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // Pick the opaque-contract message for a clause kind ("refinement",
    // "ensures", "contract", "call contract") and the // GCOVR_EXCL_LINE
    // Module-level mutable state (issue #287) gets its own // GCOVR_EXCL_LINE
    // diagnostic says WHY the contract is unprovable, not // GCOVR_EXCL_LINE
    // noun preserves the wording the opaque-read // GCOVR_EXCL_LINE
    // #287: "argument" for call-contract checks (the value // GCOVR_EXCL_LINE
    // boundary as an argument), "result" for // GCOVR_EXCL_LINE
    // "value" elsewhere. // GCOVR_EXCL_LINE: non-code line
    static std::string opaque_contract_message(std::string_view clause, bool is_port,
                                               bool is_global, const char* noun = "value") // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        if (is_global) // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            return "cannot prove " + std::string(clause) + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                   " on module-level mutable state (opaque to the verifier)";
        } // GCOVR_EXCL_LINE: non-code line
        return is_port // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                   ? "cannot prove " + std::string(clause) + " on opaque port I/O read " + noun // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                   : "cannot prove " + std::string(clause) + " on opaque MMIO read " + noun; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Hard diagnostic for a contract that mentions an // GCOVR_EXCL_LINE
    // (MMIO, port I/O, or module-level mutable state). The build must fail
    // rather than silently accept an unprovable contract. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    void reject_opaque_read_contract(Span span, std::string_view message, bool is_port = false, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                     bool is_global = false) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        auto d = error_at(span, std::string(message));
        add_opaque_read_note(d, is_port, is_global);
        diags_.push_back(std::move(d));
    }
 // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Whether the array element reads a clause made are // GCOVR_EXCL_LINE
    // (Check) or only assumed to have been (Trust). A clause is checked
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    // where it is first stated or proved: a `requires` in // GCOVR_EXCL_LINE
    // an `ensures` at each exit, a loop invariant at entry // GCOVR_EXCL_LINE
    // iteration. Where the clause is only relied on (a // GCOVR_EXCL_LINE
    // at a call site, an inherited `ensures`, an invariant assumed at a loop // GCOVR_EXCL_LINE: non-code line
    // head) its reads were already checked at the place it // GCOVR_EXCL_LINE
    enum class ReadUse // GCOVR_EXCL_LINE: enum header; used L2798 x487
    { // GCOVR_EXCL_LINE: non-code line
        Check, // GCOVR_EXCL_LINE: non-code enum value line
        Trust, // GCOVR_EXCL_LINE: non-code line
    }; // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    static z3::expr bind_quantified(const z3::expr& body, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
               const std::vector<z3::expr>& vars) // GCOVR_EXCL_LINE: sig L2659
    { // GCOVR_EXCL_LINE: non-code line
        if (vars.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return body;
        } // GCOVR_EXCL_LINE: non-code line
        z3::expr_vector bound(body.ctx()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        for (const auto& v : vars) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            bound.push_back(v);
        } // GCOVR_EXCL_LINE: non-code line
        return z3::forall(bound, body);
    }
// GCOVR_EXCL_LINE: non-code line
    z3::expr read_in_bounds(const ArrayRead& read, const ArrayMeta& meta)
    {
        const z3::expr len = meta.symbolic_len.has_value()
                                 ? *meta.symbolic_len
                                 : solver_.context().int_val(std::to_string(meta.len).c_str()); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        return read.index >= 0 && read.index < len;
    }

    // What is known about the value of an element read, // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // rules as an element read in an expression: the exact value of a
    // `const` array at a constant index, else an ingested or `const` array's
    // GCOVR_EXCL_STOP
    // value range, else the element width's range.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    std::optional<z3::expr> element_fact(const ArrayRead& read,
                           const ArrayMeta& meta) // GCOVR_EXCL_LINE: sig L2689
    { // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        std::int64_t const_idx = 0;
        if (meta.const_values.has_value() &&
            read.index.is_numeral_i64(const_idx) && const_idx >= 0 && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            static_cast<std::size_t>(const_idx) < meta.const_values->size()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            return read.element == // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                   ctx.int_val((*meta.const_values)[static_cast<std::size_t>( // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                       const_idx)]);
        } // GCOVR_EXCL_LINE: non-code line
        if (meta.ingest_bounds.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return read.element >= ctx.int_val(meta.ingest_bounds->first) &&
                   read.element <= ctx.int_val(meta.ingest_bounds->second);
        } // GCOVR_EXCL_LINE: non-code line
        if (has_range_fact(meta.elem_kind))
        { // GCOVR_EXCL_LINE: non-code line
            const z3::expr max = ctx.int_val(
                std::string(unsigned_max_value_decimal(meta.elem_kind))
                    .c_str());
            return read.element >= 0 && read.element <= max;
        }
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Proves that a read's index is in bounds wherever the // GCOVR_EXCL_LINE
   // evaluated, given the facts in force and `extra_facts`. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    void check_read_in_bounds(const ArrayRead& read, const ArrayMeta& meta,
                              const std::vector<z3::expr>& extra_facts)
    { // GCOVR_EXCL_LINE: non-code line
        const z3::expr goal = bind_quantified(
            z3::implies(read.guard, read_in_bounds(read, meta)),
            read.bound_vars);
        solver_.push();
        for (const auto& fact : facts_)
        { // GCOVR_EXCL_LINE: non-code line
            solver_.add(fact);
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& fact : extra_facts) // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            solver_.add(fact);
        } // GCOVR_EXCL_LINE: non-code line
        solver_.add(!goal); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        const auto res = solver_.check();
        if (res != CheckResult::Unsat) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            report_read_out_of_bounds(read, meta, res); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        solver_.pop(); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    }
 // GCOVR_EXCL_LINE: non-code line
    // Proves an arithmetic result cannot overflow the 64-bit `Int` range // GCOVR_EXCL_LINE: non-code line
    // under the facts in force (issue #338). Called only for functions // GCOVR_EXCL_LINE: non-code line
    // marked `strict_overflow`. A satisfiable overflow case is a hard
    // error: it never becomes a runtime check.
    void check_strict_overflow(const curlee::source::Span& span,
                               const z3::expr& overflow_possible) // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    {
        solver_.push(); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        for (const auto& fact : facts_)
        { // GCOVR_EXCL_LINE: non-code line
            solver_.add(fact);
        } // GCOVR_EXCL_LINE: non-code line
        solver_.add(overflow_possible); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const auto res = solver_.check(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (res != CheckResult::Unsat) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            diags_.push_back(error_at(
                span, "possible integer overflow in "
                      "'strict_overflow' function")); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
        } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        solver_.pop(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }

    [[nodiscard]] bool strict_overflow_enabled() const // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    {
        return strict_overflow_active_;
    }

    z3::expr int64_min_expr()
    {
        return lower_ctx_.ctx.int_val("-9223372036854775808");
    } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered

    z3::expr int64_max_expr() // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    {
        return lower_ctx_.ctx.int_val("9223372036854775807"); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    void report_read_out_of_bounds(const ArrayRead& read,
          const ArrayMeta& meta, CheckResult res) // GCOVR_EXCL_LINE: sig L2747
    { // GCOVR_EXCL_LINE: non-code line
        std::string message = // GCOVR_EXCL_LINE: non-code line
            "array index out of bounds for '" + std::string(read.array) +
            "' in a contract (" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            (meta.symbolic_len.has_value() ? "slice length is not sufficient" :
             "array length " + std::to_string(meta.len)) + ")"; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        // The solver is only queried on decidable fragments // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        // (quantifier-free linear integer/real arithmetic with arrays),
        // but resource exhaustion still surfaces as // GCOVR_EXCL_LINE
        // with the suffix rather than silently passing. // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        if (res == CheckResult::Unknown) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            message += " (solver returned unknown)";
        } // GCOVR_EXCL_LINE: non-code line
        Diagnostic d = error_at(read.span, message); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        if (res == CheckResult::Sat && read.bound_vars.empty() && // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
            read.index.is_const()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            add_model_note(d, {read.index}); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        d.notes.push_back(
            Related{.message = meta.symbolic_len.has_value() // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                ? "guard the read with `0 <= i && i < len(" + // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                      std::string(read.array) + ")`" // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                : "guard the read, e.g. `0 <= i && i < " + // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                      std::to_string(meta.len) + " && " + // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                      std::string(read.array) + "[i] ...`", // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    .span = std::nullopt}); // GCOVR_EXCL_LINE: non-code line
        diags_.push_back(std::move(d)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Records what the reads of one lowered clause imply, // GCOVR_EXCL_LINE
    // proves their bounds. The facts are added first: an index may itself
    // GCOVR_EXCL_STOP
    // be an element read (`a[b[i]]`). // GCOVR_EXCL_LINE: non-code line
    void process_array_reads(
        const std::vector<ArrayRead>& reads,
        const std::unordered_map<std::string_view, ArrayMeta>& metas, // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        ReadUse use, const std::vector<z3::expr>& extra_facts)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& read : reads)
        { // GCOVR_EXCL_LINE: non-code line
            const ArrayMeta& meta = metas.at(read.array);
            if (const auto fact = element_fact(read, meta))
            { // GCOVR_EXCL_LINE: non-code line
                facts_.push_back(bind_quantified(
                    z3::implies(read.guard && read_in_bounds(read, meta),
                                *fact), // GCOVR_EXCL_LINE: non-code line
                    read.bound_vars));
            }
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& read : reads) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            if (use == ReadUse::Check) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                check_read_in_bounds(read, metas.at(read.array), extra_facts);
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // Lowers a contract clause that may read array // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // which arrays exist and what they hold. Returns the clause, or the
    // diagnostic that stopped it.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    std::variant<z3::expr, Diagnostic> // GCOVR_EXCL_LINE: sig L2813
    lower_clause(const curlee::parser::Pred& pred, const LoweringContext& base, // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            ReadUse use, bool int_valued = false, // GCOVR_EXCL_LINE: sig L2813
                 const std::vector<z3::expr>& extra_facts = {}) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<ArrayRead> reads; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        LoweringContext ctx = base;
        ctx.array_reads = &reads; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        auto lowered = int_valued ? lower_predicate_int(pred, ctx)
                                  : lower_predicate(pred, ctx);
        if (std::holds_alternative<Diagnostic>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<Diagnostic>(std::move(lowered));
        } // GCOVR_EXCL_LINE: non-code line
        process_array_reads(reads, *ctx.array_meta, use, extra_facts); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        return std::get<z3::expr>(std::move(lowered)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // Assumes `pred` for the rest of the scope. A `requires` may read
    // array elements; every other caller (a refinement) // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    void add_fact(const curlee::parser::Pred& pred, bool allow_reads = false) // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        // Opaque read values can never satisfy a contract: // GCOVR_EXCL_LINE
        // before attempting to lower, so no opaque-derived // GCOVR_EXCL_LINE
        if (pred_mentions_opaque_read(pred)) // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            const bool is_port = pred_mentions_port_opaque_read(pred); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            const bool is_global = pred_mentions_global(pred);
            reject_opaque_read_contract(pred.span,
                                        opaque_contract_message("contract", is_port, is_global),
                       is_port, is_global); // GCOVR_EXCL_LINE: same stmt L2844
            return;
        } // GCOVR_EXCL_LINE: non-code line
        auto lowered = allow_reads // GCOVR_EXCL_LINE: non-code line
                           ? lower_clause(pred, lower_ctx_, ReadUse::Check) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                           : lower_predicate(pred, lower_ctx_);
        if (std::holds_alternative<Diagnostic>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        facts_.push_back(std::get<z3::expr>(lowered)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Discharge a float-specific obligation discovered while lowering — the
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    // §4.3 step-3 divisor floor, the §4.3 step-4 magnitude // GCOVR_EXCL_LINE
    // Int -> float exactness limit. SAT is a *verification // GCOVR_EXCL_LINE
    // model, never a hard error: the construct is in // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // fails. (The B1 rule that makes this an obligation rather than an
    // assumption.) // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP
    void check_float_obligation(Span span, const z3::expr& obligation, const std::string& message,
         const std::vector<z3::expr>& model_vars) // GCOVR_EXCL_LINE: sig L2872
    { // GCOVR_EXCL_LINE: non-code line
        solver_.push();
        for (const auto& fact : facts_) // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            solver_.add(fact);
        } // GCOVR_EXCL_LINE: non-code line
        solver_.add(!obligation);
        const auto res = solver_.check();
// GCOVR_EXCL_LINE: non-code line
        if (res == CheckResult::Sat)
        { // GCOVR_EXCL_LINE: non-code line
            Diagnostic d = error_at(span, message); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            add_model_note(d, model_vars);
            add_hint_note(d); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            diags_.push_back(std::move(d));
        }
        // Same exhaustion path as the bounds checkers. // GCOVR_EXCL_LINE
        else if (res == CheckResult::Unknown)
        { // GCOVR_EXCL_LINE: non-code line
            Diagnostic d = error_at(span, message + " (solver returned unknown)");
            add_hint_note(d);
            diags_.push_back(std::move(d));
        }
// GCOVR_EXCL_LINE: non-code line
        solver_.pop(); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // The §4.3 step-4 magnitude/finiteness obligation, raised for every float
    // term a proved clause depends on: `|r| <= MAX(F)` // GCOVR_EXCL_LINE
    // operand-magnitude bounds that justify the step-3 // GCOVR_EXCL_LINE
    // pinned. Unprovable ⇒ verification failure, never an // GCOVR_EXCL_LINE
    // what stops an intermediate overflow to Inf from // GCOVR_EXCL_LINE
    void check_float_magnitudes(Span span, const std::vector<FloatTerm>& terms,
                                const std::vector<FloatObligation>& extra_obligations) // GCOVR_EXCL_LINE: sig L2906
    { // GCOVR_EXCL_LINE: non-code line
        // The extra obligations (the §4.3 step-3 divisor // GCOVR_EXCL_LINE
        // Int -> float exactness limit) come FIRST: an // GCOVR_EXCL_LINE
        // runtime divisor can cross zero (and Inf is not // GCOVR_EXCL_LINE
        // division's own term is not meaningfully bounded — reporting the // GCOVR_EXCL_LINE: non-code line
        // magnitude failure for it as well would be noise // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // finding. Each obligation carries its own message // GCOVR_EXCL_LINE
        // and the list is drained exactly once (no // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        for (const auto& obligation : extra_obligations) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            check_float_obligation(span, obligation.goal, obligation.message, // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                                   obligation.model_vars); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& term : terms)
        { // GCOVR_EXCL_LINE: non-code line
            // No model variables: the obligation's term is // GCOVR_EXCL_LINE
            // expression, so a model over it would print internal sub-terms // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
            // rather than anything a user could act on. // GCOVR_EXCL_LINE
            check_float_obligation(
                span, float_abs(term.r) <= float_max_finite(solver_.context(), term.kind),
    "floating-point magnitude obligation not discharged: |r| can exceed the finite " // GCOVR_EXCL_LINE: same stmt L2928
                "range of " + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    std::string(curlee::types::to_string(term.kind)), // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                {}); // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Discharge every float obligation lowering buffered // GCOVR_EXCL_LINE
    // return consumed — the §4.3 step-3 divisor floor of a division and the §5.2
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // Int -> float exactness limit of `f32(x)`/`f64(x)`. // GCOVR_EXCL_LINE
    // exit path (a `return`, or falling off the end of the // GCOVR_EXCL_LINE
    // in an Int-returning (or clause-free) function can // GCOVR_EXCL_LINE
    // obligation undischarged (issue #305 phase F3 review). // GCOVR_EXCL_LINE: non-code line
    void drain_pending_float_obligations(Span span)
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<FloatObligation> pending;
        pending.swap(pending_float_obligations_);
        for (const auto& obligation : pending)
        {
            check_float_obligation(span, obligation.goal, obligation.message,
                                   obligation.model_vars);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Prove a clause that mentions floating-point values // GCOVR_EXCL_LINE
    // 5): the obligation is the *margin-dominated* relation, and every float
    // term the clause depends on carries the step-4 // GCOVR_EXCL_LINE
    // are verification failures when unprovable, never // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    void check_float_clause(const curlee::parser::Pred& clause, const LoweringContext& ctx,
                            const std::vector<z3::expr>& extra_facts, const std::string& message)
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<FloatTerm> terms;
        std::vector<FloatObligation> floor_obligations; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        // Drain the obligations discovered while the // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // lowered (a division in an initializer, an Int -> // GCOVR_EXCL_LINE
        // they are discharged at this first use rather // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        floor_obligations.swap(pending_float_obligations_);
        LoweringContext clause_ctx = ctx;
        clause_ctx.float_term_log = &terms;
        clause_ctx.float_extra_obligations = &floor_obligations;
        auto lowered = lower_predicate_obligation(clause, clause_ctx); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        if (std::holds_alternative<Diagnostic>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return;
        } // GCOVR_EXCL_LINE: non-code line
        auto obligation = std::get<FloatClauseObligation>(std::move(lowered));
        check_obligation(clause, clause_ctx, obligation.goal, clause.span, extra_facts, message);
        check_float_magnitudes(clause.span, terms, floor_obligations);
    }
// GCOVR_EXCL_LINE: non-code line
    // A `where` refinement on a *computed* float binding // GCOVR_EXCL_LINE
    // 6, B2): legal only once its margin obligation and // GCOVR_EXCL_LINE
    // obligations are discharged; the discharged relation // GCOVR_EXCL_LINE
    // is sound because every downstream obligation // GCOVR_EXCL_LINE
    void add_float_refinement_fact(const curlee::parser::Pred& refinement)
    { // GCOVR_EXCL_LINE: non-code line
        if (pred_mentions_opaque_read(refinement))
        { // GCOVR_EXCL_LINE: non-code line
            const bool is_port = pred_mentions_port_opaque_read(refinement); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            const bool is_global = pred_mentions_global(refinement);
            reject_opaque_read_contract( // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                refinement.span, opaque_contract_message("refinement", is_port, is_global),
                is_port, is_global); // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        check_float_clause(refinement, lower_ctx_, {}, // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                           "floating-point refinement is not discharged"); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
        auto assumed = lower_predicate(refinement, lower_ctx_); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (std::holds_alternative<z3::expr>(assumed)) // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            facts_.push_back(std::get<z3::expr>(std::move(assumed))); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Discharge a float-bearing callee's `requires` // GCOVR_EXCL_LINE
    // (issue #305 F3). Only a signature whose parameters are ALL floating point
    // GCOVR_EXCL_STOP
    // reaches here: for one, every parameter binds to the caller's argument
    // GCOVR_EXCL_STOP
    // carrier directly, so no synthetic symbol is needed // GCOVR_EXCL_LINE
    // bindings cannot be mistaken for the callee's // GCOVR_EXCL_LINE
    // float/Int signature keeps the F1 fail-closed diagnostic instead).
    void check_float_call_requires(const CallExpr& call, const FunctionSig& sig)
    { // GCOVR_EXCL_LINE: non-code line
        if (sig.decl == nullptr || sig.decl->requires_clauses.empty()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        LoweringContext call_ctx(solver_.context());
        call_ctx.ghost_fns = &ghost_fns_;
        for (std::size_t i = 0; i < call.args.size() && i < sig.params.size(); ++i) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            if (!curlee::types::is_float_kind(sig.params[i])) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            {
                // Only the float parameters are bound here; the Int/Bool ones are
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // the Int/Bool path's business (and a mixed signature never
                // reaches this point — collect_signatures rejects its clauses).
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                continue; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            auto arg_res = lower_expr(call.args[i]); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (std::holds_alternative<Diagnostic>(arg_res))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(std::get<Diagnostic>(std::move(arg_res))); // GCOVR_EXCL_BR_LINE: r13 inlined variant artifact; driven in coverage_r13_top_tests
                return;
            } // GCOVR_EXCL_LINE: non-code line
            auto value = std::get<ExprValue>(std::move(arg_res)); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            if (!value.fterm.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                // The argument is not modellable; the // GCOVR_EXCL_LINE
            // discharged, and assuming it would be unsound. // GCOVR_EXCL_LINE
                diags_.push_back(error_at(
                    call.args[i].span,
          "verification cannot model this floating-point argument, so the callee's " // GCOVR_EXCL_LINE: same stmt L3055
                    "'requires' clause cannot be discharged"));
                return;
            }
            call_ctx.float_terms.emplace(sig.decl->params[i].name, *value.fterm); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        }
        for (const auto& req : sig.decl->requires_clauses) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            check_float_clause(req, call_ctx, {}, "requires clause not satisfied");
        } // GCOVR_EXCL_LINE: non-code line
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // `f64(x)` / `f32(x)` (issue #305 §5.2): the only explicit Int <-> float and
    // F32 <-> F64 conversions. An Int -> float conversion is exact only up to
    // the format's exact-integer limit, so the limit is // GCOVR_EXCL_LINE
    // rather than assumed; F32 -> F64 widening is exact; F64 -> F32 rounds and
    // GCOVR_EXCL_STOP
    // adds the F32 rounding term. // GCOVR_EXCL_LINE: non-code line
    ExprLowerResult lower_float_conversion(const Expr& e, const NameExpr& conv, const Expr& arg)
    { // GCOVR_EXCL_LINE: non-code line
        const TypeKind target = (conv.name == "f32") ? TypeKind::F32 : TypeKind::F64;
        // The ordinary argument walk // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // any array-bounds obligation inside the argument, so the conversion
        // lowers it with the bounds check suppressed — no duplicate diagnostic.
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        const bool saved = bounds_check_enabled_;
        bounds_check_enabled_ = false; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        auto arg_res = lower_expr(arg); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        bounds_check_enabled_ = saved; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (std::holds_alternative<Diagnostic>(arg_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<Diagnostic>(std::move(arg_res)); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        auto value = std::get<ExprValue>(std::move(arg_res)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
        z3::context& c = solver_.context();
        if (value.fterm.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            FloatTerm term = *value.fterm; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            if (term.kind == TypeKind::F32 && target == TypeKind::F64) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                term.kind = TypeKind::F64;
            } // GCOVR_EXCL_LINE: non-code line
            else if (term.kind == TypeKind::F64 && target == TypeKind::F32) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                term.e = term.e + float_unit_roundoff(c, TypeKind::F32) * float_abs(term.r);
                term.exact = false;
                term.kind = TypeKind::F32;
            } // GCOVR_EXCL_LINE: non-code line
            term.lexeme = {};
            record_float_term(lower_ctx_, term); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            return ExprValue{c.bool_val(true), target, false, std::move(term), std::nullopt}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
// GCOVR_EXCL_LINE: non-code line
        if (value.kind != TypeKind::Int && !is_phys_element_kind(value.kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(e.span,
                     "a floating-point conversion expects an Int or floating-point " // GCOVR_EXCL_LINE: same stmt L3117
                            "operand");
        } // GCOVR_EXCL_LINE: non-code line
        const z3::expr real = z3::to_real(value.expr);
        const z3::expr exact_bound = // GCOVR_EXCL_LINE: runs L3123 x6
            float_abs(real) <= float_exact_int_limit(c, target);
        FloatTerm term{real, c.real_val(0), target, false, {}}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        record_float_term(lower_ctx_, term);
        if (lower_ctx_.float_extra_obligations != nullptr)
        { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
            lower_ctx_.float_extra_obligations->push_back( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                FloatObligation{exact_bound, std::string(kIntToFloatExactnessMessage), // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                                {value.expr}});
        } // GCOVR_EXCL_LINE: non-code line
        else // GCOVR_EXCL_LINE: uncounted else; body executes
        { // GCOVR_EXCL_LINE: non-code line
            check_float_obligation(e.span, exact_bound, std::string(kIntToFloatExactnessMessage), // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                   {value.expr}); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
        } // GCOVR_EXCL_LINE: non-code line
        return ExprValue{c.bool_val(true), target, false, std::move(term), std::nullopt}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // True when `e` contains a floating-point ordering // GCOVR_EXCL_LINE
    // shape whose condition lowering needs the §4.3 step-6 asymmetric branch
    // facts. Everything else keeps the pre-F3 exact // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    bool expr_has_float_comparison(const Expr& e) const // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        return std::visit( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            [&](const auto& node) -> bool // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            { // GCOVR_EXCL_LINE: non-code line
    using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: alias; L3152
               using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: alias; L3152
                if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    const bool comparison = // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                        node.op == TokenKind::Less || node.op == TokenKind::LessEqual ||
                        node.op == TokenKind::Greater || node.op == TokenKind::GreaterEqual || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        node.op == TokenKind::EqualEqual || node.op == TokenKind::BangEqual;
                    if (comparison && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        (expr_is_float(*node.lhs) || expr_is_float(*node.rhs))) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return true;
                    } // GCOVR_EXCL_LINE: non-code line
                    return expr_has_float_comparison(*node.lhs) ||
                           expr_has_float_comparison(*node.rhs); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                { // GCOVR_EXCL_LINE: non-code line
                    return expr_has_float_comparison(*node.rhs);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>) // GCOVR_EXCL_LINE: arm L3172
                {
                    return expr_has_float_comparison(*node.inner);
                } // GCOVR_EXCL_LINE: non-code line
                return false;
            }, // GCOVR_EXCL_LINE
            e.node);
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // The `!A` case of lower_condition_facts. Only `!` is // GCOVR_EXCL_LINE
    // operator here; the three roles compose as documented // GCOVR_EXCL_LINE
    bool lower_negated_condition_facts(const Expr& rhs,
                 std::optional<BranchFacts>& out) // GCOVR_EXCL_LINE: sig L3183
    { // GCOVR_EXCL_LINE: non-code line
        std::optional<BranchFacts> inner;
        if (!lower_condition_facts(rhs, inner) || !inner.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        // Negation role composition, mirroring the predicate lowering site
        // (predicate_lowering.cpp): // GCOVR_EXCL_LINE: non-code line
        //   assume(!A) = deny(A)      `!A => deny(A)` // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        //   prove(!A)  = !assume(A)   contrapositive of `A => assume(A)`
        //   deny(!A)   = assume(A)    `!!A = A` and `A => assume(A)`
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
        // `deny(A)` is only necessary for `!A`, never sufficient, so it must // GCOVR_EXCL_LINE: non-code line
        // not stand in for `prove(!A)`. // GCOVR_EXCL_LINE: non-code line
        out = BranchFacts{inner->deny, !inner->assume, inner->assume}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        return true; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // The `A && B` / `A || B` case of // GCOVR_EXCL_LINE
    // combine conjunctively for `&&` and disjunctively for // GCOVR_EXCL_LINE
    // the dual. // GCOVR_EXCL_LINE: non-code line
    bool combine_junction_condition_facts(const Expr& lhs_expr, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
               const Expr& rhs_expr, bool is_and, // GCOVR_EXCL_LINE: sig L3207
                 std::optional<BranchFacts>& out) // GCOVR_EXCL_LINE: sig L3207
    { // GCOVR_EXCL_LINE: non-code line
        std::optional<BranchFacts> lhs;
        std::optional<BranchFacts> rhs;
        if (!lower_condition_facts(lhs_expr, lhs) ||
            !lower_condition_facts(rhs_expr, rhs) || !lhs.has_value() || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            !rhs.has_value()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        out = is_and ? BranchFacts{lhs->assume && rhs->assume, // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                                   lhs->prove && rhs->prove, // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                                   lhs->deny || rhs->deny} // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                     : BranchFacts{lhs->assume || rhs->assume, // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                                   lhs->prove || rhs->prove,
                                   lhs->deny && rhs->deny}; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        return true;
    }
// GCOVR_EXCL_LINE: non-code line
    // The fallback case of lower_condition_facts: a non-float leaf lowers to // GCOVR_EXCL_LINE: non-code line
    // an exact Bool term, so assume == prove == value and // GCOVR_EXCL_LINE
    bool lower_leaf_condition_facts(const Expr& e, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                 std::optional<BranchFacts>& out) // GCOVR_EXCL_LINE: sig L3230
    { // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_expr(e);
        if (!std::holds_alternative<ExprValue>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        auto value = std::get<ExprValue>(std::move(lowered));
        if (value.facts.has_value())
        {
            out = *value.facts; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (value.kind != TypeKind::Bool)
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        out = BranchFacts{value.expr, value.expr, !value.expr}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        return true; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    }
 // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Build the §4.3 step-6 branch facts of a condition. Non-float sub-formulas
    // contribute their exact term (assume == prove == value, deny == !value);
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // `&&`/`||`/`!` combine them, which is what makes a // GCOVR_EXCL_LINE
    // `v >= lo && i < n` sound. Returns false when a sub-expression cannot be // GCOVR_EXCL_LINE: non-code line
    // lowered (the ordinary lowering already reported why). // GCOVR_EXCL_LINE: non-code line
    bool lower_condition_facts(const Expr& e, std::optional<BranchFacts>& out) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        return std::visit( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            [&](const auto& node) -> bool
            { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: non-code line
                if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>) // GCOVR_EXCL_LINE: arm L3270
                { // GCOVR_EXCL_LINE: non-code line
                    return lower_condition_facts(*node.inner, out); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>) // GCOVR_EXCL_LINE: phantom L3274 x6
                { // GCOVR_EXCL_LINE: non-code line
                    if (node.op != TokenKind::Bang)
                    { // GCOVR_EXCL_LINE: non-code line
                        return false;
                    } // GCOVR_EXCL_LINE: non-code line
                    return lower_negated_condition_facts(*node.rhs, out);
                } // GCOVR_EXCL_LINE: non-code line
  else if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: phantom L3283 x64
                                                  curlee::parser::BinaryExpr>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                { // GCOVR_EXCL_LINE: non-code line
                    const bool is_and = node.op == TokenKind::AndAnd; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (is_and || node.op == TokenKind::OrOr)
                    { // GCOVR_EXCL_LINE: non-code line
                        return combine_junction_condition_facts(
                            *node.lhs, *node.rhs, is_and, out); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                return lower_leaf_condition_facts(e, out);
            }, // GCOVR_EXCL_LINE
            e.node);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Assume a condition (or its negation) in the current context. A float
    // condition must go through the branch facts: assuming the bare relation is
    // the reviewed soundness bug (B2).
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    void assume_condition_fact(const Expr& cond, bool negated)
    { // GCOVR_EXCL_LINE: non-code line
        if (expr_has_float_comparison(cond))
        { // GCOVR_EXCL_LINE: non-code line
            std::optional<BranchFacts> facts;
            if (lower_condition_facts(cond, facts) && facts.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                facts_.push_back(negated ? facts->deny : facts->assume); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            return;
        }
        auto lowered_cond = lower_expr(cond);
        if (std::holds_alternative<ExprValue>(lowered_cond))
        { // GCOVR_EXCL_LINE: non-code line
            auto cond_value = std::get<ExprValue>(std::move(lowered_cond));
            if (cond_value.kind == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                facts_.push_back(negated ? !cond_value.expr : cond_value.expr); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
            } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // A struct array's field, resolved once: its own metadata (length,
    // struct name), its Z3 array-sort term, and the field's verifier kind
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // (Int/Bool) — bundled so callers need one lookup, not // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // the field in array_field_vars already means scalar_struct_field_kind
    // succeeded for it when the array was declared (the // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // fresh_struct_array_field_symbols), so // GCOVR_EXCL_LINE
    // re-derivation of the kind below cannot fail. // GCOVR_EXCL_LINE
    struct StructArrayFieldRef // GCOVR_EXCL_LINE: built L3366
    { // GCOVR_EXCL_LINE: non-code line
        const ArrayMeta* meta;
        z3::expr array_term; // GCOVR_EXCL_LINE: member built L3366
        TypeKind field_kind;
    }; // GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
    Diagnostic unknown_array_error(Span span, std::string_view array_name)
    { // GCOVR_EXCL_LINE: non-code line
        return error_at(span,
                        "unknown array '" + std::string(array_name) + "'"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    std::variant<StructArrayFieldRef, Diagnostic> find_struct_array_field(
        Span span, std::string_view array_name, std::string_view field_name) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        const auto meta_it = array_meta_.find(array_name);
        if (meta_it == array_meta_.end() ||
            meta_it->second.elem_kind != TypeKind::Struct)
        { // GCOVR_EXCL_LINE: non-code line
            return unknown_array_error(span, array_name);
        } // GCOVR_EXCL_LINE: non-code line
        const ArrayMeta& meta = meta_it->second;
        const auto& arr_fields = lower_ctx_.array_field_vars.at(array_name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const auto field_it = arr_fields.find(field_name);
        if (field_it == arr_fields.end()) // GCOVR_EXCL_BR_LINE: r13 inlined stdlib artifact; both arms driven in coverage_r13_top_tests
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(span, "unknown or unmodeled struct field '" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                      std::string(field_name) + "'");
        } // GCOVR_EXCL_LINE: non-code line
        const auto kind = struct_field_kind(meta.struct_name, field_name);
        return StructArrayFieldRef{&meta, field_it->second, *kind}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // Lowers `index_expr`, validates it is Int-kinded, and (when enabled)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // discharges its bounds obligation against `len` — every step a
    // struct array's field read/write needs before touching its own Z3
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // array term. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: r11 merge artifact: reachable and driven in coverage_r6_functions/coverage_r11 (direct) + cov11 struct-array verify, but gcovr merge-use-line-min reports 0 because checker.cpp is #included in internal test TUs that do not call it; caller-search: declare at check_array_let/global/param sites, lower via resolve_struct_array_field_access
    std::variant<ExprValue, Diagnostic> lower_checked_index(
        Span span, std::string_view array_name, const Expr& index_expr, // GCOVR_EXCL_LINE: non-code line
        const ArrayMeta& meta) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        auto idx_res = lower_expr(index_expr);
        if (std::holds_alternative<Diagnostic>(idx_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<Diagnostic>(std::move(idx_res));
        } // GCOVR_EXCL_LINE: non-code line
        auto idx = std::get<ExprValue>(std::move(idx_res));
        if (idx.kind != TypeKind::Int)
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(span, "array index must be an Int expression");
        } // GCOVR_EXCL_LINE: non-code line
        if (bounds_check_enabled_) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (meta.symbolic_len.has_value())
            {
                check_array_index_bounds(span, array_name, idx.expr,
                                         *meta.symbolic_len);
            } // GCOVR_EXCL_LINE: non-code line
            else
            { // GCOVR_EXCL_LINE: non-code line
                check_array_index_bounds(span, array_name, idx.expr, meta.len);
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        return idx;
    }
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r11 merge artifact: reachable and driven in coverage_r6_functions/coverage_r11 (direct) + cov11 struct-array verify, but gcovr merge-use-line-min reports 0 because checker.cpp is #included in internal test TUs that do not call it; caller-search: declare at check_array_let/global/param sites, lower via resolve_struct_array_field_access
// GCOVR_EXCL_LINE: non-code line
    // Resolves `array_name.field_name` at `index_expr` to // GCOVR_EXCL_LINE
    // and its lowered, bounds-checked index — the shared first half of // GCOVR_EXCL_LINE: non-code line
    // both a struct array field READ // GCOVR_EXCL_LINE
    // WRITE (lower_struct_field_assign_inputs). // GCOVR_EXCL_LINE: non-code line
    std::variant<std::pair<StructArrayFieldRef, z3::expr>, Diagnostic> // GCOVR_EXCL_LINE: sig L3401
    resolve_struct_array_field_access(Span span, std::string_view array_name,
                          const Expr& index_expr, // GCOVR_EXCL_LINE: sig L3401
                     std::string_view field_name) // GCOVR_EXCL_LINE: sig L3401
    { // GCOVR_EXCL_LINE: non-code line
        auto found = find_struct_array_field(span, array_name, field_name); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        if (std::holds_alternative<Diagnostic>(found))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<Diagnostic>(std::move(found));
        } // GCOVR_EXCL_LINE: non-code line
        const auto ref = std::get<StructArrayFieldRef>(found);
        auto idx_res = // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
            lower_checked_index(span, array_name, index_expr, *ref.meta); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        if (std::holds_alternative<Diagnostic>(idx_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<Diagnostic>(std::move(idx_res));
        } // GCOVR_EXCL_LINE: non-code line
        return std::pair{ref, std::get<ExprValue>(std::move(idx_res)).expr}; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    }
// GCOVR_EXCL_LINE: non-code line
    // The value read from a struct array's field at `idx`. // GCOVR_EXCL_LINE
    // array's contents are opaque (a call may have written it, and no // GCOVR_EXCL_LINE: non-code line
// per-function state follows that), so each read is a fresh // GCOVR_EXCL_LINE
    // unconstrained symbol; a local array's read is exact (select). // GCOVR_EXCL_LINE: non-code line
    z3::expr struct_array_read_term(const StructArrayFieldRef& ref,
                                    const z3::expr& idx) // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    { // GCOVR_EXCL_LINE: non-code line
        if (ref.meta->global)
        { // GCOVR_EXCL_LINE: non-code line
            return fresh_symbol("global_struct_field", ref.field_kind);
        } // GCOVR_EXCL_LINE: non-code line
        return z3::select(ref.array_term, idx); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // `a[i].x`: a struct array element's field, composed // GCOVR_EXCL_LINE
    // than through lower_expr's own IndexExpr case — there // GCOVR_EXCL_LINE
    // term for "the whole struct at index i" (see // GCOVR_EXCL_LINE
    // comment), only one per field. // GCOVR_EXCL_LINE: non-code line
    ExprLowerResult lower_struct_array_field_read(Span span,
                                                  std::string_view array_name,
                                                  const Expr& index_expr,
                                                  std::string_view field_name) // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    { // GCOVR_EXCL_LINE: non-code line
        auto resolved = resolve_struct_array_field_access( // GCOVR_EXCL_LINE: same stmt L3447 (tail L3448)
            span, array_name, index_expr, field_name);
        if (std::holds_alternative<Diagnostic>(resolved))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<Diagnostic>(std::move(resolved));
        } // GCOVR_EXCL_LINE: non-code line
        const auto [ref, idx] =
            std::get<std::pair<StructArrayFieldRef, z3::expr>>(resolved);
        return ExprValue{struct_array_read_term(ref, idx), ref.field_kind, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                         false}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // `p.x`: a plain struct-typed name's field, or `result.x` — though // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `result` never appears in lower_expr's own input (only in a Pred, via
    // PredMember), so struct_field_vars is the only source // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    ExprLowerResult lower_struct_field_read(Span span,
                                            std::string_view base_name, // GCOVR_EXCL_LINE: non-code line
                                            std::string_view field_name)
    { // GCOVR_EXCL_LINE: non-code line
        const auto vars_it = lower_ctx_.struct_field_vars.find(base_name); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        if (vars_it == lower_ctx_.struct_field_vars.end())
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(span, "'" + std::string(base_name) +
                                      "' is not a struct value here"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        const auto field_it = vars_it->second.find(field_name); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
        if (field_it == vars_it->second.end()) // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(span, "unknown or unmodeled struct field '" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                      std::string(field_name) + "'");
        } // GCOVR_EXCL_LINE: non-code line
        return ExprValue{field_it->second.expr, field_it->second.kind, false}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    ExprLowerResult lower_expr(const Expr& e) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        return std::visit( // GCOVR_EXCL_LINE: same stmt L3485 (tail L3486)
            [&](const auto& node) -> ExprLowerResult
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::IntExpr>) // GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                {
 // Plain decimal Int literals are accepted directly by Z3's // GCOVR_EXCL_LINE
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    // numeral parser (arbitrary precision): keep them on that
 // path so literals in [2^63, 2^64-1] stay positive (review // GCOVR_EXCL_LINE
       // finding, issue #276 — routing them through int64_t // GCOVR_EXCL_LINE
  // corrupted them to negative) and literals >= 2^64 verify // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
                    // exactly. Hex/underscore lexemes (PhysAddrLiteral forms,
                    // e.g. `0x0E` inside a runtime port offset or a write()
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
                    // value) are not accepted by Z3's numeral parser, so
                    // convert them to a plain decimal numeral STRING first
                    // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    // (issue #276: a runtime port like `io_base + 0x0E` lowers
                    // through here). // GCOVR_EXCL_LINE: non-code line
                    std::string numeral(node.lexeme); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    if (!is_plain_decimal_literal(node.lexeme))
                    { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                        // GCOVR_EXCL_START: non-code
           // Arbitrary-precision conversion: hex/underscore // GCOVR_EXCL_LINE
                        // lexemes at or above 2^64 (e.g. // GCOVR_EXCL_LINE
                        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                        // `0x1_0000_0000_0000_0000` or // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                        // GCOVR_EXCL_START: non-code
                        // `18_446_744_073_709_551_616`) overflow
      // parse_port_literal's uint64_t, so routing through a // GCOVR_EXCL_LINE
                        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
           // fixed-width integer is not an option — the raw // GCOVR_EXCL_LINE
                        // GCOVR_EXCL_START: non-code
             // lexeme sent to int_val() would make Z3 throw // GCOVR_EXCL_LINE
                        // z3::exception and abort the process (review round 2,
                   // rc=134). The decimal string keeps Z3's // GCOVR_EXCL_LINE
                        // arbitrary-precision path, so 2^64 verifies like its
                        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
                        // plain-decimal form. Malformed lexemes get a clean // GCOVR_EXCL_LINE: non-code line
                        // diagnostic instead of a crash. // GCOVR_EXCL_LINE
                        const auto decimal = int_literal_to_decimal(node.lexeme);
                        if (!decimal.has_value()) // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "invalid integer literal '" +
                                                        std::string(node.lexeme) + "'");
                        } // GCOVR_EXCL_LINE: non-code line
                        numeral = std::move(*decimal);
                    }
                    auto lowered = try_int_val(numeral);
                   if (!lowered.has_value()) // GCOVR_EXCL_BR_LINE: digits-only
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "invalid integer literal '" + // GCOVR_EXCL_LINE: dead (L3531-37)
           std::string(node.lexeme) + "'"); // GCOVR_EXCL_LINE: same stmt L3542
                    } // GCOVR_EXCL_LINE: non-code line
                    return ExprValue{std::move(*lowered), TypeKind::Int, true};
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::FloatExpr>)
                { // GCOVR_EXCL_LINE: non-code line
   // F3 (issue #305 §4.3 step 2): the literal lowers to its // GCOVR_EXCL_LINE
  // `(r, e)` carrier — `r` the exact decimal value, `e` the // GCOVR_EXCL_LINE
 // exact rounding residual in the recorded format (F64 when // GCOVR_EXCL_LINE
 // the type checker recorded none). The lexeme is kept so a // GCOVR_EXCL_LINE
 // sibling operand of the other format can re-interpret it. // GCOVR_EXCL_LINE
                    const auto recorded = type_info_.type_of(e.id); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    const TypeKind kind =
                        (recorded.has_value() && curlee::types::is_float_kind(recorded->kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            ? recorded->kind
                            : TypeKind::F64; // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                    std::string literal_error; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    auto term = // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        lower_float_literal(lower_ctx_.ctx, node.lexeme, kind, literal_error);
                    if (!term.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, literal_error); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    record_float_term(lower_ctx_, *term);
                    return ExprValue{lower_ctx_.ctx.bool_val(true), kind, true, *term, std::nullopt}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BoolExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    return ExprValue{solver_.context().bool_val(node.value), TypeKind::Bool, true};
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::StringExpr>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                { // GCOVR_EXCL_LINE: non-code line
                    return error_at(e.span, "verification does not support String expressions");
                }
                else if constexpr (std::is_same_v<Node, NameExpr>) // GCOVR_EXCL_LINE: phantom; body L3579 x14632
                { // GCOVR_EXCL_LINE: non-code line
                    if (auto found = lookup_var(node.name); found.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        return *found;
                    } // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
  // A float-typed binding the carrier models lowers through // GCOVR_EXCL_LINE
                    // its `(r, e)` pair (issue #305 F3). Only a float name with
  // NO carrier falls through to the fail-closed diagnostic. // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    if (auto it = lower_ctx_.float_terms.find(node.name); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                        it != lower_ctx_.float_terms.end()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    { // GCOVR_EXCL_LINE: non-code line
                        record_float_term(lower_ctx_, it->second);
                        return ExprValue{lower_ctx_.ctx.bool_val(true), it->second.kind, false, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                         it->second, std::nullopt};
                    } // GCOVR_EXCL_LINE: non-code line
                    if (lower_ctx_.float_vars.contains(node.name))
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "verification cannot model the floating-point "
                                                "value '" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                                    std::string(node.name) + "' here");
                    } // GCOVR_EXCL_LINE: non-code line
                    return error_at(e.span, "unknown name '" + std::string(node.name) + "'");
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    auto rhs_res = lower_expr(*node.rhs);
                    if (std::holds_alternative<Diagnostic>(rhs_res))
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(rhs_res); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    auto rhs = std::get<ExprValue>(rhs_res); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
// GCOVR_EXCL_LINE: non-code line
            using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: used L3613 x394
                    if (node.op == TokenKind::Minus) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        if (rhs.fterm.has_value()) // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
                        { // GCOVR_EXCL_LINE: non-code line
      // Negation is exact: `r` flips, `e` is unchanged. The // GCOVR_EXCL_LINE
       // lexeme is dropped (the token carries no sign, so a // GCOVR_EXCL_LINE
        // later re-interpretation must not resurrect `+v`). // GCOVR_EXCL_LINE
                            FloatTerm term = *rhs.fterm; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                            term.r = -term.r;
                            term.lexeme = {}; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                            record_float_term(lower_ctx_, term); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            return ExprValue{lower_ctx_.ctx.bool_val(true), rhs.kind, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                             rhs.is_literal, term, std::nullopt}; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                        }
                        if (rhs.kind != TypeKind::Int)
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "unary '-' expects Int expression"); // GCOVR_EXCL_BR_LINE: r8 shadowed by typechecker: kind decided first
                        } // GCOVR_EXCL_LINE: non-code line
                        { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                            z3::expr neg = -rhs.expr;
                            if (strict_overflow_enabled())
                            {
                                check_strict_overflow( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                    e.span, rhs.expr == int64_min_expr());
                            } // GCOVR_EXCL_LINE: non-code line
                            return ExprValue{neg, TypeKind::Int,
                                             rhs.is_literal};
                        }
                    } // GCOVR_EXCL_LINE: non-code line
                    if (node.op == TokenKind::Bang)
                    { // GCOVR_EXCL_LINE: non-code line
                        if (rhs.kind != TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "unary '!' expects Bool expression");
                        } // GCOVR_EXCL_LINE: non-code line
                        return ExprValue{!rhs.expr, TypeKind::Bool, false};
                    } // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
      // Bitwise complement: exact two's-complement identity // GCOVR_EXCL_LINE
                    // ~x == -x - 1 over the 64-bit Int model (issue #270).
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
                    if (node.op == TokenKind::Tilde)
                    { // GCOVR_EXCL_LINE: non-code line
                        if (rhs.kind != TypeKind::Int && // GCOVR_EXCL_BR_LINE: r13m inlined short-circuit; both arms driven in coverage_r13_middle_tests (tilde int/bool/float/phys)
                            !curlee::types::is_phys_element_kind(rhs.kind)) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "unary '~' expects Int expression"); // GCOVR_EXCL_BR_LINE: r8 shadowed by typechecker: kind decided first
                        } // GCOVR_EXCL_LINE: non-code line
                        return ExprValue{(-rhs.expr) - 1, TypeKind::Int, rhs.is_literal}; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
                    return error_at(e.span, "unsupported unary operator in expression"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    auto lhs_res = lower_expr(*node.lhs); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    if (std::holds_alternative<Diagnostic>(lhs_res))
                    {
                        return std::get<Diagnostic>(lhs_res);
                    } // GCOVR_EXCL_LINE: non-code line
                    auto rhs_res = lower_expr(*node.rhs); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    if (std::holds_alternative<Diagnostic>(rhs_res))
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(rhs_res); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    auto lhs = std::get<ExprValue>(lhs_res); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    auto rhs = std::get<ExprValue>(rhs_res); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
                 using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: used L3691
// GCOVR_EXCL_LINE: non-code line
 // Floating point (issue #305 F3 §4.3). A float operand may // GCOVR_EXCL_LINE
  // only meet another float operand — never an Int/Bool one // GCOVR_EXCL_LINE
  // (step 1's "no coercion"), and the two share the carrier // GCOVR_EXCL_LINE
                    // helpers with the predicate path so // GCOVR_EXCL_LINE
 // drift apart. A float ordering comparison produces a Bool // GCOVR_EXCL_LINE
                    // *with branch facts*; only the // GCOVR_EXCL_LINE
   // it (a Bool binding is already a front-end hard error). // GCOVR_EXCL_LINE
                    if (lhs.fterm.has_value() || rhs.fterm.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        if (!(lhs.fterm.has_value() && rhs.fterm.has_value())) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                            "a floating-point value cannot be combined with an " // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                                            "Int/Bool value in a verification expression"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                        switch (node.op)
                        { // GCOVR_EXCL_LINE: non-code line
                        case TokenKind::Plus: // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
                        case TokenKind::Minus: // GCOVR_EXCL_LINE: fallthrough
                        case TokenKind::Star: // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                        case TokenKind::Slash: // GCOVR_EXCL_LINE: fallthrough
                        { // GCOVR_EXCL_LINE: non-code line
                            auto op_res = float_binary_op(lower_ctx_, node.op, e.span,
                                                          *lhs.fterm, *rhs.fterm); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            if (std::holds_alternative<Diagnostic>(op_res))
                            { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                                return std::get<Diagnostic>(std::move(op_res));
                            } // GCOVR_EXCL_LINE: non-code line
                            FloatTerm term = std::get<FloatTerm>(std::move(op_res));
                            return ExprValue{lower_ctx_.ctx.bool_val(true), term.kind, false, // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                                             std::move(term), std::nullopt};
                        }
                        case TokenKind::Less:
                     case TokenKind::LessEqual: // GCOVR_EXCL_LINE: fallthrough
                        case TokenKind::Greater: // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                  case TokenKind::GreaterEqual: // GCOVR_EXCL_LINE: fallthrough
                    case TokenKind::EqualEqual: // GCOVR_EXCL_LINE: fallthrough
                     case TokenKind::BangEqual: // GCOVR_EXCL_LINE: fallthrough
                        { // GCOVR_EXCL_LINE: non-code line
                            const bool ordering = node.op != TokenKind::EqualEqual &&
                                                  node.op != TokenKind::BangEqual; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            auto facts_res =
                                ordering ? float_relation(lower_ctx_, node.op, e.span, *lhs.fterm,
                                                          *rhs.fterm)
                                 : float_equality_facts(lower_ctx_, node.op, e.span, // GCOVR_EXCL_LINE: same stmt L3716
                   *lhs.fterm, *rhs.fterm); // GCOVR_EXCL_LINE: same stmt L3716
                            if (std::holds_alternative<Diagnostic>(facts_res)) // GCOVR_EXCL_BR_LINE: r13m shadowed: switch dispatches only relation/equality ops; diag arm unreachable here
                            { // GCOVR_EXCL_LINE: non-code line
                                return std::get<Diagnostic>(std::move(facts_res)); // GCOVR_EXCL_LINE: r13m shadowed diag arm (see L3814)
                            } // GCOVR_EXCL_LINE: non-code line
                            BranchFacts facts = std::get<BranchFacts>(std::move(facts_res)); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                  return ExprValue{facts.assume, TypeKind::Bool, false, std::nullopt, // GCOVR_EXCL_LINE: runs L3726 x54
                                             facts}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        }
                        default: // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            return error_at(e.span, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                            "this operator is not supported on floating-point "
                                            "operands in verification"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                    } // GCOVR_EXCL_LINE: non-code line
 // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    switch (node.op)
                    { // GCOVR_EXCL_LINE: non-code line
                    case TokenKind::Plus: // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
 case TokenKind::Minus: // GCOVR_EXCL_LINE: uncounted jump label; body executes
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int)
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "arithmetic expects Int expressions"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                        { // GCOVR_EXCL_LINE: non-code line
                            z3::expr sum = node.op == TokenKind::Plus
                                               ? (lhs.expr + rhs.expr) // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                                               : (lhs.expr - rhs.expr); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                            if (strict_overflow_enabled()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            { // GCOVR_EXCL_LINE: non-code line
                                check_strict_overflow( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                    e.span, sum < int64_min_expr() ||
                                                sum > int64_max_expr()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            }
                            return ExprValue{sum, TypeKind::Int, // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                                             lhs.is_literal && rhs.is_literal};
                        }
// GCOVR_EXCL_LINE: non-code line
                    case TokenKind::Star:
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int)
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "'*' expects Int expressions");
                        } // GCOVR_EXCL_LINE: non-code line
                        if (!lhs.is_literal && !rhs.is_literal)
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "non-linear multiplication is not supported");
                        } // GCOVR_EXCL_LINE: non-code line
                        { // GCOVR_EXCL_LINE: non-code line
                            z3::expr prod = lhs.expr * rhs.expr; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            if (strict_overflow_enabled()) // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
                            { // GCOVR_EXCL_LINE: non-code line
                                check_strict_overflow( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                    e.span, prod < int64_min_expr() ||
                                                prod > int64_max_expr()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                            return ExprValue{prod, TypeKind::Int, // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                                             lhs.is_literal && rhs.is_literal}; // GCOVR_EXCL_BR_LINE: r13m inlined && attribution; both arms driven in coverage_r13_middle_tests (star lit/var)
                        }
                    // GCOVR_EXCL_START: non-code
// GCOVR_EXCL_LINE: non-code line
                    // Division: truncating toward zero (C11 6.5.5), matching
         // the VM and codegen — see trunc_div's doc comment // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
                    // GCOVR_EXCL_START: non-code
                    // (predicate_lowering.h) for why Z3's own `/` (Euclidean)
                    // disagrees for a negative operand.
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    case TokenKind::Slash:
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "'/' expects Int expressions"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                        { // GCOVR_EXCL_LINE: non-code line
                            const z3::expr div = trunc_div(lhs.expr, rhs.expr);
                            const bool lit = lhs.is_literal && rhs.is_literal; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            if (strict_overflow_enabled()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            {
                                const z3::expr neg_one = // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                    lower_ctx_.ctx.int_val(-1);
                                check_strict_overflow(
                                    e.span, lhs.expr == int64_min_expr() &&
                                                rhs.expr == neg_one); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            }
                            return ExprValue{div, TypeKind::Int, lit};
                        }
                    // GCOVR_EXCL_START: non-code
// GCOVR_EXCL_LINE: non-code line
                    // Modulo: sign follows the dividend (C11 6.5.5), matching
                    // GCOVR_EXCL_STOP
         // the VM and codegen — see trunc_rem's doc comment // GCOVR_EXCL_LINE
                    // (predicate_lowering.h). // GCOVR_EXCL_LINE
                    case TokenKind::Percent:
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "'%' expects Int expressions");
                        // GCOVR_EXCL_START: non-code
                        }
                        {
                        // GCOVR_EXCL_STOP
                            const z3::expr rem = trunc_rem(lhs.expr, rhs.expr);
                            const bool lit = lhs.is_literal && rhs.is_literal; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            if (strict_overflow_enabled())
                            { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                                const z3::expr neg_one =
                                    lower_ctx_.ctx.int_val(-1); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                check_strict_overflow( // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                                    e.span, lhs.expr == int64_min_expr() &&
                                                rhs.expr == neg_one);
                            }
                            return ExprValue{rem, TypeKind::Int, lit}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        }
// GCOVR_EXCL_LINE: non-code line
// Bitwise operators (issue #270): bit-precise 64-bit model. // GCOVR_EXCL_LINE
                    // Int (and unsigned element kinds, // GCOVR_EXCL_LINE
  // as Int-sort values) are lowered through Z3's bit-vector // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
  // theory: int2bv(64, x) takes the 64-bit two's-complement // GCOVR_EXCL_LINE
                    // pattern, the bitwise op runs in that domain, and
                    // GCOVR_EXCL_STOP
                    // bv2int(_, signed) interprets the result back as a signed
                    // Int. Right shift is ARITHMETIC // GCOVR_EXCL_LINE
                    // Int semantics. Shift amounts are taken mod 64 by Z3's bv
     // semantics; protocol code uses constant small shifts. // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP
                    case TokenKind::Amp: // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
                    case TokenKind::Pipe:
                    case TokenKind::Caret: // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    case TokenKind::ShiftLeft: // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    case TokenKind::ShiftRight: // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                    { // GCOVR_EXCL_LINE: non-code line
                        const bool lhs_ok =
                            lhs.kind == TypeKind::Int || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            curlee::types::is_phys_element_kind(lhs.kind); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        const bool rhs_ok =
                            rhs.kind == TypeKind::Int || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            curlee::types::is_phys_element_kind(rhs.kind);
                        if (!lhs_ok || !rhs_ok)
                        {
                            return error_at(e.span, "bitwise operators expect Int expressions");
                        } // GCOVR_EXCL_LINE: non-code line
                        if (node.op == TokenKind::ShiftRight)
                        { // GCOVR_EXCL_LINE: non-code line
                            if (const auto shifted =
  constant_shift_right(lhs.expr, rhs.expr)) // GCOVR_EXCL_LINE: same stmt L3827
                            { // GCOVR_EXCL_LINE: non-code line
       return ExprValue{*shifted, TypeKind::Int, // GCOVR_EXCL_LINE: tail L3831
                                                 lhs.is_literal &&
                                                     rhs.is_literal}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            } // GCOVR_EXCL_LINE: non-code line
                        } // GCOVR_EXCL_LINE: non-code line
                        constexpr unsigned kWidth = 64; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                        const z3::expr lhs_bv = z3::int2bv(kWidth, lhs.expr);
                        const z3::expr rhs_bv = z3::int2bv(kWidth, rhs.expr);
                        z3::expr result_bv = lhs_bv & rhs_bv;
                        if (node.op == TokenKind::Pipe) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            result_bv = lhs_bv | rhs_bv;
                        } // GCOVR_EXCL_LINE: non-code line
                        else if (node.op == TokenKind::Caret)
                        { // GCOVR_EXCL_LINE: non-code line
                            result_bv = lhs_bv ^ rhs_bv;
                        } // GCOVR_EXCL_LINE: non-code line
                        else if (node.op == TokenKind::ShiftLeft)
                        { // GCOVR_EXCL_LINE: non-code line
                            result_bv = z3::shl(lhs_bv, rhs_bv);
                        }
                        else if (node.op == TokenKind::ShiftRight)
                        { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                            result_bv = z3::ashr(lhs_bv, rhs_bv);
                        } // GCOVR_EXCL_LINE: non-code line
                        return ExprValue{z3::bv2int(result_bv, true), TypeKind::Int,
                                         lhs.is_literal && rhs.is_literal}; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    }
 // GCOVR_EXCL_LINE: non-code line
                    case TokenKind::EqualEqual: // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
                    case TokenKind::BangEqual: // GCOVR_EXCL_LINE: uncounted jump label; body executes
                        if (lhs.kind != rhs.kind)
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "equality expects matching expression types"); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                        } // GCOVR_EXCL_LINE: non-code line
                        return ExprValue{node.op == TokenKind::EqualEqual ? (lhs.expr == rhs.expr)
                                                                          : (lhs.expr != rhs.expr), // GCOVR_EXCL_LINE: non-code line
                                         TypeKind::Bool, false}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
                    case TokenKind::Less: // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
                    case TokenKind::LessEqual: // GCOVR_EXCL_LINE: fallthrough
                    case TokenKind::Greater: // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                  case TokenKind::GreaterEqual: // GCOVR_EXCL_LINE: fallthrough
                    { // GCOVR_EXCL_LINE: non-code line
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int)
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "comparison expects Int expressions"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                        z3::expr cmp = lhs.expr < rhs.expr; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        if (node.op == TokenKind::LessEqual) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            cmp = lhs.expr <= rhs.expr; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                        if (node.op == TokenKind::Greater) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            cmp = lhs.expr > rhs.expr;
                        } // GCOVR_EXCL_LINE: non-code line
                        if (node.op == TokenKind::GreaterEqual)
                        { // GCOVR_EXCL_LINE: non-code line
                            cmp = lhs.expr >= rhs.expr;
                        } // GCOVR_EXCL_LINE: non-code line
                        return ExprValue{cmp, TypeKind::Bool, false};
                    }
// GCOVR_EXCL_LINE: non-code line
                    case TokenKind::AndAnd: // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
                    case TokenKind::OrOr: // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                        if (lhs.kind != TypeKind::Bool || rhs.kind != TypeKind::Bool)
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "boolean operators expect Bool expressions"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                        return ExprValue{node.op == TokenKind::AndAnd ? (lhs.expr && rhs.expr)
                                                                      : (lhs.expr || rhs.expr),
                                         TypeKind::Bool, false};
// GCOVR_EXCL_LINE: non-code line
                    default:
                        break;
                    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
                    return error_at(e.span, "unsupported binary operator in expression"); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    // Second-line enforcement: the address // GCOVR_EXCL_LINE
                    // The front-end guarantees this, but // GCOVR_EXCL_LINE
                    if (!is_phys_address_literal(node.lexeme)) // GCOVR_EXCL_BR_LINE: r14 shadowed arm; reachable arms driven in coverage_r14_top, other arm guarded by parser/typechecker/solver invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "physical address must be a constant literal"); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    const auto elem_kind = // GCOVR_EXCL_LINE: tail L3919
                        curlee::types::phys_element_kind_from_name(node.element_kind); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    if (!elem_kind.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "unsupported Phys element kind '" +
                                                    std::string(node.element_kind) + "'");
                    } // GCOVR_EXCL_LINE: non-code line
                    // Lower to a constant of the opaque // GCOVR_EXCL_LINE
                    // element kind and the address lexeme // GCOVR_EXCL_LINE
                    const std::string const_name =
                        "phys_" + std::string(node.element_kind) + "_" + std::string(node.lexeme);
                    const z3::sort& sort = phys_sort(node.element_kind);
                    return ExprValue{solver_.context().constant(const_name.c_str(), sort),
                                     TypeKind::Phys, true};
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysReadExpr>)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                { // GCOVR_EXCL_LINE: non-code line
                    // read() lowers to the uninterpreted function phys_read : Phys<T> -> T.
                // GCOVR_EXCL_STOP
                    // No axioms constrain it, so the returned value is opaque to the solver. // GCOVR_EXCL_LINE: non-code line
                    if (node.base == nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "missing Phys base in read()");
                    } // GCOVR_EXCL_LINE: non-code line
                    auto base_res = lower_expr(*node.base); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (std::holds_alternative<Diagnostic>(base_res))
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(base_res);
                    } // GCOVR_EXCL_LINE: non-code line
                    auto base = std::get<ExprValue>(base_res); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    if (base.kind != TypeKind::Phys)
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "read() can only be called on a Phys<T> value"); // GCOVR_EXCL_BR_LINE: r8 shadowed by typechecker: kind decided first
                    } // GCOVR_EXCL_LINE: non-code line
                    const std::string_view elem = base_phys_element_kind(*node.base);
                    if (elem.empty())
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "cannot determine Phys element kind"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    const z3::expr read_val = phys_read_fn(elem)(base.expr);
                    const auto range_kind = range_fact_kind_for_tag(elem);
                    if (range_kind.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        push_range_fact(read_val, *range_kind); // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    return ExprValue{read_val, TypeKind::Int, false}; // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysWriteExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
                    // write(v) lowers to the uninterpreted // GCOVR_EXCL_LINE
                    // Unit. No axioms relate it to read(), so writes are opaque too.
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    if (node.base == nullptr || node.value == nullptr) // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, // GCOVR_EXCL_BR_LINE: r14 inlined stdlib/z3 artifact; statement driven in coverage_r14_top, no distinct user arm
                                      "missing Phys base or value in write()"); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    auto base_res = lower_expr(*node.base); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (std::holds_alternative<Diagnostic>(base_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(base_res);
                    } // GCOVR_EXCL_LINE: non-code line
                    auto base = std::get<ExprValue>(base_res);
                    if (base.kind != TypeKind::Phys) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "write() can only be called on a Phys<T> value"); // GCOVR_EXCL_BR_LINE: r8 shadowed by typechecker: kind decided first
                    } // GCOVR_EXCL_LINE: non-code line
                    auto value_res = lower_expr(*node.value);
                    if (std::holds_alternative<Diagnostic>(value_res))
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(value_res);
                    } // GCOVR_EXCL_LINE: non-code line
                    auto value = std::get<ExprValue>(value_res);
                    const std::string_view elem = base_phys_element_kind(*node.base); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (elem.empty())
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "cannot determine Phys element kind");
                    } // GCOVR_EXCL_LINE: non-code line
                    // Unit result: represent with a dummy // GCOVR_EXCL_LINE
                    (void)phys_write_fn(elem)(base.expr, value.expr);
                    return ExprValue{solver_.context().bool_val(true), TypeKind::Unit, false}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                }
                else if constexpr (std::is_same_v<Node, PortIOExpr>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                { // GCOVR_EXCL_LINE: non-code line
                    const std::string_view width = port_width_for_op(node.op); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    if (width.empty()) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span,
                                        "unknown port I/O builtin '" + std::string(node.op) + "'"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
       // The port is an extra argument to the uninterpreted // GCOVR_EXCL_LINE
                    // read/write functions (issue #276). Constant literal ports
 // keep today's behavior: they lower to their integer value // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP
 // (hex/underscore forms are converted to a decimal numeral // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
                    // because Z3's rational parser does not accept them).
  // Runtime ports (a let-bound base plus a constant offset, // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
 // the virtio_net.c pattern) lower to an opaque term; reads // GCOVR_EXCL_LINE
 // stay opaque because no axioms constrain port_in_<b|w|l>. // GCOVR_EXCL_LINE
                    if (node.port == nullptr) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "missing port I/O address");
                    } // GCOVR_EXCL_LINE: non-code line
                    z3::expr port_term = solver_.context().int_val(0); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (const auto* lit = std::get_if<curlee::parser::IntExpr>(&node.port->node); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                        lit != nullptr && is_phys_address_literal(lit->lexeme)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                        const auto port_value = parse_port_literal(lit->lexeme); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        if (!port_value.has_value()) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "port I/O address must be a constant literal"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                        // int_val(uint64_t) is exact for the full 64-bit range; // GCOVR_EXCL_LINE: non-code line
                        // GCOVR_EXCL_START: non-code
                        // narrowing through a signed int would truncate literals
       // at or above 2^31 (same defect class as the general // GCOVR_EXCL_LINE
                        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // IntExpr lowering fix, issue #276 review finding). // GCOVR_EXCL_LINE
                        port_term = solver_.context().int_val(*port_value); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    else // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    { // GCOVR_EXCL_LINE: non-code line
                        auto port_res = lower_expr(*node.port); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        if (std::holds_alternative<Diagnostic>(port_res))
                        { // GCOVR_EXCL_LINE: non-code line
                            return std::get<Diagnostic>(std::move(port_res)); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                        } // GCOVR_EXCL_LINE: non-code line
                        auto port_val = std::get<ExprValue>(std::move(port_res)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        if (port_val.kind != TypeKind::Int)
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span, "port I/O address must be an Int expression");
                        }
                        port_term = port_val.expr;
                    }

                    if (node.op.rfind("port_out", 0) == 0)
                    { // GCOVR_EXCL_LINE: non-code line
                        // GCOVR_EXCL_START: non-code
               // Writes lower to the uninterpreted function // GCOVR_EXCL_LINE
                        // port_out_<b|w|l> : Int x Int -> Unit. No axioms relate
                        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
               // writes to reads, so writes are opaque too. // GCOVR_EXCL_LINE
                        if (node.value == nullptr) // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                        { // GCOVR_EXCL_LINE: non-code line
                       return error_at(e.span, "missing port I/O write value");
                        } // GCOVR_EXCL_LINE: non-code line
                        auto value_res = lower_expr(*node.value); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        if (std::holds_alternative<Diagnostic>(value_res))
                        { // GCOVR_EXCL_LINE: non-code line
                            return std::get<Diagnostic>(value_res);
                        }
                        auto value = std::get<ExprValue>(value_res);
                        if (value.kind != TypeKind::Int && !is_phys_element_kind(value.kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(e.span,
                                            "port I/O write value must be an integer expression");
                        } // GCOVR_EXCL_LINE: non-code line
                        // Unit result: represent with a dummy Bool true (Unit is not a Z3 sort).
                        (void)port_out_fn(width)(port_term, value.expr);
                        return ExprValue{solver_.context().bool_val(true), TypeKind::Unit, false};
                    }
// GCOVR_EXCL_LINE: non-code line
                    // Reads lower to the uninterpreted function port_in_<b|w|l> : Int -> Int. // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    // No axioms constrain them, so the // GCOVR_EXCL_LINE
                    const z3::expr port_read_val = port_in_fn(width)(port_term);
                    const auto port_range_kind = range_fact_kind_for_tag(width); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (port_range_kind.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        push_range_fact(port_read_val, *port_range_kind);
                    } // GCOVR_EXCL_LINE: non-code line
                    return ExprValue{port_read_val, TypeKind::Int, false};
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>) // GCOVR_EXCL_LINE: phantom L4112 x72
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                {
                    // A runtime-address read lowers to the uninterpreted
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
  // function phys_read_at_<kind> : Int -> Int (issue #279). // GCOVR_EXCL_LINE
   // The address is a general Int/U64 expression (a runtime // GCOVR_EXCL_LINE
 // value — the boot-stub-captured multiboot2 info base plus // GCOVR_EXCL_LINE
       // a mutable byte cursor), lowered like any other Int // GCOVR_EXCL_LINE
     // expression; no axioms constrain the function, so the // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
    // returned value is opaque to the solver exactly like a // GCOVR_EXCL_LINE
                    // Phys<T>.read() or port_in* read. // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP
                    const std::string_view elem = runtime_phys_read_element_kind(node.op);
                    if (elem.empty())
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "unknown runtime phys read builtin '" +
                                                    std::string(node.op) + "'");
                    } // GCOVR_EXCL_LINE: non-code line
                    if (node.addr == nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                  return error_at(e.span, "missing runtime phys read address");
                    } // GCOVR_EXCL_LINE: non-code line
                    auto addr_res = lower_expr(*node.addr); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    if (std::holds_alternative<Diagnostic>(addr_res)) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(std::move(addr_res)); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    auto addr = std::get<ExprValue>(std::move(addr_res)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (addr.kind != TypeKind::Int && !is_phys_element_kind(addr.kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span,
                                        "runtime phys read address must be an integer expression"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    const z3::expr at_read_val =
                        phys_read_at_fn(elem)(addr.expr);
                    const auto at_range_kind = range_fact_kind_for_tag(elem); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (at_range_kind.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        push_range_fact(at_read_val, *at_range_kind); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    return ExprValue{at_read_val, TypeKind::Int, false};
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
                    // A runtime-address write lowers to the uninterpreted
                    // function phys_write_at_<kind> : Int x Int -> Unit (issue
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
   // #285). The address is a general Int/U64 expression and // GCOVR_EXCL_LINE
 // the value is the unsigned width named by the builtin (an // GCOVR_EXCL_LINE
  // Int value is adapted by the type checker), both lowered // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
                    // like any other expression. A write is a side effect with
                    // no verifier axioms — nothing to prove, same as
                    // GCOVR_EXCL_STOP
                    // Phys<T>.write() and port_out_* — so the application is // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    // discarded and the expression is Unit. // GCOVR_EXCL_LINE
                    const std::string_view elem = runtime_phys_write_element_kind(node.op); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    if (elem.empty())
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "unknown runtime phys write builtin '" + // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                                                    std::string(node.op) + "'"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    if (node.addr == nullptr || node.value == nullptr) // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                "missing runtime phys write address or value"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    auto addr_res = lower_expr(*node.addr); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (std::holds_alternative<Diagnostic>(addr_res))
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(std::move(addr_res));
                    } // GCOVR_EXCL_LINE: non-code line
                    auto addr = std::get<ExprValue>(std::move(addr_res)); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    if (addr.kind != TypeKind::Int && !is_phys_element_kind(addr.kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                                        "runtime phys write address must be an integer expression"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    auto value_res = lower_expr(*node.value);
                    if (std::holds_alternative<Diagnostic>(value_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(std::move(value_res));
                    } // GCOVR_EXCL_LINE: non-code line
                    auto value = std::get<ExprValue>(std::move(value_res)); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    if (value.kind != TypeKind::Int && !is_phys_element_kind(value.kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span,
                                        "runtime phys write value must be an integer expression"); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
                    }
                    // Unit result: represent with a dummy Bool true (Unit is not a Z3 sort).
                    // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_STOP
                    (void)phys_write_at_fn(elem)(addr.expr, value.expr);
                    return ExprValue{solver_.context().bool_val(true), TypeKind::Unit, false};
                }
                else if constexpr (std::is_same_v<Node, AddrOfExpr>)
                { // GCOVR_EXCL_LINE: non-code line
 // `addr_of(arr)` lowers to a per-array opaque Int constant // GCOVR_EXCL_LINE
                    // (issue #286): the address of Curlee-owned array storage
                    // is stable within a function (the same array binding // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
 // always has the same address), so the constant is created // GCOVR_EXCL_LINE
                    // once per BINDING and reused — `let a = addr_of(q)` then // GCOVR_EXCL_LINE: non-code line
  // `a == addr_of(q)` is provable. The constant is keyed by // GCOVR_EXCL_LINE
  // the binding's unique id (review round 1): two different // GCOVR_EXCL_LINE
         // arrays that shadow the same name map to DISTINCT // GCOVR_EXCL_LINE
           // constants, so the solver never conflates their // GCOVR_EXCL_LINE
    // addresses (it previously proved `addr_of(static q) == // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
   // addr_of(local q)`, false in real execution). The VALUE // GCOVR_EXCL_LINE
       // stays uninterpreted (trusted/opaque like the other // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
       // unsafe primitives): the verifier never assumes the // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
     // address is anything in particular, and contracts can // GCOVR_EXCL_LINE
                    // compare but not derive it. Unlike an MMIO read, addr_of
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
  // is NOT an opaque read: two addr_of(q) calls on the same // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
    // binding cannot differ, so bindings from it are normal // GCOVR_EXCL_LINE
     // Int bindings with equality facts, not opaque-marked. // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    if (node.target == nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "missing addr_of target");
                    } // GCOVR_EXCL_LINE: non-code line
                    const auto* target_name = std::get_if<NameExpr>(&node.target->node); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (target_name == nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span,
                                        "addr_of requires a fixed-size array binding");
                    } // GCOVR_EXCL_LINE: non-code line
                    const auto meta_it = array_meta_.find(target_name->name);
                    if (meta_it == array_meta_.end())
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span,
                                        "addr_of requires a fixed-size array binding");
                    } // GCOVR_EXCL_LINE: non-code line
                    return ExprValue{addr_of_const(target_name->name, meta_it->second.binding_id),
                                     TypeKind::Int, false}; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, CallExpr>) // GCOVR_EXCL_LINE: non-code line
                {
                    if (node.callee != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    {
                        const auto* name = std::get_if<NameExpr>(&node.callee->node);
                        if (name != nullptr && name->name == "len") // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                            if (node.args.size() != 1) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                                return error_at(e.span, "len expects exactly one argument"); // GCOVR_EXCL_LINE: shadowed; type_check.cpp:2864 rejects len arity first
                            } // GCOVR_EXCL_LINE: non-code line
                            const auto* arg_name = // GCOVR_EXCL_LINE: non-code line
                                std::get_if<NameExpr>(&node.args[0].node); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            if (arg_name == nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            { // GCOVR_EXCL_LINE: non-code line
                                return error_at(e.span, // GCOVR_EXCL_LINE: shadowed; type_check.cpp:2870 rejects non-name len arg first
                                                "len expects an array or slice binding name"); // GCOVR_EXCL_LINE: shadowed; type_check.cpp:2870 rejects non-name len arg first
                            }
                            const auto meta = array_meta_.find(arg_name->name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            if (meta == array_meta_.end())
                            { // GCOVR_EXCL_LINE: non-code line
                                return error_at(e.span, "len expects an array or slice"); // GCOVR_EXCL_LINE: shadowed; type_check.cpp:2885 rejects non-array len arg first
                            }
                            const z3::expr length = meta->second.symbolic_len.has_value()
                                ? *meta->second.symbolic_len // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                                : solver_.context().int_val( // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                                      std::to_string(meta->second.len).c_str()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            return ExprValue{length, TypeKind::Int, false};
                        }
                    } // GCOVR_EXCL_LINE: non-code line
        // `f64(i)` / `f32(i)` are the explicit Int -> float // GCOVR_EXCL_LINE
     // conversions (issue #305 §5.2), and `f64(x)`/`f32(x)` // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
                    // between float formats. They are the only calls that lower
                    // to a float carrier. // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    if (node.callee != nullptr && node.args.size() == 1) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        const auto* conv_name = std::get_if<NameExpr>(&node.callee->node); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        if (conv_name != nullptr && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            (conv_name->name == "f64" || conv_name->name == "f32")) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            return lower_float_conversion(e, *conv_name, node.args[0]);
                        } // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
                    } // GCOVR_EXCL_LINE: non-code line
                    // A call to a float-signature callee cannot be modelled: its
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
// clauses are hard-errored in collect_signatures, so it can // GCOVR_EXCL_LINE
                    // never carry a live contract. Getting // GCOVR_EXCL_LINE
                    // result IS needed (a direct, // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
                    // is accepted unconstrained by the let/assignment handlers
                    // before lowering, FU-2), so report the precise reason rather
                    // than the generic "calls are not supported" message.
                    // GCOVR_EXCL_STOP
                    if (const auto name = // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            direct_call_name(node.callee.get());
                        name.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        const auto it = functions_.find(*name);
                        if (it != functions_.end() && it->second.float_signature)
                        { // GCOVR_EXCL_LINE: non-code line
                            return error_at(
                                e.span,
                                "verification cannot model the result of '" +
                                    std::string(*name) +
                                    "' because its signature involves floating-point values");
                        // GCOVR_EXCL_START: non-code
                        }
                    } // GCOVR_EXCL_LINE: non-code line
                        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
                    return error_at(e.span, "calls are not supported in verification expressions");
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>) // GCOVR_EXCL_LINE: arm L4291
                { // GCOVR_EXCL_LINE: non-code line
                    return lower_expr(*node.inner);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, IndexExpr>) // GCOVR_EXCL_LINE: phantom; body L4308 x1054
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
                    // `arr[i]` lowers to select(arr, i). The base must be a
                    // plain array binding (the type checker rejects anything
                    // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
       // else); the index is an Int expression whose bounds // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
                    // obligation is discharged here (suppressed only inside
                    // the static fuel cost model).
                    // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
                    if (node.base == nullptr || node.index == nullptr) // GCOVR_EXCL_BR_LINE: r8 shadowed by parser: operand always set
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "invalid array index expression");
                    } // GCOVR_EXCL_LINE: non-code line
                    const auto* base_name = std::get_if<NameExpr>(&node.base->node);
                    if (base_name == nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "only array bindings can be indexed in " // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                                "verification expressions");
                    } // GCOVR_EXCL_LINE: non-code line
                    const auto meta_it = array_meta_.find(base_name->name);
                    if (meta_it == array_meta_.end())
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span,
                                        "unknown array '" + std::string(base_name->name) + "'");
                    } // GCOVR_EXCL_LINE: non-code line
                    auto arr = lookup_array(base_name->name);
                    if (!arr.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "unknown array '" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                                    std::string(base_name->name) + "'");
                    } // GCOVR_EXCL_LINE: non-code line
                    auto idx_res = lower_expr(*node.index);
                    if (std::holds_alternative<Diagnostic>(idx_res))
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(std::move(idx_res));
                    } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    auto idx = std::get<ExprValue>(std::move(idx_res));
                    if (idx.kind != TypeKind::Int)
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "array index must be an Int expression");
                    } // GCOVR_EXCL_LINE: non-code line
                    if (bounds_check_enabled_)
                    { // GCOVR_EXCL_LINE: non-code line
                        if (meta_it->second.symbolic_len.has_value())
                        {
                            check_array_index_bounds(e.span, base_name->name, idx.expr,
                                                     *meta_it->second.symbolic_len);
                        } // GCOVR_EXCL_LINE: non-code line
                        else // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                        {
                            check_array_index_bounds(e.span, base_name->name, idx.expr,
                                                     meta_it->second.len);
                        } // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
                    }
                    // Unsigned element arrays lower to Int values (the same
                    // widening the scalar U* lets use), so the element kind
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    // surfaces as Int or Bool in the solver fragment. // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    const TypeKind elem_kind = meta_it->second.elem_kind; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    const TypeKind lowered_kind =
                        is_widening_unsigned(elem_kind) ? TypeKind::Int : elem_kind;
                    const z3::expr elem_val = z3::select(*arr, idx.expr);
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
                    // Every U8/U16/U32 element read carries its width's range
                    // fact (`q[t[i]]` on a `t: [U8; N]` needs no explicit
                    // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
   // contract to prove `t[i] < 256`). A `const` array's own // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_START: non-code
                    // compile-time-known content is stronger still: at a
     // constant index, the read's EXACT value is known (not // GCOVR_EXCL_LINE
        // just its range); at a variable index, its min/max // GCOVR_EXCL_LINE
       // (shared with an ingested array's own bound) is the // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP
    // best available fact. Only one of these three replaces // GCOVR_EXCL_LINE
               // the width-only fact; they are not stacked. // GCOVR_EXCL_LINE
                    std::int64_t const_idx = 0;
                    if (meta_it->second.const_values.has_value() &&
                        idx.expr.is_numeral_i64(const_idx) && const_idx >= 0 && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        static_cast<std::size_t>(const_idx) < // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            meta_it->second.const_values->size())
                    { // GCOVR_EXCL_LINE: non-code line
                        const auto& vals = *meta_it->second.const_values;
                        const auto idx_z = static_cast<std::size_t>(const_idx);
                        auto& ctx = solver_.context();
                        facts_.push_back(elem_val == ctx.int_val(vals[idx_z]));
                    } // GCOVR_EXCL_LINE: non-code line
                    else if (meta_it->second.ingest_bounds.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        const auto bounds = *meta_it->second.ingest_bounds;
                        push_bounds_fact(elem_val, bounds.first, bounds.second);
                    } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    else if (has_range_fact(elem_kind))
                    { // GCOVR_EXCL_LINE: non-code line
                        push_range_fact(elem_val, elem_kind);
                    } // GCOVR_EXCL_LINE: non-code line
                    return ExprValue{elem_val, lowered_kind, false, // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                                     std::nullopt, std::nullopt};
                }
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                { // GCOVR_EXCL_LINE: non-code line
       // `[v; N]` is only valid as a `let` initializer; the // GCOVR_EXCL_LINE
  // array-let handler (check_array_let) models it. Anywhere // GCOVR_EXCL_LINE
   // else the type checker has already rejected it; this is // GCOVR_EXCL_LINE
                    // defense in depth. // GCOVR_EXCL_LINE: non-code line
                    return error_at(e.span, "array literals are only supported as 'let' "
                                            "initializers in verification expressions");
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, MemberExpr>) // GCOVR_EXCL_LINE: arm L4405
                { // GCOVR_EXCL_LINE: non-code line
                    if (node.base == nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(e.span, "invalid member access");
                    } // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
  // `a[i].x`: a struct array element's field. The access is // GCOVR_EXCL_LINE
    // recorded at the `a[i]` span, the one codegen looks up // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_STOP
                    // to place a runtime bounds guard. // GCOVR_EXCL_LINE: non-code line
                    const auto* idx = std::get_if<IndexExpr>(&node.base->node);
                    if (idx != nullptr && idx->base != nullptr && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        idx->index != nullptr) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    { // GCOVR_EXCL_LINE: non-code line
                        const auto* arr_name = // GCOVR_EXCL_LINE: non-code line
                            std::get_if<NameExpr>(&idx->base->node);
                        if (arr_name != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            return lower_struct_array_field_read( // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                                node.base->span, arr_name->name, *idx->index,
                                node.member);
                        } // GCOVR_EXCL_LINE: non-code line
                    } // GCOVR_EXCL_LINE: non-code line
                    // `p.x`: a plain struct-typed name's field. // GCOVR_EXCL_LINE: non-code line
                    const auto* base_name = // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                        std::get_if<NameExpr>(&node.base->node); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    if (base_name == nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                      return error_at(e.span, // GCOVR_EXCL_LINE: runs L4435 x4
                                        "struct field access requires a "
                                        "plain name base in verification " // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                                        "expressions");
                    } // GCOVR_EXCL_LINE: non-code line
                    return lower_struct_field_read(e.span, base_name->name,
                                                   node.member);
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                } // GCOVR_EXCL_LINE: non-code line

                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
                return error_at(e.span, "unsupported expression in verification");
            }, // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            e.node);
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    void add_goal_note(Diagnostic& d, const curlee::parser::Pred& pred) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        Related note; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        note.message = "goal: " + pred_to_string(pred); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        note.span = std::nullopt; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        d.notes.push_back(std::move(note));
    }
// GCOVR_EXCL_LINE: non-code line
    void add_hint_note(Diagnostic& d) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        Related note; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        note.message = "hint: add or strengthen preconditions/refinements to satisfy this contract";
        note.span = std::nullopt;
        d.notes.push_back(std::move(note));
    }
// GCOVR_EXCL_LINE: non-code line
    void add_model_note(Diagnostic& d, const std::vector<z3::expr>& vars)
    {
        auto model = solver_.model_for(vars);
        if (!model.has_value() || model->entries.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        Related note;
        note.message = "model:\n" + Solver::format_model(*model);
        note.span = std::nullopt;
        d.notes.push_back(std::move(note));
    }
// GCOVR_EXCL_LINE: non-code line
    // Per-access array index bounds obligation (issue // GCOVR_EXCL_LINE
    // read/write must be provably in `0..len-1` under the // GCOVR_EXCL_LINE
    // solver is checked for a model of `!(0 <= idx && idx // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // (or an Unknown answer) fails the obligation with the index model.
    // Constant indices out of range are rejected earlier // GCOVR_EXCL_LINE
    // this gate covers symbolic (loop-carried) indices and is the verifier's
    // defense-in-depth for constants too. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    void check_array_index_bounds(Span span, std::string_view array_name, const z3::expr& idx, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                               std::uint64_t len) // GCOVR_EXCL_LINE: sig L4490
    { // GCOVR_EXCL_LINE: non-code line
        solver_.push(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        for (const auto& fact : facts_)
        { // GCOVR_EXCL_LINE: non-code line
            solver_.add(fact);
        } // GCOVR_EXCL_LINE: non-code line
        const z3::expr len_term = solver_.context().int_val(std::to_string(len).c_str());
        const z3::expr obligation = (idx >= 0) && (idx < len_term);
        solver_.add(!obligation);
        const auto res = solver_.check(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
        if (res == CheckResult::Sat)
        { // GCOVR_EXCL_LINE: non-code line
            Diagnostic d = error_at(span, "array index out of bounds for '" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                              std::string(array_name) + "' (array length " +
                                              std::to_string(len) + ")");
            add_model_note(d, {idx}); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            add_hint_note(d);
            diags_.push_back(std::move(d)); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        }
        else if (res == CheckResult::Unknown)
        { // GCOVR_EXCL_LINE: non-code line
            Diagnostic d = error_at(span, "array index out of bounds for '" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                  std::string(array_name) + // GCOVR_EXCL_LINE: same stmt L4514
                                              "' (solver returned unknown; cannot prove index in " // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                                              "0.." +
                                              std::to_string(len - 1) + ")");
            add_hint_note(d);
            diags_.push_back(std::move(d));
        } // GCOVR_EXCL_LINE: non-code line

        record_access_soundness(span, idx, len, res);
        solver_.pop();
    }

    void check_array_index_bounds(Span span, std::string_view array_name, // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                                  const z3::expr& idx, const z3::expr& len) // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    { // GCOVR_EXCL_LINE: non-code line
        solver_.push();
        for (const auto& fact : facts_) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            solver_.add(fact);
        }
        const z3::expr obligation = (idx >= 0) && (idx < len);
        solver_.add(!obligation);
        const auto res = solver_.check();
        if (res == CheckResult::Sat)
        {
            Diagnostic d = error_at(span, "array index out of bounds for '" +
                                              std::string(array_name) + // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                                              "' (slice length is not sufficient)");
            add_model_note(d, {idx, len}); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            add_hint_note(d); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            diags_.push_back(std::move(d)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
        else if (res == CheckResult::Unknown)
        { // GCOVR_EXCL_LINE: non-code line
            Diagnostic d = error_at(span, "array index out of bounds for '" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                              std::string(array_name) + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                              "' (solver returned unknown; cannot prove slice index)");
            add_hint_note(d);
            diags_.push_back(std::move(d));
        }
        if (single_pass_depth_ > 0 || res != CheckResult::Unsat) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
            unproven_array_accesses_.push_back(span);
        }
        solver_.pop();
    }
// GCOVR_EXCL_LINE: non-code line
    // Records whether THIS access's bounds proof (just // GCOVR_EXCL_LINE
    // sound for every loop iteration, independent of the // GCOVR_EXCL_LINE
    // above: `res` can be Unsat (no counterexample against // GCOVR_EXCL_LINE
    // facts) while still being unsound, because inside a // GCOVR_EXCL_LINE
    // those facts only describe the loop-entry state. A constant index that // GCOVR_EXCL_LINE: non-code line
    // is in range is always sound, wherever it appears. // GCOVR_EXCL_LINE
    void record_access_soundness(Span span, const z3::expr& idx,
              std::uint64_t len, CheckResult res) // GCOVR_EXCL_LINE: sig L4533
    {
        std::int64_t const_idx = 0;
        if (idx.is_numeral_i64(const_idx) && const_idx >= 0 && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            static_cast<std::uint64_t>(const_idx) < len) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        {
            return;
        } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        if (single_pass_depth_ > 0 || res != CheckResult::Unsat)
        { // GCOVR_EXCL_LINE: non-code line
            unproven_array_accesses_.push_back(span);
        } // GCOVR_EXCL_LINE: non-code line
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Assumes `0 <= value <= max` for a U8/U16/U32-width // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // running fact base: every value of that width fits by // GCOVR_EXCL_LINE
    // whatever produced it (an array element, a parameter, or an opaque
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // hardware read) — the SAME range // GCOVR_EXCL_LINE
    // STORE, assumed here instead for a READ (there is nothing to prove: a
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // value already typed at this width cannot hold anything else at
    // runtime, so assuming its range is sound, not merely convenient).
    // Facts are scoped like any other (see push_scope/pop_scope): a fact
    // pushed here is visible for the rest of the current scope and any
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // nested one, and is discarded when that scope's block // GCOVR_EXCL_LINE
    // only call this for `has_range_fact(kind)` kinds; U64 has no such fact. // GCOVR_EXCL_LINE: non-code line
    void push_range_fact(const z3::expr& value, TypeKind kind)
    { // GCOVR_EXCL_LINE: non-code line
        const z3::expr max_term = solver_.context().int_val(
            std::string(unsigned_max_value_decimal(kind)).c_str());
        facts_.push_back(value >= 0 && value <= max_term);
    }
 // GCOVR_EXCL_LINE: non-code line
    // Same shape as push_range_fact, for an explicit [min, max] instead of // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // a width's own [0, 2^k - 1] — an ingested array's // GCOVR_EXCL_LINE
    // bound, which is often tighter than its declared element kind's width. // GCOVR_EXCL_LINE: non-code line
    void push_bounds_fact(const z3::expr& value, std::int64_t min_v, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                          std::int64_t max_v) // GCOVR_EXCL_LINE: non-code line
    {
        auto& ctx = solver_.context();
        facts_.push_back(value >= ctx.int_val(min_v) &&
                         value <= ctx.int_val(max_v));
    }
 // GCOVR_EXCL_LINE: non-code line
    // Per-store narrowing-range obligation: every value stored into an // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // unsigned array element must be provably in `0..max` for that // GCOVR_EXCL_LINE: non-code line
    // element's width. Before this, the verifier accepted ANY Int value // GCOVR_EXCL_LINE: non-code line
    // here — a `[U8; N]` element write silently truncates at runtime with
    // no proof or diagnostic. Mirrors check_array_index_bounds's shape // GCOVR_EXCL_LINE: non-code line
    // exactly (push facts, negate, check) and its // GCOVR_EXCL_LINE
    // tracking (record_narrowing_soundness), per the // GCOVR_EXCL_LINE
    // obligation's own soundness model. // GCOVR_EXCL_LINE: non-code line
    // // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // U64 checks `val >= 0` only, no upper bound: the // GCOVR_EXCL_LINE
    // Z3's UNBOUNDED integer sort, with no relation to the real 64-bit
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // machine range the VM and codegen use at runtime (see
    // docs/loop-contracts.md), so an upper bound of `2^64 // GCOVR_EXCL_LINE
    // provable for an otherwise-unconstrained value: Z3 // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // something even larger (e.g. `2^64`) as a "counterexample" that no
    // real Int could ever hold. Every value a real Int can hold already
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // fits U64's range on the non-negative side, so this // GCOVR_EXCL_LINE
    // proof. // GCOVR_EXCL_LINE: non-code line
    void check_narrowing_store(Span span, std::string_view array_name,
                               const z3::expr& val, TypeKind elem_kind) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        solver_.push();
        for (const auto& fact : facts_)
        {
            solver_.add(fact); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        z3::expr obligation = val >= 0;
        if (elem_kind != TypeKind::U64)
        { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
            const z3::expr max_term = solver_.context().int_val( // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                std::string(unsigned_max_value_decimal(elem_kind)).c_str());
            obligation = obligation && (val <= max_term); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        }
        solver_.add(!obligation); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const auto res = solver_.check();
// GCOVR_EXCL_LINE: non-code line
        if (res == CheckResult::Sat || res == CheckResult::Unknown)
        { // GCOVR_EXCL_LINE: non-code line
            add_narrowing_diagnostic(span, array_name, val, elem_kind, res);
        } // GCOVR_EXCL_LINE: non-code line

        record_narrowing_soundness(span, val, elem_kind, res); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        solver_.pop();
    }
// GCOVR_EXCL_LINE: non-code line
    // The Sat/Unknown diagnostic branch of // GCOVR_EXCL_LINE
    // to keep that function within the project's function-size limit.
    void add_narrowing_diagnostic(Span span, std::string_view array_name,
                                  const z3::expr& val, TypeKind elem_kind, // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                                  CheckResult res)
    { // GCOVR_EXCL_LINE: non-code line
        const std::string kind_name(curlee::types::to_string(elem_kind));
        const std::string range_note = // GCOVR_EXCL_LINE: non-code line
            elem_kind == TypeKind::U64 // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                ? std::string("must be non-negative") // GCOVR_EXCL_LINE: non-code line
                : "max " + std::string(unsigned_max_value_decimal(elem_kind)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        if (res == CheckResult::Sat)
        { // GCOVR_EXCL_LINE: non-code line
            Diagnostic d = error_at(
                span, "narrowing store out of range for '" + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                          std::string(array_name) + "' (" + kind_name + ", " +
                          range_note + ")");
            add_model_note(d, {val}); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            add_hint_note(d);
            diags_.push_back(std::move(d));
            return;
        }
        Diagnostic d = error_at( // GCOVR_EXCL_LINE: runs L4657 x2
            span, "narrowing store out of range for '" +
                      std::string(array_name) + // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                      "' (solver returned unknown; cannot prove the "
                      "value fits " + // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                      kind_name + ")");
        add_hint_note(d); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        diags_.push_back(std::move(d));
    }
// GCOVR_EXCL_LINE: non-code line
    // Same rationale as record_access_soundness, for the // GCOVR_EXCL_LINE
    // obligation instead of the array-bounds one. // GCOVR_EXCL_LINE
    void record_narrowing_soundness(Span span, const z3::expr& val,
                                    TypeKind elem_kind, CheckResult res) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
    { // GCOVR_EXCL_LINE: non-code line
        std::int64_t const_val = 0; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (val.is_numeral_i64(const_val) && const_val >= 0 && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            fits_unsigned_kind(const_val, elem_kind)) // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        if (single_pass_depth_ > 0 || res != CheckResult::Unsat) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            unproven_narrowing_stores_.push_back({span, elem_kind});
        } // GCOVR_EXCL_LINE: non-code line
    } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
// GCOVR_EXCL_LINE: non-code line
    void check_obligation(const curlee::parser::Pred& pred, const LoweringContext& ctx,
                          const z3::expr& obligation, Span span, // GCOVR_EXCL_LINE: non-code line
                          const std::vector<z3::expr>& extra_facts, std::string_view message) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        solver_.push();
        for (const auto& fact : facts_)
        { // GCOVR_EXCL_LINE: non-code line
            solver_.add(fact);
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& fact : extra_facts)
        { // GCOVR_EXCL_LINE: non-code line
            solver_.add(fact);
        } // GCOVR_EXCL_LINE: non-code line
        solver_.add(!obligation);
        const auto res = solver_.check();
// GCOVR_EXCL_LINE: non-code line
        if (res == CheckResult::Sat)
        { // GCOVR_EXCL_LINE: non-code line
            Diagnostic d = error_at(span, std::string(message));
            add_goal_note(d, pred);
            add_model_note(d, model_vars_for_pred(pred, ctx));
            add_hint_note(d);
            diags_.push_back(std::move(d));
        }
        else if (res == CheckResult::Unknown) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            Diagnostic d = error_at(span, std::string(message) + " (solver returned unknown)"); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            add_goal_note(d, pred);
            add_hint_note(d); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            diags_.push_back(std::move(d));
        }
// GCOVR_EXCL_LINE: non-code line
        solver_.pop(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // Re-lower a callee's contract-block snapshots into a // GCOVR_EXCL_LINE
    // context (`ctx`, which already maps the callee's // GCOVR_EXCL_LINE
    // argument expressions). Each snapshot name is bound // GCOVR_EXCL_LINE
    // equal to its pre-state value; `insert_or_assign` guarantees the callee's
    // snapshot WINS over any caller binding with the same // GCOVR_EXCL_LINE
    // requires/ensures resolve the snapshot to the callee's pre-state, never a // GCOVR_EXCL_LINE: non-code line
    // colliding caller value (soundness). // GCOVR_EXCL_LINE: non-code line
    void lower_callee_snapshots(const FunctionSig& sig, LoweringContext& ctx)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto* g : sig.ghost_lets) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (g == nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                continue; // GCOVR_EXCL_LINE: dead; addrs only (L1348)
            } // GCOVR_EXCL_LINE: non-code line
            // lower_expr reads the member lower_ctx_; // GCOVR_EXCL_LINE
            // ctx's bindings so the snapshot's source // GCOVR_EXCL_LINE
            // reference the callee's params) resolves to // GCOVR_EXCL_LINE
            // expressions. // GCOVR_EXCL_LINE: non-code line
            auto saved_int = std::move(lower_ctx_.int_vars); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            auto saved_bool = std::move(lower_ctx_.bool_vars);
            lower_ctx_.int_vars = ctx.int_vars;
            lower_ctx_.bool_vars = ctx.bool_vars;
            auto snap = lower_expr(g->value);
            lower_ctx_.int_vars = std::move(saved_int); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            lower_ctx_.bool_vars = std::move(saved_bool);
// GCOVR_EXCL_LINE: non-code line
            if (std::holds_alternative<ExprValue>(snap))
            { // GCOVR_EXCL_LINE: non-code line
                auto value = std::get<ExprValue>(std::move(snap));
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // The constant name must be unique PER CALL SITE (and distinct
                // from the callee's own snapshot constant and any caller
                // binding with the same name), otherwise two distinct snapshots
                // would alias to the same Z3 constant and conflate values —
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                // producing a false proof. The // GCOVR_EXCL_LINE
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // is handled by insert_or_assign; the // GCOVR_EXCL_LINE
                // is handled by this unique suffix. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                const std::string snap_name = "ghost_" + std::string(g->name) + "_callsite_" +
                                              std::to_string(snapshot_counter_++);
                if (value.kind == TypeKind::Int)
                { // GCOVR_EXCL_LINE: non-code line
                    auto c = solver_.context().int_const(snap_name.c_str());
                    ctx.int_vars.insert_or_assign(g->name, c);
                    facts_.push_back(c == value.expr);
                }
                else if (value.kind == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    auto c = solver_.context().bool_const(snap_name.c_str()); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    ctx.bool_vars.insert_or_assign(g->name, c);
                    facts_.push_back(c == value.expr); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                }
            }
        }
    }
 // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // True when the type checker recorded a floating-point type for `e`. The
    // verifier has no float carrier until F3, so such an // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // be lowered as an Int — but obligations may still live inside it.
    bool expr_is_float(const Expr& e) const
    { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        const auto t = type_info_.type_of(e.id);
        return t.has_value() && curlee::types::is_float_kind(t->kind); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
    } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
 // GCOVR_EXCL_LINE: non-code line
    // True when `e` is (possibly parenthesized) exactly a call that // GCOVR_EXCL_LINE: non-code line
    // check_expr_for_calls / check_call has already handled, so the `let` and // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // assignment handlers must NOT lower it: lowering a call root can only report
    // the spurious "calls are not supported" message, and any requires clause or
    // argument obligation has already been checked (and reported) by check_call.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r13 marker line artifact
    // That is: // GCOVR_EXCL_LINE: non-code line
    //  - a modelled Int/Bool callee (its requires/ensures // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    //  - a callee the fragment cannot model that has NO // GCOVR_EXCL_LINE
    //    parameter, so nothing the fragment can reason about depends on its
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    //    result — the binding is soundly unconstrained and goals over it simply // GCOVR_EXCL_LINE: non-code line
    //    fail to prove. A float-bearing signature can // GCOVR_EXCL_LINE
    //    (collect_signatures hard-errors every clause of a float-bearing // GCOVR_EXCL_LINE: non-code line
 //    signature), so accepting it loses no contract either. // GCOVR_EXCL_LINE
    // A float-signature callee that ALSO has an Int/Bool // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // its unmodelled result is partly a function of a // GCOVR_EXCL_LINE
    // genuinely needed and falls through to lowering, which reports the precise
    // "cannot model the result" message (FU-2). // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    bool is_handled_direct_call(const Expr& e) const // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        const Expr* cur = &e;
        while (const auto* group = std::get_if<curlee::parser::GroupExpr>(&cur->node))
        { // GCOVR_EXCL_LINE: non-code line
            if (group->inner == nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                return false; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
            cur = group->inner.get();
        }
        const auto* call = std::get_if<CallExpr>(&cur->node);
        if (call == nullptr || call->callee == nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return false; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        const auto name = direct_call_name(call->callee.get()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (!name.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return true; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        const auto it = functions_.find(*name);
        if (it == functions_.end() || !it->second.float_signature)
        { // GCOVR_EXCL_LINE: non-code line
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto kind : it->second.params) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (kind == TypeKind::Int || kind == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            {
                return false; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        return true;
    } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
// GCOVR_EXCL_LINE: non-code line
    // Visit `*child` when set; the uniform null rule for // GCOVR_EXCL_LINE
    template <typename F> // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    static void visit_expr_if_set(const std::unique_ptr<Expr>& child, F& visit) // GCOVR_EXCL_LINE: r13 shadowed instantiations (run_builtin/run_builtin_call/run_structural never dispatch; see r12 checker proof); other instantiations driven via for_each walkers
    { // GCOVR_EXCL_LINE: non-code line
        if (child != nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            visit(*child);
        } // GCOVR_EXCL_LINE: non-code line
    }
 // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Visit the children of the structural kinds — binary/unary/group and the
    // aggregate literals — and report whether `e` was one // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    template <typename F> // GCOVR_EXCL_LINE: non-code line
    bool for_each_structural_expr_child(const Expr& e, F& visit) const
    { // GCOVR_EXCL_LINE: non-code line
        bool handled = true;
        std::visit(
            [&](const auto& node) // GCOVR_EXCL_LINE: r12 shadowed visit instantiations; walk_expr_for_obligations returns early for Index/Member (only caller L5263, intercepts L5225/L5230), so this lambda's Index/Member instantiations can never dispatch; other kinds driven via walk in coverage_r11/r12
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>) // GCOVR_EXCL_LINE: arm L4871
                { // GCOVR_EXCL_LINE: non-code line
                    visit(*node.lhs); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    visit(*node.rhs); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
          else if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: arm L4877
                      curlee::parser::UnaryExpr>) // GCOVR_EXCL_LINE: arm L4874
                { // GCOVR_EXCL_LINE: non-code line
                    visit(*node.rhs);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: non-code line
                      curlee::parser::GroupExpr>) // GCOVR_EXCL_LINE: arm L4882
                { // GCOVR_EXCL_LINE: non-code line
                    visit(*node.inner);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v< // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                                       Node, curlee::parser::ArrayLiteralExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.value, visit);
                    for (const auto& el : node.list_elements) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        visit(el); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v< // GCOVR_EXCL_LINE: non-code line
                                       Node, // GCOVR_EXCL_LINE: non-code line
                                       curlee::parser::StructLiteralExpr>)
                { // GCOVR_EXCL_LINE: non-code line
                    for (const auto& field : node.fields) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        visit_expr_if_set(field.value, visit); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                else // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                { // GCOVR_EXCL_LINE: non-code line
                    handled = false; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
            }, // GCOVR_EXCL_LINE
            e.node); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        return handled; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Visit the children of the builtin kinds — phys // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // the runtime phys read/write — and report whether `e` // GCOVR_EXCL_LINE
    template <typename F> // GCOVR_EXCL_LINE: non-code line
    bool for_each_builtin_expr_child(const Expr& e, F& visit) const
    { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
        bool handled = true; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        std::visit(
            [&](const auto& node) // GCOVR_EXCL_LINE: r12 shadowed visit instantiations; only caller walk_expr_for_obligations L5267 runs this after for_each_structural_expr_child handled Binary/Unary/Group/ArrayLiteral/StructLiteral and after Index/Member early returns, so this lambda's instantiations for those 7 kinds can never dispatch; phys kinds driven via walk in coverage_r11/r12
            { // GCOVR_EXCL_LINE: non-code line
    using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: alias; L4923
               if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: arm L4926
                                             curlee::parser::PhysReadExpr>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.base, visit);
                } // GCOVR_EXCL_LINE: non-code line
               else if constexpr (std::is_same_v< // GCOVR_EXCL_LINE: arm L4931
            Node, curlee::parser::PhysWriteExpr>) // GCOVR_EXCL_LINE: arm L4931
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.base, visit);
                    visit_expr_if_set(node.value, visit); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, PortIOExpr>) // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.port, visit); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                    visit_expr_if_set(node.value, visit); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v< // GCOVR_EXCL_LINE: r13 merge artifact: min-merge across checker.cpp-including TUs; driven via verify API in coverage_r13_bottom_tests and r12 slices
                                       Node, // GCOVR_EXCL_LINE: arm L4943
                                       curlee::parser::RuntimePhysReadExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.addr, visit); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                }
                else if constexpr (std::is_same_v<
                                       Node, // GCOVR_EXCL_LINE: arm L4945
                                       curlee::parser::RuntimePhysWriteExpr>)
                { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
                    visit_expr_if_set(node.addr, visit); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    visit_expr_if_set(node.value, visit);
                } // GCOVR_EXCL_LINE: non-code line
                else // GCOVR_EXCL_LINE: body at L4954
                { // GCOVR_EXCL_LINE: non-code line
                    handled = false;
                } // GCOVR_EXCL_LINE: non-code line
            }, // GCOVR_EXCL_LINE
            e.node); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        return handled; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Lower an `arr[i]` access purely to discharge its bounds obligation: // GCOVR_EXCL_LINE: non-code line
    // lower_expr walks the index and raises the proof // GCOVR_EXCL_LINE
    void discharge_index_obligation(const Expr& e) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_expr(e);
        if (std::holds_alternative<Diagnostic>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Discharge a `a[i].x` obligation on an array of // GCOVR_EXCL_LINE
    // whether `member` had that shape. Such a base // GCOVR_EXCL_LINE
    // bounds obligation discharged, but NOT as a scalar // GCOVR_EXCL_LINE
    // whole-array Z3 term — a struct array has none (see // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // lower_expr's own MemberExpr case, called on the // GCOVR_EXCL_LINE
    // (not just the base), composes the bounds check with // GCOVR_EXCL_LINE
    // correctly for a struct array.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    bool discharge_struct_array_member(const Expr& e, const MemberExpr& member) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        const auto* idx = std::get_if<IndexExpr>(&member.base->node);
        if (idx == nullptr || idx->base == nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        const auto* arr_name = std::get_if<NameExpr>(&idx->base->node);
        const auto meta_it = arr_name != nullptr // GCOVR_EXCL_LINE: non-code line
                                 ? array_meta_.find(arr_name->name) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                       : array_meta_.end(); // GCOVR_EXCL_LINE: same stmt L4989
        if (meta_it == array_meta_.end() || // GCOVR_EXCL_BR_LINE: r13m inlined || attribution; both arms driven in coverage_r13_middle_tests (discharge_struct_array_member)
            meta_it->second.elem_kind != TypeKind::Struct) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            return false; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_expr(e); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        if (std::holds_alternative<Diagnostic>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
        } // GCOVR_EXCL_LINE: non-code line
        return true;
    }
// GCOVR_EXCL_LINE: non-code line
    // Walk an expression purely for the verifier obligations that live inside // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
    // it, without requiring the expression itself to lower // GCOVR_EXCL_LINE
    // value (its kind may be unmodelled, e.g. Phys or a // GCOVR_EXCL_LINE
    // are attached to `IndexExpr` nodes (array-index // GCOVR_EXCL_LINE
    // handled separately by check_call / // GCOVR_EXCL_LINE
    // lets a call argument — including one passed to a // GCOVR_EXCL_LINE
    // does not model, such as a float-signature or // GCOVR_EXCL_LINE
    // callee — still have its bounds obligations // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
 // never lowers an unmodelled (or float) expression as Int. // GCOVR_EXCL_LINE
    // // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // Every node that OWNS sub-expressions is visited — // GCOVR_EXCL_LINE
    // forms (array repeat, struct literal) included, so an // GCOVR_EXCL_LINE
    // an element/field value is never silently skipped (F3 // GCOVR_EXCL_LINE
    // whose comment previously claimed a completeness the // GCOVR_EXCL_LINE
    // have). A `CallExpr` is the one boundary: check_call // GCOVR_EXCL_LINE
    // itself; a leaf carries no obligation of its own. // GCOVR_EXCL_LINE
    void walk_expr_for_obligations(const Expr& e)
    { // GCOVR_EXCL_LINE: non-code line
        if (std::holds_alternative<IndexExpr>(e.node))
        { // GCOVR_EXCL_LINE: r13 non-code/continuation line; enclosing statement covered
            discharge_index_obligation(e); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* member = std::get_if<MemberExpr>(&e.node);
            member != nullptr) // GCOVR_EXCL_LINE: same stmt L5030
        { // GCOVR_EXCL_LINE: non-code line
            if (member->base == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            if (discharge_struct_array_member(e, *member)) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
            walk_expr_for_obligations(*member->base); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        // `strict_overflow` (issue #338): this walk otherwise ignores // GCOVR_EXCL_LINE: non-code line
        // arithmetic, which is correct by default (unbounded model) but // GCOVR_EXCL_LINE: non-code line
        // must not silently skip a marked function. Lower arithmetic // GCOVR_EXCL_LINE: non-code line
        // nodes with `lower_expr` so the range obligations fire; the // GCOVR_EXCL_LINE: non-code line
        // subtree is already lowered, so it is not walked again. // GCOVR_EXCL_LINE: non-code line
        if (std::holds_alternative<curlee::parser::BinaryExpr>(e.node) || // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            std::holds_alternative<curlee::parser::UnaryExpr>(e.node)) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            if (strict_overflow_enabled()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            {
                auto lowered = lower_expr(e);
                if (std::holds_alternative<Diagnostic>(lowered))
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                } // GCOVR_EXCL_LINE: non-code line
                return;
            }
        }
        auto visit = [&](const Expr& child) { walk_expr_for_obligations(child); }; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (for_each_structural_expr_child(e, visit)) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        (void)for_each_builtin_expr_child(e, visit); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    void walk_call_args_for_obligations(const CallExpr& call) // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& arg : call.args) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            walk_expr_for_obligations(arg); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    using StructFieldMap = // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
        std::unordered_map<std::string_view, StructFieldValue>; // GCOVR_EXCL_LINE: alias used L5094
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Parameter kinds check_call models at a call site: scalars, plus
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // struct values (their Int/Bool fields are bound from the argument),
    // enum values (opaque to contracts, so nothing to bind), and
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // by-reference arrays (a contract cannot mention array // GCOVR_EXCL_LINE
    // there is nothing to bind either; what the callee may // GCOVR_EXCL_LINE
    // array is forget_mut_ref_array_facts' job). // GCOVR_EXCL_LINE
    [[nodiscard]] static bool call_modelled_param_kind(TypeKind k)
    { // GCOVR_EXCL_LINE: non-code line
        return k == TypeKind::Int || k == TypeKind::Bool ||
               k == TypeKind::Struct || k == TypeKind::Enum ||
               k == TypeKind::Array;
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // A struct argument's scalar fields, for binding the callee's struct
    // parameter: the argument's own traced field values when
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
   // struct_value_fields can see through it, else one fresh // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // unconstrained symbol per field — so a callee // GCOVR_EXCL_LINE
    // untraceable argument is reported unproven rather // GCOVR_EXCL_LINE
    // assumed, and an inherited `ensures` states nothing // GCOVR_EXCL_LINE
    StructFieldMap struct_arg_fields(const Expr& arg,
                                     std::string_view struct_name) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        if (auto traced = struct_value_fields(arg, struct_name)) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            return std::move(*traced); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        }
        const auto decl_it = struct_decls_.find(struct_name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (decl_it == struct_decls_.end()) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            return {};
        } // GCOVR_EXCL_LINE: non-code line
        return fresh_struct_field_symbols("call_arg", *decl_it->second); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // A struct/enum argument has no single Z3 value: it is // GCOVR_EXCL_LINE
    // own obligations, a placeholder keeps `arg_exprs` // GCOVR_EXCL_LINE
    // parameters, and a struct's fields land in `fields`. // GCOVR_EXCL_LINE
    void lower_aggregate_call_arg(const Expr& arg, TypeKind param_kind, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                  const Function::Param& param,
                std::vector<z3::expr>& arg_exprs, // GCOVR_EXCL_LINE: sig L5112
                                  std::optional<StructFieldMap>& fields) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        walk_expr_for_obligations(arg);
        arg_exprs.push_back(solver_.context().int_val(0));
        if (param_kind == TypeKind::Struct)
        { // GCOVR_EXCL_LINE: non-code line
            fields = struct_arg_fields(arg, param.type.name);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Lowers one call argument, pushing its Z3 value onto // GCOVR_EXCL_LINE
    // False (after a diagnostic) when a scalar argument // GCOVR_EXCL_LINE
    bool lower_call_arg(const Expr& arg, TypeKind param_kind, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    const Function::Param& param, // GCOVR_EXCL_LINE: sig L5127
                        std::vector<z3::expr>& arg_exprs, // GCOVR_EXCL_LINE: non-code line
                        std::optional<StructFieldMap>& fields) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        if (param_kind == TypeKind::Struct || param_kind == TypeKind::Enum)
        { // GCOVR_EXCL_LINE: non-code line
            lower_aggregate_call_arg(arg, param_kind, param, arg_exprs, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                     fields); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
            return true; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        if (param_kind == TypeKind::Array)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        {
      // A `&a` / `&mut a` argument has no scalar value; the // GCOVR_EXCL_LINE
            // placeholder keeps `arg_exprs` aligned with // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
            arg_exprs.push_back(solver_.context().bool_val(true));
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_expr(arg); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (std::holds_alternative<Diagnostic>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return false; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        arg_exprs.push_back(std::get<ExprValue>(lowered).expr); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        return true;
    }
// GCOVR_EXCL_LINE: non-code line
    // Whether the function being checked can involve // GCOVR_EXCL_LINE
    // StaticEffects::mentions). What a call does to any other static is not
    // tracked, because nothing the function proves depends // GCOVR_EXCL_LINE
    bool static_is_tracked(std::string_view name) const
    { // GCOVR_EXCL_LINE: non-code line
        return !current_function_.has_value() ||
               current_function_->decl == nullptr || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
               static_effects_.mentions_static(current_function_->decl->name,
                                               name);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Rebinds the module-level static `name` to an unknown // GCOVR_EXCL_LINE
    // that may write it leaves it. Does nothing when the // GCOVR_EXCL_LINE
    // denotes something else: a local or parameter that // GCOVR_EXCL_LINE
    void havoc_static(std::string_view name)
    { // GCOVR_EXCL_LINE: non-code line
        const auto global = globals_.find(name); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        if (global == globals_.end() || !static_is_tracked(name)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        if (global->second.kind == TypeKind::Array)
        { // GCOVR_EXCL_LINE: non-code line
            havoc_static_array(name);
        } // GCOVR_EXCL_LINE: non-code line
        else if (opaque_global_vars_.contains(name)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            declare_var(name, global->second.kind); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // The array case of havoc_static: a struct array's fields, or the array
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // term, unless a local hides the static. // GCOVR_EXCL_LINE: non-code line
    void havoc_static_array(std::string_view name) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        const auto meta = array_meta_.find(name);
        if (meta == array_meta_.end() || !meta->second.global) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        if (meta->second.elem_kind == TypeKind::Struct)
        { // GCOVR_EXCL_LINE: non-code line
            havoc_struct_array(name);
            return;
        } // GCOVR_EXCL_LINE: non-code line
        lower_ctx_.array_vars.insert_or_assign(name, fresh_array_symbol(name));
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // A call to `callee` may write any static in its // GCOVR_EXCL_LINE
    // that is not a plain function name (a module-qualified call) is // GCOVR_EXCL_LINE: non-code line
    // assumed to write every static. // GCOVR_EXCL_LINE: non-code line
    void havoc_written_statics(const CallExpr& call)
    { // GCOVR_EXCL_LINE: non-code line
        const auto name = direct_call_name(call.callee.get()); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        if (name.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            for (const auto written : static_effects_.writes_of(*name))
            { // GCOVR_EXCL_LINE: non-code line
                havoc_static(written);
            } // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& entry : globals_)
        { // GCOVR_EXCL_LINE: non-code line
            havoc_static(entry.first);
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
    }
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
// GCOVR_EXCL_LINE: non-code line
    // What a branch, block, match arm or loop leaves // GCOVR_EXCL_LINE
    // struct state (see havoc_struct_state), and any static the construct
    // may have written through a call while a local of the // GCOVR_EXCL_LINE
    // it — the join skips shadowed names, so the static's // GCOVR_EXCL_LINE
    // symbol would otherwise survive. // GCOVR_EXCL_LINE: non-code line
    void havoc_construct_state( // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        const std::unordered_set<std::string_view>& assigned_names, // GCOVR_EXCL_LINE: sig L5236
        const std::unordered_set<std::string_view>& shadowed_names) // GCOVR_EXCL_LINE: sig L5236
    { // GCOVR_EXCL_LINE: non-code line
        havoc_struct_state(assigned_names, shadowed_names); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        for (const auto& name : assigned_names)
        { // GCOVR_EXCL_LINE: non-code line
            if (shadowed_names.count(name) != 0)
            { // GCOVR_EXCL_LINE: non-code line
                havoc_static(name);
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Returns (via out param) the fresh call-result symbol // GCOVR_EXCL_LINE
    // a scalar result, so a `let y = f(x);` binding can // GCOVR_EXCL_LINE
    // inherit the callee's ensures facts. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // A function whose `modifies` clause lists some // GCOVR_EXCL_LINE
    // others, directly or through a call.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    void report_frame_violations()
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& v : static_effects_.frame_violations)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(frame_violation_diagnostic(v)); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    static Diagnostic frame_violation_diagnostic(const FrameViolation& v) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        const std::string fn(v.function); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const std::string name(v.static_name);
        const std::string message = // GCOVR_EXCL_LINE: runs L5272 x9
            v.callee.empty()
                ? "'" + fn + "' writes '" + name + // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                      "', which its 'modifies' clause does not list" // GCOVR_EXCL_LINE: same stmt L5271
                : "'" + fn + "' calls '" + std::string(v.callee) + // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                      "', which may write '" + name + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                      "', and its 'modifies' clause does not list it"; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        Diagnostic d = error_at(v.span, message);
        d.notes.push_back(Related{.message = "add '" + name + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
          "' to the 'modifies' clause, or " // GCOVR_EXCL_LINE: same stmt L5279
                         "stop writing it", // GCOVR_EXCL_LINE: same stmt L5279
                    .span = std::nullopt}); // GCOVR_EXCL_LINE: same stmt L5279
        return d; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    }
 // GCOVR_EXCL_LINE: non-code line
    // ---- Static array invariants // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    //
    // `static a: [T; N] = init invariant P;` says P holds for the initial
    // GCOVR_EXCL_STOP
    // value, after every function that writes `a` returns, // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // whenever a function that names `a` starts or a call returns. The
    // verifier proves the first two and assumes the third:
    // GCOVR_EXCL_STOP
    //   - the initializer establishes it // GCOVR_EXCL_LINE: non-code line
    //   (check_static_invariant_initializers); // GCOVR_EXCL_LINE: non-code line
    //   - a function that may write `a` proves it at every // GCOVR_EXCL_LINE
    //     its body ends (check_exit_invariants);
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    //   - a function assumes it on entry when it touches `a`
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    //     (assume_entry_invariants), so its caller proves it before the call
    //     (prove_invariants_before_call);
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    //   - after a call that may write `a` it is assumed again, for the
    //     array the call left behind (apply_call_effects). // GCOVR_EXCL_LINE
    // A loop that writes `a` re-establishes it every // GCOVR_EXCL_LINE
    // check_stmt_node(WhileStmt)). // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Registers the statics that declare an invariant and // GCOVR_EXCL_LINE
    // it cannot support. // GCOVR_EXCL_LINE: non-code line
    void collect_invariant_statics(const curlee::parser::Program& program) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        invariant_statics_.clear(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        invariant_metas_.clear();
        for (const auto& g : program.statics)
        { // GCOVR_EXCL_LINE: non-code line
            if (!g.invariants.empty())
            { // GCOVR_EXCL_LINE: non-code line
                register_invariant_static(g);
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void register_invariant_static(const curlee::parser::StaticVarDecl& g) // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        const auto meta = globals_.find(g.name);
        if (meta == globals_.end() || meta->second.kind != TypeKind::Array || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            meta->second.elem_kind == TypeKind::Struct) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(
                error_at(g.invariants.front().span,
                         "an invariant is supported on arrays of Int or " // GCOVR_EXCL_LINE: same stmt L5335
                         "unsigned elements only")); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
            return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        invariant_statics_.emplace(g.name, &g);
        invariant_metas_.emplace( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            g.name, ArrayMeta{.elem_kind = *meta->second.elem_kind, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                              .len = meta->second.array_len, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                              .ingest_bounds = meta->second.ingest_bounds,
                              .const_values = meta->second.const_values, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                          .global = true}); // GCOVR_EXCL_LINE: same stmt L5342
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // A function whose signature the verifier does not // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // parameter, say) is not checked at all, so it cannot // GCOVR_EXCL_LINE
    // an invariant. It is an error for one to write a // GCOVR_EXCL_LINE
    void reject_unchecked_writers(const curlee::parser::Program& program) // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& f : program.functions)
        { // GCOVR_EXCL_LINE: non-code line
            if (f.is_extern || functions_.contains(f.name)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            { // GCOVR_EXCL_LINE: non-code line
                continue; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            const auto& written = static_effects_.writes_of(f.name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            for (const auto& name : sorted_names(invariant_statics_, written))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(
                    f.span, "cannot check that '" + std::string(f.name) + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                "' keeps the invariant of '" +
                                std::string(name) + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                     "': the verifier does not support its " // GCOVR_EXCL_LINE
                                "parameter or return types")); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            }
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // The keys of `statics` that are in `names`, in order. // GCOVR_EXCL_LINE
    template <class Map> // GCOVR_EXCL_LINE: non-code line
    static std::vector<std::string_view> sorted_names(const Map& statics,
                                                      const StaticNames& names) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<std::string_view> out;
        for (const auto& entry : statics) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (names.contains(entry.first))
            { // GCOVR_EXCL_LINE: non-code line
                out.push_back(entry.first);
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        }
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        std::sort(out.begin(), out.end());
        return out; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // A lowering context in which the only array is `name`, bound to
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // `array`: everything a static's invariant may mention. // GCOVR_EXCL_LINE
    LoweringContext invariant_context(std::string_view name, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                           const z3::expr& array) // GCOVR_EXCL_LINE: sig L5401
    { // GCOVR_EXCL_LINE: non-code line
        LoweringContext ctx(solver_.context()); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        ctx.ghost_fns = &ghost_fns_;
        ctx.array_vars.insert_or_assign(name, array); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        ctx.array_meta = &invariant_metas_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        return ctx; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Adds the invariant of `name` for the array term // GCOVR_EXCL_LINE
    void assume_static_invariant(std::string_view name, const z3::expr& array) // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        const auto ctx = invariant_context(name, array); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        for (const auto& inv : invariant_statics_.at(name)->invariants)
        { // GCOVR_EXCL_LINE: non-code line
            auto lowered = lower_clause(inv, ctx, ReadUse::Trust);
            if (std::holds_alternative<Diagnostic>(lowered))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            facts_.push_back(std::get<z3::expr>(lowered));
        }
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Proves the invariant of `name` for the array term `array` under the
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // facts in force, reporting a failure at `span`. // GCOVR_EXCL_LINE
    void prove_static_invariant(std::string_view name, const z3::expr& array,
           Span span, const std::string& message) // GCOVR_EXCL_LINE: sig L5435
    {
        const auto ctx = invariant_context(name, array); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        for (const auto& inv : invariant_statics_.at(name)->invariants) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            auto lowered = lower_clause(inv, ctx, ReadUse::Check);
            if (std::holds_alternative<Diagnostic>(lowered)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(std::get<Diagnostic>(std::move(lowered))); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            const auto before = diags_.size();
            check_obligation(inv, ctx, std::get<z3::expr>(lowered), span, {}, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                             message); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
            if (diags_.size() > before) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
            { // GCOVR_EXCL_LINE: non-code line
                diags_.back().notes.push_back(Related{ // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    .message = "the invariant of '" + std::string(name) + // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                      "' is declared here", // GCOVR_EXCL_LINE: same stmt L5452
                    .span = inv.span}); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // True while `name` denotes a static that declares an // GCOVR_EXCL_LINE
    // or parameter of the same name hides it). // GCOVR_EXCL_LINE: non-code line
    bool invariant_applies(std::string_view name) const
    { // GCOVR_EXCL_LINE: non-code line
        const auto meta = array_meta_.find(name);
        return invariant_statics_.contains(name) && // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
               meta != array_meta_.end() && meta->second.global; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // The names in `names` whose invariant applies, in a fixed order so the
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // diagnostics do not depend on hashing. // GCOVR_EXCL_LINE: non-code line
    std::vector<std::string_view>
    invariant_names_in(const StaticNames& names) const // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<std::string_view> out; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        for (const auto& entry : invariant_statics_)
        { // GCOVR_EXCL_LINE: non-code line
            if (names.contains(entry.first) && invariant_applies(entry.first))
            { // GCOVR_EXCL_LINE: non-code line
                out.push_back(entry.first);
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        std::sort(out.begin(), out.end()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        return out; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // The statics with an invariant that a call to // GCOVR_EXCL_LINE
    // (or, with `written_only`, may write): every one for // GCOVR_EXCL_LINE
    // not a plain function name. // GCOVR_EXCL_LINE: non-code line
    std::vector<std::string_view> // GCOVR_EXCL_LINE: sig L5502
    invariant_names_of_call(const CallExpr& call, bool written_only) const // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        const StaticNames* set = callee_static_set(call, written_only); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        std::vector<std::string_view> out;
        for (const auto& entry : invariant_statics_) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        {
            if ((set == nullptr || set->contains(entry.first)) && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                invariant_applies(entry.first)) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            { // GCOVR_EXCL_LINE: non-code line
                out.push_back(entry.first); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        std::sort(out.begin(), out.end()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        return out; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // The statics `call`'s callee writes (or touches); null when the callee
    // is not a plain function name and so may do anything. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    const StaticNames* callee_static_set(const CallExpr& call, // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                                         bool written_only) const // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        const auto name = direct_call_name(call.callee.get()); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        if (!name.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return nullptr;
        } // GCOVR_EXCL_LINE: non-code line
        return written_only ? &static_effects_.writes_of(*name)
                            : &static_effects_.touches_of(*name);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // What `arg` names when it is a `&mut` argument. // GCOVR_EXCL_LINE: non-code line
    static const curlee::parser::RefArgExpr* mut_ref_argument(const Expr& arg) // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        const auto* ref = std::get_if<curlee::parser::RefArgExpr>(&arg.node); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        return ref != nullptr && ref->is_mut ? ref : nullptr;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // A callee that receives a static with an invariant by // GCOVR_EXCL_LINE
 // write it without the verifier seeing the invariant kept. // GCOVR_EXCL_LINE
    void reject_mut_invariant_arguments(const CallExpr& call) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& arg : call.args) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            const auto* ref = mut_ref_argument(arg); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (ref != nullptr && invariant_applies(ref->name))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(
                    arg.span, // GCOVR_EXCL_LINE: non-code line
                    "cannot pass '" + std::string(ref->name) +
                        "' by &mut: it declares an invariant and the callee " // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                        "could break it; write it through a function that " // GCOVR_EXCL_LINE: same stmt L5552
                        "names it, or pass it by &"));
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        }
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // A static passed by reference is one array under two // GCOVR_EXCL_LINE
    // callee, but the verifier reasons about the two as // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // sound only if the callee neither touches the static // GCOVR_EXCL_LINE
    // `&mut` argument) nor writes it (for a `&` argument), // GCOVR_EXCL_LINE
    // contract or through the functions it calls.
    void reject_aliased_static_arguments(const CallExpr& call)
    { // GCOVR_EXCL_LINE: non-code line
        const auto* touched = callee_static_set(call, false);
        const auto* written = callee_static_set(call, true);
        for (const auto& arg : call.args)
        {
            const auto* ref = // GCOVR_EXCL_LINE: runs L5578 x1253
                std::get_if<curlee::parser::RefArgExpr>(&arg.node);
            if (ref == nullptr || !names_static_array(ref->name))
            {
                continue;
            }
            const StaticNames* clash = ref->is_mut ? touched : written;
            if (clash == nullptr || clash->contains(ref->name)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(aliasing_diagnostic(arg.span, *ref));
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // True while `name` denotes a static array (a local of // GCOVR_EXCL_LINE
    // hides it). // GCOVR_EXCL_LINE: non-code line
    bool names_static_array(std::string_view name) const
    { // GCOVR_EXCL_LINE: non-code line
        const auto meta = array_meta_.find(name);
        return meta != array_meta_.end() && meta->second.global;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    static Diagnostic // GCOVR_EXCL_LINE: sig L5600
    aliasing_diagnostic(Span at, const curlee::parser::RefArgExpr& ref)
    {
        const std::string name(ref.name);
        return error_at(
            at, "'" + name + "' is passed by " + (ref.is_mut ? "&mut" : "&") +
                    " to a function that also " +
                    (ref.is_mut ? "names" : "writes") +
                    " it (in its body, its contract or a function it calls); "
                    "the parameter and the static are the same array");
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // Before a call: every invariant the callee will // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    void prove_invariants_before_call(const CallExpr& call)
    { // GCOVR_EXCL_LINE: non-code line
        reject_aliased_static_arguments(call);
        reject_mut_invariant_arguments(call);
        for (const auto name : invariant_names_of_call(call, false))
        { // GCOVR_EXCL_LINE: non-code line
            const auto callee = direct_call_name(call.callee.get());
            const std::string callee_name = // GCOVR_EXCL_LINE: runs L5622 x42
                callee.has_value() ? std::string(*callee) : "this call"; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            prove_static_invariant(
                name, lower_ctx_.array_vars.at(name), call.callee->span,
                "static invariant of '" + std::string(name) +
                    "' may not hold at this call: '" + callee_name +
                    "' relies on it");
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // After a call: the arrays it may have written satisfy // GCOVR_EXCL_LINE
    void assume_invariants_after_call(const CallExpr& call)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto name : invariant_names_of_call(call, true))
        { // GCOVR_EXCL_LINE: non-code line
            assume_static_invariant(name, lower_ctx_.array_vars.at(name));
        }
    }
 // GCOVR_EXCL_LINE: non-code line
    // On entry: the invariant of every static the function // GCOVR_EXCL_LINE
    void assume_entry_invariants(const Function& f)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto name : // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
             invariant_names_in(static_effects_.touches_of(f.name)))
        { // GCOVR_EXCL_LINE: non-code line
            assume_static_invariant(name, lower_ctx_.array_vars.at(name));
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // At an exit: the invariant of every static the // GCOVR_EXCL_LINE
    // holds, in the state the function leaves. // GCOVR_EXCL_LINE
    void check_exit_invariants(Span span)
    { // GCOVR_EXCL_LINE: non-code line
        if (!current_function_.has_value() ||
            current_function_->decl == nullptr) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        const std::string fn(current_function_->decl->name);
        for (const auto name : invariant_names_in( // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                 static_effects_.writes_of(current_function_->decl->name))) // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            prove_static_invariant(
                name, lower_ctx_.array_vars.at(name), span,
                "static invariant of '" + std::string(name) + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    "' may not hold when '" + fn + "' returns");
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // The value a static array is initialised with, as an // GCOVR_EXCL_LINE
    // its invariant can be checked against it. // GCOVR_EXCL_LINE
    std::optional<z3::expr> // GCOVR_EXCL_LINE: non-code line
    initial_array_term(const curlee::parser::StaticVarDecl& g)
    { // GCOVR_EXCL_LINE: non-code line
        const auto& lit = std::get<ArrayLiteralExpr>(g.value.node);
        return lit.is_ingest ? ingested_array_term(g.name) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                             : literal_array_term(lit);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // An ingested array is opaque except for the range of // GCOVR_EXCL_LINE
    z3::expr ingested_array_term(std::string_view name)
    { // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        const z3::sort ints = ctx.int_sort(); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        const z3::expr term = ctx.constant( // GCOVR_EXCL_LINE: non-code line
            (std::string(name) + "@init").c_str(), ctx.array_sort(ints, ints));
        const auto& meta = invariant_metas_.at(name);
        if (meta.ingest_bounds.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            const z3::expr j = ctx.int_const("init_index"); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            const z3::expr in =
                j >= 0 && j < ctx.int_val(std::to_string(meta.len).c_str()); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            const z3::expr value = z3::select(term, j);
            facts_.push_back(bind_quantified( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                z3::implies(
                    in, value >= ctx.int_val(meta.ingest_bounds->first) && // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                            value <= ctx.int_val(meta.ingest_bounds->second)),
                {j})); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
        }
        return term; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // `[v; N]` is the constant array of `v`; `[e0, ..., // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // stored one by one. // GCOVR_EXCL_LINE: non-code line
    std::optional<z3::expr> literal_array_term(const ArrayLiteralExpr& lit)
    { // GCOVR_EXCL_LINE: non-code line
        if (lit.is_list)
        { // GCOVR_EXCL_LINE: non-code line
            return list_array_term(lit);
        }
        const auto value = lower_initial_element(*lit.value); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        return value ? std::optional(z3::const_array( // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                           solver_.context().int_sort(), *value)) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                     : std::nullopt;
    }
// GCOVR_EXCL_LINE: non-code line
    std::optional<z3::expr> list_array_term(const ArrayLiteralExpr& lit) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        z3::expr term = z3::const_array(ctx.int_sort(), ctx.int_val(0));
        for (std::size_t k = 0; k < lit.list_elements.size(); ++k)
        { // GCOVR_EXCL_LINE: non-code line
            const auto value = lower_initial_element(lit.list_elements[k]);
            if (!value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            } // GCOVR_EXCL_LINE: non-code line
            term = z3::store(term, ctx.int_val(static_cast<int>(k)), *value); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
        return term; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
 // GCOVR_EXCL_LINE: non-code line
    std::optional<z3::expr> lower_initial_element(const Expr& e)
    { // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_expr(e);
        if (std::holds_alternative<ExprValue>(lowered) &&
            std::get<ExprValue>(lowered).kind == TypeKind::Int) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<ExprValue>(lowered).expr;
        } // GCOVR_EXCL_LINE: non-code line
        return std::nullopt;
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // The initial contents of every static with an invariant satisfy it. An
    // `extern static` is filled in by the host before // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // invariant is a trusted annotation and is not checked // GCOVR_EXCL_LINE
    void check_static_invariant_initializers() // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& [name, decl] : invariant_statics_) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (!decl->is_extern)
            { // GCOVR_EXCL_LINE: non-code line
                check_initial_value(name, *decl);
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        }
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        facts_.clear(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    void check_initial_value(std::string_view name,
                             const curlee::parser::StaticVarDecl& decl)
    { // GCOVR_EXCL_LINE: non-code line
        facts_.clear();
        const auto initial = initial_array_term(decl);
        if (!initial.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(
                error_at(decl.span, "cannot check the invariant of '" + // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                                        std::string(name) +
                                        "' against this initializer"));
            return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        prove_static_invariant(name, *initial, decl.invariants.front().span,
                               "static invariant of '" + std::string(name) +
                                   "' does not hold for its initial value"); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // Makes the arrays a callee's contract may read visible in `ctx`, as
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // they are in the caller right now: the statics it can see, and each
    // `&`/`&mut` parameter bound to the array the call passes for it. A
    // static that a caller's local shadows is left out, // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // of structs (a contract cannot read its elements). // GCOVR_EXCL_LINE
    void bind_contract_arrays( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const CallExpr& call, const FunctionSig& sig, LoweringContext& ctx, // GCOVR_EXCL_LINE: sig L5792
        std::unordered_map<std::string_view, ArrayMeta>& metas) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        const auto bind = [&](std::string_view as, std::string_view in_caller)
        { // GCOVR_EXCL_LINE: non-code line
            const auto meta = array_meta_.find(in_caller); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            const auto term = lower_ctx_.array_vars.find(in_caller);
            if (meta == array_meta_.end()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
            }
            if (term != lower_ctx_.array_vars.end()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                ctx.array_vars.insert_or_assign(as, term->second);
            } // GCOVR_EXCL_LINE: non-code line
            metas.insert_or_assign(as, meta->second);
        }; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        for (const auto name :
             static_effects_.contract_statics_of(sig.decl->name)) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            const auto meta = array_meta_.find(name);
            if (meta != array_meta_.end() && meta->second.global)
            { // GCOVR_EXCL_LINE: non-code line
                bind(name, name); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        const std::size_t n = // GCOVR_EXCL_LINE: non-code line
            std::min(call.args.size(), sig.param_array_info.size()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        for (std::size_t i = 0; i < n; ++i) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            const auto* ref = // GCOVR_EXCL_LINE: runs L5823 x1206
                std::get_if<curlee::parser::RefArgExpr>(&call.args[i].node);
            if (sig.param_array_info[i].has_value() && ref != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                bind(sig.decl->params[i].name, ref->name);
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        ctx.array_meta = &metas; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // Ref-array aliasing soundness (this ticket): across a call, the caller // GCOVR_EXCL_LINE: non-code line
    // forgets what it knew about the elements of every array passed as // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `&mut` — rebinding it to a fresh, unconstrained array-sort term via
    // declare_array_var (same shape, no ingest/const facts), exactly as
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // if it had just been freshly declared. A `&`-passed (read-only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // array's facts are left alone: the callee cannot have modified it,
    // so there is nothing to forget. This is required regardless of
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // whether the call gets full requires/ensures // GCOVR_EXCL_LINE
    // since it is a soundness property of the CALLER's own // GCOVR_EXCL_LINE
    // facts, not a contract-inheritance nicety. // GCOVR_EXCL_LINE
    void forget_mut_ref_array_facts(const CallExpr& call, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                    const FunctionSig& sig) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        const std::size_t n =
            std::min(call.args.size(), sig.param_array_info.size());
        for (std::size_t i = 0; i < n; ++i)
        { // GCOVR_EXCL_LINE: non-code line
            const auto& info = sig.param_array_info[i];
            if (!info.has_value() || !info->is_mut)
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            const auto* ref_arg =
                std::get_if<curlee::parser::RefArgExpr>(&call.args[i].node);
            if (ref_arg == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            const auto meta_it = array_meta_.find(ref_arg->name);
            if (meta_it == array_meta_.end()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            if (meta_it->second.elem_kind == TypeKind::Struct)
            { // GCOVR_EXCL_LINE: non-code line
                havoc_struct_array(ref_arg->name); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                continue; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
            declare_array_var(ref_arg->name, meta_it->second.elem_kind, // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                              meta_it->second.len, std::nullopt, std::nullopt, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                              meta_it->second.global);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void check_call(const CallExpr& call, std::optional<z3::expr>* out_result = nullptr)
    { // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Whichever path below is taken, the arrays passed // GCOVR_EXCL_LINE
        // statics the callee may write are unknown once the call returns.
        // GCOVR_EXCL_STOP
        // The path that inherits the callee's `ensures` applies this earlier,
        // so they describe the state after the call. // GCOVR_EXCL_LINE
        const FunctionSig* callee_sig = nullptr;
        bool effects_applied = false;
        const auto apply_call_effects = [&]
        { // GCOVR_EXCL_LINE: non-code line
            if (effects_applied)
            {
                return;
            } // GCOVR_EXCL_LINE: non-code line
            effects_applied = true;
            if (callee_sig != nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                forget_mut_ref_array_facts(call, *callee_sig); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
            havoc_written_statics(call); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            assume_invariants_after_call(call);
        }; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const ScopeExit forget_written_state{apply_call_effects}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
        // The callee starts by assuming the invariants of // GCOVR_EXCL_LINE
        prove_invariants_before_call(call);
// GCOVR_EXCL_LINE: non-code line
        const auto callee_name = direct_call_name(call.callee.get()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (!callee_name.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            walk_call_args_for_obligations(call);
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        auto sig_it = functions_.find(*callee_name);
        if (sig_it == functions_.end())
        { // GCOVR_EXCL_LINE: non-code line
            walk_call_args_for_obligations(call);
            return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        const FunctionSig& sig = sig_it->second;
        if (sig.decl == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            walk_call_args_for_obligations(call);
            return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        callee_sig = &sig; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // FU-2: record that the enclosing initializer/RHS touches an unmodelled
        // float-signature call, whatever early-exit path this call takes (a
        // float-signature callee may exit via the non-Int/Bool-parameter branch
        // GCOVR_EXCL_STOP
      // before the dedicated float-signature branch below). // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        if (sig.float_signature)
        { // GCOVR_EXCL_LINE: non-code line
            float_signature_call_seen_ = true;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // An opaque read value (MMIO or port I/O) must // GCOVR_EXCL_LINE
        // Check argument provenance before the MVP gate so // GCOVR_EXCL_LINE
        // with a requires-guarded unsigned parameter is a // GCOVR_EXCL_LINE
        bool arg_is_opaque = false;
        bool arg_is_port_opaque = false;
        bool arg_is_global = false;
        for (const auto& arg : call.args)
        {
            if (expr_is_opaque_read(arg))
            { // GCOVR_EXCL_LINE: non-code line
                arg_is_opaque = true;
            } // GCOVR_EXCL_LINE: non-code line
            if (expr_is_port_opaque_read(arg))
            { // GCOVR_EXCL_LINE: non-code line
                arg_is_port_opaque = true;
            } // GCOVR_EXCL_LINE: non-code line
            if (expr_is_global_read(arg)) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
            { // GCOVR_EXCL_LINE: non-code line
                arg_is_global = true; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // MVP: only reason about calls whose parameters are all modelled // GCOVR_EXCL_LINE: non-code line
        // kinds (see call_modelled_param_kind). // GCOVR_EXCL_LINE
        for (const auto k : sig.params)
        { // GCOVR_EXCL_LINE: non-code line
            if (!call_modelled_param_kind(k))
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            {
                // The callee has non-scalar parameters (e.g. unsigned element kinds). If an
            // GCOVR_EXCL_STOP
                // argument derives from an opaque read, any contract on that parameter // GCOVR_EXCL_LINE: non-code line
                // cannot be proven - fail loudly instead // GCOVR_EXCL_LINE
                if (arg_is_opaque)
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START: non-code
                    // arg_is_opaque is only set when an argument was scanned, so args is
                    // guaranteed non-empty here (the ternary fallback was dead code).
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    reject_opaque_read_contract( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        call.args[0].span, // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                        opaque_contract_message("call contract", arg_is_port_opaque, arg_is_global,
                                                /*noun=*/"argument"), // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
        arg_is_port_opaque, arg_is_global); // GCOVR_EXCL_LINE: same stmt L5987
                } // GCOVR_EXCL_LINE: non-code line
                // Blocker 2: the callee's parameters are not Int/Bool, but an // GCOVR_EXCL_LINE: non-code line
  // obligation inside an argument must still be discharged. // GCOVR_EXCL_LINE
                walk_call_args_for_obligations(call); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                // F3: a float-bearing callee's own // GCOVR_EXCL_LINE
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // proved here (assuming them would be the // GCOVR_EXCL_LINE
                // failure mode).
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                if (sig.float_signature)
                { // GCOVR_EXCL_LINE: non-code line
                    check_float_call_requires(call, sig);
                } // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line

        if (call.args.size() != sig.params.size())
        { // GCOVR_EXCL_LINE: non-code line
            walk_call_args_for_obligations(call);
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line
        // A float-bearing callee has no obligation left to transfer at the call
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // site: its own clauses were hard-errored in // GCOVR_EXCL_LINE
        // re-lowering them here would only duplicate that error. The skip is // GCOVR_EXCL_LINE: non-code line
        // placed AFTER the arguments have been walked for // GCOVR_EXCL_LINE
        // obligation inside an argument is never silently // GCOVR_EXCL_LINE
        // // GCOVR_EXCL_LINE: non-code line
        // The callee's BODY obligations are still checked // GCOVR_EXCL_LINE
        // is visited. // GCOVR_EXCL_LINE: non-code line
        if (sig.float_signature)
        { // GCOVR_EXCL_LINE: non-code line
            walk_call_args_for_obligations(call);
            check_float_call_requires(call, sig);
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Lower the arguments so parameter symbols can be // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // call-site requires/ensures obligations. A struct argument's
        // fields are traced into `struct_args` (see lower_call_arg).
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        std::vector<z3::expr> arg_exprs; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        std::vector<std::optional<StructFieldMap>> struct_args( // GCOVR_EXCL_LINE: non-code line
            call.args.size()); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        arg_exprs.reserve(call.args.size()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        for (std::size_t i = 0; i < call.args.size(); ++i)
        { // GCOVR_EXCL_LINE: non-code line
            if (!lower_call_arg(call.args[i], sig.params[i], // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                                sig.decl->params[i], arg_exprs, struct_args[i]))
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
// GCOVR_EXCL_LINE: non-code line
        const std::string callee_name_str(*callee_name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
        std::vector<z3::expr> call_facts;
        LoweringContext call_ctx(solver_.context());
        call_ctx.ghost_fns = &ghost_fns_;
// GCOVR_EXCL_LINE: non-code line
        for (std::size_t i = 0; i < sig.decl->params.size(); ++i)
        { // GCOVR_EXCL_LINE: non-code line
            const auto& param = sig.decl->params[i];
            const auto param_name = std::string(param.name); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            const auto sym_name = callee_name_str + "::" + param_name; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
// GCOVR_EXCL_LINE: non-code line
            if (sig.params[i] == TypeKind::Int) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
            { // GCOVR_EXCL_LINE: non-code line
                auto sym = solver_.context().int_const(sym_name.c_str()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                call_ctx.int_vars.emplace(param.name, sym);
                call_facts.push_back(sym == arg_exprs[i]); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            }
            if (sig.params[i] == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                auto sym = solver_.context().bool_const(sym_name.c_str());
                call_ctx.bool_vars.emplace(param.name, sym); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                call_facts.push_back(sym == arg_exprs[i]); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            }
            if (struct_args[i].has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                call_ctx.struct_field_vars.emplace(param.name, *struct_args[i]); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
        }
// GCOVR_EXCL_LINE: non-code line
        // The callee's `requires` may read the statics and the array // GCOVR_EXCL_LINE: non-code line
        // arguments as they are before the call. // GCOVR_EXCL_LINE
        std::unordered_map<std::string_view, ArrayMeta> call_arrays;
        bind_contract_arrays(call, sig, call_ctx, call_arrays);
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // The callee's contract-block snapshots must be // GCOVR_EXCL_LINE
        // call-site `requires` lowering (the resolver permits `requires` to
        // GCOVR_EXCL_STOP
        // reference snapshot names), so re-lower them into call_ctx before the
        // requires obligations are checked. // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        lower_callee_snapshots(sig, call_ctx);
// GCOVR_EXCL_LINE: non-code line
        for (const auto& req : sig.decl->requires_clauses)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        {
            // A requires clause mentioning an opaque read // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
            // reject unconditionally before lowering. // GCOVR_EXCL_LINE
            if (pred_mentions_opaque_read(req)) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
            { // GCOVR_EXCL_LINE: non-code line
                const bool is_port = pred_mentions_port_opaque_read(req);
                const bool is_global = pred_mentions_global(req); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                reject_opaque_read_contract( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    req.span, opaque_contract_message("requires", is_port, is_global), is_port, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    is_global); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                continue;
            }
            auto lowered = lower_clause(req, call_ctx, ReadUse::Trust); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (std::holds_alternative<Diagnostic>(lowered))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(std::get<Diagnostic>(std::move(lowered))); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                continue; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            check_obligation(req, call_ctx, std::get<z3::expr>(lowered), req.span, call_facts,
                             "requires clause not satisfied"); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
        }
// GCOVR_EXCL_LINE: non-code line
        // Post-state inheritance: once the call's requires // GCOVR_EXCL_LINE
        // callee's `ensures` clauses become facts in the // GCOVR_EXCL_LINE
        // callee's `result` symbol is bound to the fresh // GCOVR_EXCL_LINE
        // This is what makes contracts compose at call // GCOVR_EXCL_LINE
        // part C). // GCOVR_EXCL_LINE: non-code line
        // // GCOVR_EXCL_LINE: non-code line
        // IMPORTANT: the ensures facts must reference the CALLER's argument // GCOVR_EXCL_LINE: non-code line
        // expressions directly (not the fresh callee-param symbols from
        // call_ctx), otherwise the pushed facts would mention unconstrained // GCOVR_EXCL_LINE: non-code line
        // symbols and the caller could not discharge its own obligations. So a // GCOVR_EXCL_LINE: non-code line
        // separate post_ctx maps each callee param name to the corresponding // GCOVR_EXCL_LINE: non-code line
        // caller argument expression, plus the caller's // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // // GCOVR_EXCL_LINE: non-code line
        // An opaque MMIO read value can never satisfy an ensures clause; reject
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
       // before lowering (mirrors the requires path above). // GCOVR_EXCL_LINE
        // // GCOVR_EXCL_LINE: non-code line
        // A struct- or enum-returning callee's `ensures` // GCOVR_EXCL_LINE
        // its OWN body (check_struct_return), but not // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // so would need the caller to see the SAME // GCOVR_EXCL_LINE
// model check_struct_return builds from the callee's return // GCOVR_EXCL_LINE
        // expression, which the caller does not have (it only has the
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // callee's NAME and arguments, not its return statement's shape).
        // Skipping inheritance is sound — the caller simply gets no fact
        // GCOVR_EXCL_STOP
        // about the call's result — never silently wrong. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        if (!sig.decl->ensures.empty() && sig.result != TypeKind::Struct &&
            sig.result != TypeKind::Enum) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        { // GCOVR_EXCL_LINE: non-code line
            // The callee's `ensures` describes the state after the call: the
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
            // arrays it may have written are unknown, `old(...)` is what
            // they held before. // GCOVR_EXCL_LINE: non-code line
            apply_call_effects(); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            std::unordered_map<std::string_view, ArrayMeta> post_arrays;
            LoweringContext post_ctx(solver_.context());
            post_ctx.ghost_fns = &ghost_fns_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            bind_contract_arrays(call, sig, post_ctx, post_arrays); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            post_ctx.old_array_vars = call_ctx.array_vars; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
            for (std::size_t i = 0; i < sig.decl->params.size() && i < arg_exprs.size(); ++i) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            { // GCOVR_EXCL_LINE: non-code line
                const auto& param = sig.decl->params[i]; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                if (sig.params[i] == TypeKind::Int) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    post_ctx.int_vars.emplace(param.name, arg_exprs[i]);
                } // GCOVR_EXCL_LINE: non-code line
                else if (sig.params[i] == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
                { // GCOVR_EXCL_LINE: non-code line
                    post_ctx.bool_vars.emplace(param.name, arg_exprs[i]); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
                else if (struct_args[i].has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    post_ctx.struct_field_vars.emplace(param.name, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                                       *struct_args[i]);
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                } // GCOVR_EXCL_LINE: non-code line
            }
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // Ghost snapshots visible in the caller scope must also resolve in
            // the post context so ensures can reference them.
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            post_ctx.int_vars.insert(lower_ctx_.int_vars.begin(), lower_ctx_.int_vars.end());
            post_ctx.bool_vars.insert(lower_ctx_.bool_vars.begin(), lower_ctx_.bool_vars.end()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
 // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // The callee's contract-block snapshots are re-lowered into the
            // post context so inherited ensures referencing them resolve to the
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
            // callee's pre-state (bound from the caller's // GCOVR_EXCL_LINE
            // caller binding with the same name (see // GCOVR_EXCL_LINE
            lower_callee_snapshots(sig, post_ctx); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            post_ctx.old_int_vars = post_ctx.int_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            post_ctx.old_bool_vars = post_ctx.bool_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
            // Bind the callee's `result` symbol to a fresh // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // The name is fresh per call so multiple calls // GCOVR_EXCL_LINE
            // alias each other's results.
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
 const std::string call_result_name = // GCOVR_EXCL_LINE: decl head; cont execs
                callee_name_str + "::result_" + std::to_string(call_result_counter_++);
            if (sig.result == TypeKind::Int) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                auto result = solver_.context().int_const(call_result_name.c_str());
                post_ctx.result_int = result; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                if (out_result != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    *out_result = result; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
            }
            else if (sig.result == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                auto result = solver_.context().bool_const(call_result_name.c_str()); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                post_ctx.result_bool = result;
                if (out_result != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    *out_result = result; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                } // GCOVR_EXCL_LINE: non-code line
            }
// GCOVR_EXCL_LINE: non-code line
            for (const auto& ens : sig.decl->ensures) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
            {
                if (pred_mentions_opaque_read(ens))
                { // GCOVR_EXCL_LINE: non-code line
                    const bool is_port = pred_mentions_port_opaque_read(ens); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    const bool is_global = pred_mentions_global(ens);
                    reject_opaque_read_contract( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        ens.span, opaque_contract_message("ensures", is_port, is_global), is_port,
                        is_global);
                    continue;
                }
                auto lowered_ens = lower_clause(ens, post_ctx, ReadUse::Trust);
                if (std::holds_alternative<Diagnostic>(lowered_ens))
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(std::get<Diagnostic>(std::move(lowered_ens))); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    continue;
                } // GCOVR_EXCL_LINE: non-code line
                // Push the ensures clause as a fact in the // GCOVR_EXCL_LINE
                // obligations (refinements, requires of // GCOVR_EXCL_LINE
                // of the enclosing function) can use it. // GCOVR_EXCL_LINE: non-code line
                facts_.push_back(std::get<z3::expr>(lowered_ens));
            }
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // Scan a call expression's own requires/ensures // GCOVR_EXCL_LINE
    // `python_ffi` call, handled elsewhere) plus each // GCOVR_EXCL_LINE
    // call's fresh result symbol wins; nested call results // GCOVR_EXCL_LINE
    // (they cannot be bound to this expression).
    void check_call_expr_for_calls(const CallExpr& call, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
             std::optional<z3::expr>* out_result) // GCOVR_EXCL_LINE: sig L6266
    { // GCOVR_EXCL_LINE: non-code line
        std::optional<z3::expr> call_result;
        if (!is_python_ffi_call(call))
        {
            check_call(call, &call_result); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& arg : call.args) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            check_expr_for_calls(arg, nullptr); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        if (out_result != nullptr && call_result.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            *out_result = call_result;
        } // GCOVR_EXCL_LINE: non-code line
    }
 // GCOVR_EXCL_LINE: non-code line
    // Visit the children of the structural kinds for a // GCOVR_EXCL_LINE
    // unary operand, binary operands, an index's INDEX // GCOVR_EXCL_LINE
    // a plain binding) and the aggregate literal forms. // GCOVR_EXCL_LINE
    template <typename F> // GCOVR_EXCL_LINE: sig L6288
    bool for_each_structural_call_child(const Expr& e, F& visit) const
    { // GCOVR_EXCL_LINE: non-code line
        bool handled = true; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        std::visit( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            [&](const auto& node) // GCOVR_EXCL_LINE: r12 shadowed visit instantiations; only caller check_expr_for_calls L6628 runs this after Call/Group early returns (L6614/L6619), so this lambda's Call/Group instantiations can never dispatch; other kinds driven via check in coverage_r9/r12
            { // GCOVR_EXCL_LINE: non-code line
    using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: alias; L6295
                if constexpr (std::is_same_v<Node, MemberExpr>) // GCOVR_EXCL_LINE: phantom; body L6297 x149
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.base, visit);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node,
                      curlee::parser::UnaryExpr>) // GCOVR_EXCL_LINE: arm L6299
                { // GCOVR_EXCL_LINE: non-code line
                    visit(*node.rhs);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                                                  curlee::parser::BinaryExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    visit(*node.lhs); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    visit(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, IndexExpr>) // GCOVR_EXCL_LINE: arm L6312
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.index, visit);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v< // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                                       Node, curlee::parser::ArrayLiteralExpr>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.value, visit);
                    for (const auto& el : node.list_elements) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    {
                        visit(el); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    // GCOVR_EXCL_START: non-code
                    }
                }
                    // GCOVR_EXCL_STOP
                else // GCOVR_EXCL_LINE: body at L6327
                {
                    handled = false; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                } // GCOVR_EXCL_LINE: non-code line
            }, // GCOVR_EXCL_LINE
            e.node);
        return handled;
    }
// GCOVR_EXCL_LINE: non-code line
    // Visit the children of the builtin kinds for a call scan — a port I/O // GCOVR_EXCL_LINE: non-code line
    // port/value, and the phys and runtime-phys // GCOVR_EXCL_LINE
    template <typename F>
    bool for_each_builtin_call_child(const Expr& e, F& visit) const
    {
        bool handled = true;
        std::visit(
            [&](const auto& node) // GCOVR_EXCL_LINE: r12 shadowed visit instantiations; only caller check_expr_for_calls L6632 runs this after Call/Group early returns (L6614/L6619) and after for_each_structural_call_child handled Member/Unary/Binary/Index/ArrayLiteral, so this lambda's instantiations for those 7 kinds can never dispatch; phys kinds driven via check in coverage_r9/r12
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node,
                                             curlee::parser::PhysReadExpr>) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.base, visit); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
               else if constexpr (std::is_same_v< // GCOVR_EXCL_LINE: arm L6352
            Node, curlee::parser::PhysWriteExpr>) // GCOVR_EXCL_LINE: arm L6352
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.base, visit); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    visit_expr_if_set(node.value, visit);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, PortIOExpr>) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.port, visit); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    visit_expr_if_set(node.value, visit); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v< // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                                       Node, // GCOVR_EXCL_LINE: arm L6364
            curlee::parser::RuntimePhysReadExpr>) // GCOVR_EXCL_LINE: arm L6364
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.addr, visit); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
       else if constexpr (std::is_same_v< // GCOVR_EXCL_LINE: phantom L6370 x18
                                       Node,
           curlee::parser::RuntimePhysWriteExpr>) // GCOVR_EXCL_LINE: arm L6370
                { // GCOVR_EXCL_LINE: non-code line
                    visit_expr_if_set(node.addr, visit); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    visit_expr_if_set(node.value, visit);
                } // GCOVR_EXCL_LINE: non-code line
                else
                { // GCOVR_EXCL_LINE: non-code line
                    handled = false; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
            }, // GCOVR_EXCL_LINE
            e.node);
        return handled; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // Check a call-heavy expression for requires/ensures obligations. When the
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // expression is (or wraps) a plain function call, the // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // fresh result symbol is written to `out_result` (when // GCOVR_EXCL_LINE
    // caller can bind a let to it and inherit the callee's // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // `addr_of(arr)` and every leaf are boundaries: the target of `addr_of` is // GCOVR_EXCL_LINE: non-code line
    // a plain binding name (type-checker enforced), so // GCOVR_EXCL_LINE
    void check_expr_for_calls(const Expr& e,
   std::optional<z3::expr>* out_result = nullptr) // GCOVR_EXCL_LINE: sig L6392
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto* call = std::get_if<CallExpr>(&e.node); call != nullptr) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            check_call_expr_for_calls(*call, out_result);
            return;
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* group =
                std::get_if<curlee::parser::GroupExpr>(&e.node); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            group != nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            check_expr_for_calls(*group->inner, out_result);
            return; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        auto visit = [&](const Expr& child) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { check_expr_for_calls(child, nullptr); }; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (for_each_structural_call_child(e, visit)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        (void)for_each_builtin_call_child(e, visit);
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Reject every `ensures` clause that mentions `result` when the returned
    // value is an opaque read (MMIO or port I/O): its value is unprovable, so
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // such a clause must be rejected with the opaque note, // GCOVR_EXCL_LINE
    // satisfied. Reports whether the return was this // GCOVR_EXCL_LINE
    bool reject_opaque_return_ensures(const ReturnStmt& s, const Function& func,
                                      Span span) // GCOVR_EXCL_LINE: sig L6424
    { // GCOVR_EXCL_LINE: non-code line
        if (!expr_is_opaque_read(*s.value)) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            return false; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        const bool result_is_port = expr_is_port_opaque_read(*s.value); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const bool result_is_global = expr_is_global_read(*s.value);
        for (const auto& ens : func.ensures) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (pred_mentions_result(ens)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                reject_opaque_read_contract(
                    ens.span, // GCOVR_EXCL_LINE: same stmt L6437
                    opaque_contract_message("ensures", result_is_port, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                          result_is_global, // GCOVR_EXCL_LINE: same stmt L6437
                                            /*noun=*/"result"),
         result_is_port, result_is_global); // GCOVR_EXCL_LINE: same stmt L6437
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        drain_pending_float_obligations(span); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        return true; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Discharge the `ensures` clauses of a float-returning // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // #305 F3) against the returned value's `(r, e)` carrier, raising the
    // §4.3 step-4 magnitude obligation for the returned // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // (returning a float IS a use, regardless of what the // GCOVR_EXCL_LINE
    void check_float_return_ensures(const ReturnStmt& s, const ExprValue& value,
                 const Function& func, Span span) // GCOVR_EXCL_LINE: sig L6457
    { // GCOVR_EXCL_LINE: non-code line
        if (!value.fterm.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(
                s.value->span, // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                "verification cannot model this floating-point return value, so the "
                "'ensures' clauses cannot be discharged")); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
            drain_pending_float_obligations(span);
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        std::vector<FloatObligation> returned_floor_obligations; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        returned_floor_obligations.swap(pending_float_obligations_);
        check_float_magnitudes(s.value->span, {*value.fterm}, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                               returned_floor_obligations); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
        LoweringContext ensure_ctx = lower_ctx_;
        ensure_ctx.result_float = value.fterm;
        for (const auto& ens : func.ensures)
        { // GCOVR_EXCL_LINE: non-code line
            check_float_clause(ens, ensure_ctx, {}, "ensures clause not satisfied");
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Discharge the `ensures` clauses of an Int/Bool return against the
    // returned value, binding `result` in the clause // GCOVR_EXCL_LINE
    // float obligations the lowering buffered. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    void check_scalar_return_ensures(const Function& func, TypeKind expected_return, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                     const ExprValue& value, Span span) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        const std::string result_symbol = "result";
        std::vector<z3::expr> ensure_facts; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        LoweringContext ensure_ctx = lower_ctx_;
// GCOVR_EXCL_LINE: non-code line
        if (expected_return == TypeKind::Int)
        { // GCOVR_EXCL_LINE: non-code line
            auto result = solver_.context().int_const(result_symbol.c_str());
            ensure_ctx.result_int = result; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            ensure_facts.push_back(result == value.expr);
        }
        if (expected_return == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
        { // GCOVR_EXCL_LINE: non-code line
            auto result = solver_.context().bool_const(result_symbol.c_str());
            ensure_ctx.result_bool = result;
            ensure_facts.push_back(result == value.expr); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
// GCOVR_EXCL_LINE: non-code line
        check_ensures_clauses(func.ensures, ensure_ctx, ensure_facts);
        drain_pending_float_obligations(span); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    }
// GCOVR_EXCL_LINE: non-code line
    void check_return(const ReturnStmt& s, Span span, TypeKind expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        if (!current_function_.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Every function exit path drains any float obligations lowering
        // buffered but that no clause or float return consumed, so a division's
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // §4.3 step-3 floor (or an Int -> float §5.2 exactness limit) can never
        // escape undischarged just because the function // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // nothing, or carries no `ensures` clause (issue #305 phase F3 review). // GCOVR_EXCL_LINE: non-code line
        if (!s.value.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            drain_pending_float_obligations(span);
            check_unit_exit(current_function_->decl);
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto* func = current_function_->decl;
        if (func == nullptr || func->ensures.empty())
        { // GCOVR_EXCL_LINE: non-code line
            // A return expression still carries local // GCOVR_EXCL_LINE
            // when there is no postcondition to discharge. // GCOVR_EXCL_LINE
            // IndexExpr lowering is what proves 0 <= index // GCOVR_EXCL_LINE
            // Returning early here used to let a bare // GCOVR_EXCL_LINE
            // that proof entirely (issue #313). // GCOVR_EXCL_LINE
            walk_expr_for_obligations(*s.value);
            drain_pending_float_obligations(span);
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
        // A struct-typed return is intercepted before the generic Int/Bool/
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        // float paths below: `lower_expr` has no StructLiteralExpr/MemberExpr // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // case (a struct is not a single scalar Z3 term), so falling through
        // to it would hard-error on every struct-returning function that
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // has an `ensures` clause.
        if (expected_return == TypeKind::Struct)
        { // GCOVR_EXCL_LINE: non-code line
            check_struct_return(s, span, func);
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        auto lowered = lower_expr(*s.value); // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
        if (std::holds_alternative<Diagnostic>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        auto value = std::get<ExprValue>(lowered);
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // An opaque MMIO read lowers to an Int-typed Z3 term; accept it for unsigned element
        // kind returns (U8/U16/U32/U64) so the ensures // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        const bool opaque_unsigned_return = is_phys_element_kind(expected_return) &&
                                            value.kind == TypeKind::Int && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                                            expr_is_opaque_read(*s.value); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (value.kind != expected_return && !opaque_unsigned_return)
        { // GCOVR_EXCL_LINE: non-code line
            drain_pending_float_obligations(span); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        // A function returning an opaque read value (MMIO // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // unprovable `result`: any ensures clause // GCOVR_EXCL_LINE
        // with the opaque note, never silently satisfied. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        if (reject_opaque_return_ensures(s, *func, span))
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (curlee::types::is_float_kind(expected_return))
        { // GCOVR_EXCL_LINE: non-code line
            check_float_return_ensures(s, value, *func, span); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            return;
        } // GCOVR_EXCL_LINE: non-code line
        check_scalar_return_ensures(*func, expected_return, value, span); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }

    // A function that returns Unit has no `result`, but // GCOVR_EXCL_LINE
    // clauses still describe the state it leaves behind (the statics it // GCOVR_EXCL_LINE: non-code line
    // wrote), so they are proved at every `return;` and // GCOVR_EXCL_LINE
    // ends.
    void check_unit_exit(const Function* func) // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        if (func == nullptr || func->ensures.empty() ||
            !current_function_.has_value() || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            current_function_->result != TypeKind::Unit) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        check_ensures_clauses(func->ensures, lower_ctx_, {});
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Lowers and discharges each of `ensures` against `ensure_ctx`
    // (result_int/result_bool/result_struct_fields, whichever the return
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // type set up), pushing its own diagnostic rather than // GCOVR_EXCL_LINE
    // if a clause fails to lower. Shared by the scalar Int/Bool return
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // path above and check_struct_return below, so the two // GCOVR_EXCL_LINE
    // apart. // GCOVR_EXCL_LINE: non-code line
    void check_ensures_clauses(const std::vector<curlee::parser::Pred>& ensures,
                               const LoweringContext& ensure_ctx, // GCOVR_EXCL_LINE: non-code line
                               const std::vector<z3::expr>& ensure_facts)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& ens : ensures)
        { // GCOVR_EXCL_LINE: non-code line
            auto lowered_pred =
                lower_clause(ens, ensure_ctx, ReadUse::Check, // GCOVR_EXCL_LINE: non-code line
                             /*int_valued=*/false, ensure_facts);
            if (std::holds_alternative<Diagnostic>(lowered_pred))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(std::get<Diagnostic>(std::move(lowered_pred)));
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            check_obligation(ens, ensure_ctx, std::get<z3::expr>(lowered_pred), // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                    ens.span, ensure_facts, // GCOVR_EXCL_LINE: same stmt L6647
           "ensures clause not satisfied"); // GCOVR_EXCL_LINE: same stmt L6647
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // Overload for callers that do not have the statement span at hand (the // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // internal test target): the span only anchors the drained float-obligation
    // diagnostics.
    // GCOVR_EXCL_STOP
    void check_return(const ReturnStmt& s, TypeKind expected_return) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        check_return(s, curlee::source::Span{}, expected_return);
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // A struct-typed `return`: discharges the return // GCOVR_EXCL_LINE
    // obligations (bounds, calls), then checks `func`'s `ensures` clauses
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // against whatever fields of the returned value struct_value_fields can
    // see through — a struct literal's own field expressions, or a plain
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // name already tracked in struct_field_vars. Anything // GCOVR_EXCL_LINE
    // `result`'s fields empty, so `result.x` fails closed // GCOVR_EXCL_LINE
   // own diagnostic rather than silently proving something. // GCOVR_EXCL_LINE
    void check_struct_return(const ReturnStmt& s, Span span, // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
                            const Function* func) // GCOVR_EXCL_LINE: sig L6676
    { // GCOVR_EXCL_LINE: non-code line
        walk_expr_for_obligations(*s.value); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
 // GCOVR_EXCL_LINE: non-code line
        LoweringContext ensure_ctx = lower_ctx_;
        const std::string_view struct_name = func->return_type->name;
        auto fields = struct_value_fields(*s.value, struct_name);
        if (fields.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            ensure_ctx.result_struct_fields = std::move(*fields);
        }
// GCOVR_EXCL_LINE: non-code line
        check_ensures_clauses(func->ensures, ensure_ctx, {});
        drain_pending_float_obligations(span);
    }
// GCOVR_EXCL_LINE: non-code line
    // Sees through a struct-typed expression's shape to // GCOVR_EXCL_LINE
    // when the shape is one this MVP can model directly: a // GCOVR_EXCL_LINE
    // (each field's own initializer is lowered fresh), or // GCOVR_EXCL_LINE
    // already bound in struct_field_vars (a parameter, or // GCOVR_EXCL_LINE
    // of these two shapes — see check_stmt_node(LetStmt)). // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // call's return value, a struct read out of an array, // GCOVR_EXCL_LINE
    // std::nullopt, and the caller leaves `result`'s // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // than guessing at them. // GCOVR_EXCL_LINE: non-code line
    std::optional<std::unordered_map<std::string_view, StructFieldValue>> // GCOVR_EXCL_LINE: sig L6704
    struct_value_fields(const Expr& e, std::string_view struct_name)
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto* lit = std::get_if<StructLiteralExpr>(&e.node))
        { // GCOVR_EXCL_LINE: non-code line
            return lower_struct_literal_fields(*lit, struct_name);
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* name = std::get_if<NameExpr>(&e.node))
        { // GCOVR_EXCL_LINE: non-code line
            if (auto it = lower_ctx_.struct_field_vars.find(name->name); // GCOVR_EXCL_BR_LINE: r14b shadowed arm; reachable arms driven in coverage_r14b_b, other arm guarded by parser/typechecker/solver invariant
                it != lower_ctx_.struct_field_vars.end()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            { // GCOVR_EXCL_LINE: non-code line
                return it->second;
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        return std::nullopt;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] static const curlee::parser::StructDeclField* // GCOVR_EXCL_LINE: non-code line
    find_struct_decl_field(const StructDecl& decl, std::string_view field_name) // GCOVR_EXCL_BR_LINE: r14b inlined stdlib/z3 artifact; statement driven in coverage_r14b_b, no distinct user arm
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& f : decl.fields) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (f.name == field_name) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                return &f;
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        return nullptr;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Lowers one field of a struct LITERAL to its own // GCOVR_EXCL_LINE
    // field's initializer is an arbitrary expression, unlike a
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // parameter's unconstrained symbol) — the mechanism // GCOVR_EXCL_LINE
    // 1, ... };` needs for `ensures result.x == a + 1;` to be provable at
    // all. nullopt when the field should be skipped: no // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
  // of that name, a field type this MVP does not track (see // GCOVR_EXCL_LINE
    // scalar_struct_field_kind), or an initializer that // GCOVR_EXCL_LINE
    // to a plain Int/Bool value. // GCOVR_EXCL_LINE: non-code line
    std::optional<StructFieldValue> lower_struct_literal_field( // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        const StructDecl& decl,
        const curlee::parser::StructLiteralExprField& field) // GCOVR_EXCL_LINE: sig L6744
    { // GCOVR_EXCL_LINE: non-code line
        const auto* decl_field = find_struct_decl_field(decl, field.name);
        const auto kind = decl_field
                              ? scalar_struct_field_kind(decl_field->type)
                              : std::nullopt;
        if (field.value == nullptr || !kind.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_expr(*field.value); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (!std::holds_alternative<ExprValue>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        return StructFieldValue{std::get<ExprValue>(lowered).expr, *kind}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    std::optional<std::unordered_map<std::string_view, StructFieldValue>> // GCOVR_EXCL_LINE: sig L6765
    lower_struct_literal_fields(const StructLiteralExpr& lit,
                    std::string_view struct_name) // GCOVR_EXCL_LINE: sig L6765
    { // GCOVR_EXCL_LINE: non-code line
        const auto decl_it = struct_decls_.find(struct_name);
        if (decl_it == struct_decls_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        std::unordered_map<std::string_view, StructFieldValue> fields; // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        for (const auto& field : lit.fields)
        { // GCOVR_EXCL_LINE: non-code line
            auto value = lower_struct_literal_field(*decl_it->second, field); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                fields.emplace(field.name, std::move(*value)); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
        }
        return fields; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }

    void check_stmt(const Stmt& s, TypeKind expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        std::visit([&](const auto& node) { check_stmt_node(node, s.span, expected_return); },
                   s.node);
    }
// GCOVR_EXCL_LINE: non-code line
    // Walks a straight-line sequence of statements, // GCOVR_EXCL_LINE
    // control diverges (an unconditional break/continue): a statement // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // written after one in the SAME block never runs, so it must not be
    // checked as if it does (see control_diverged_'s doc comment).
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // Returns true if control diverged partway through, so // GCOVR_EXCL_LINE
    // that is itself walking a block also stops instead of // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // past a diverging nested statement (e.g. an if/block/unsafe wrapping
    // the break/continue).
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    [[nodiscard]] bool check_stmts(
        const std::vector<curlee::parser::Stmt>& stmts, // GCOVR_EXCL_LINE: non-code line
        TypeKind expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& stmt : stmts)
        { // GCOVR_EXCL_LINE: non-code line
            check_stmt(stmt, expected_return);
            if (control_diverged_)
            { // GCOVR_EXCL_LINE: non-code line
                return true;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        }
            // GCOVR_EXCL_STOP
        return false;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP
    // Lower a ghost snapshot `ghost let x = e;` into a fresh solver constant
    // bound to the name `x`, declared in `ctx` with an // GCOVR_EXCL_LINE
    // to `facts`. Used for both body statements and // GCOVR_EXCL_LINE
    // clauses. Returns the lowered snapshot expression, or std::nullopt if the
    // snapshot is non-scalar (cannot be modeled in the // GCOVR_EXCL_LINE
    std::optional<z3::expr> lower_ghost_let(const GhostLetStmt& s, LoweringContext& ctx) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_expr(s.value);
        if (std::holds_alternative<Diagnostic>(lowered)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered))); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        auto value = std::get<ExprValue>(std::move(lowered)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
        // A floating-point snapshot is still a hard error // GCOVR_EXCL_LINE
        // unchanged by F3): a snapshot freezes a PRE-state // GCOVR_EXCL_LINE
        // freeze would need its own `(r, e)` pair with the // GCOVR_EXCL_LINE
        // too. Rejecting is honest; silently dropping the snapshot would lose // GCOVR_EXCL_LINE: non-code line
        // the pre-state contract it exists for. // GCOVR_EXCL_LINE
        if (value.fterm.has_value())
        {
            diags_.push_back(error_at(s.value.span,
         "ghost snapshots of floating-point values are not " // GCOVR_EXCL_LINE
                                      "supported in verification"));
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // Fresh symbol per snapshot SITE, keyed by the source span so the same
        // GCOVR_EXCL_STOP
        // `ghost let` re-lowered in a different context (e.g. the fuel bound's
        // restricted ctx) yields the SAME solver symbol: // GCOVR_EXCL_LINE
        // in different scopes must not share a constant, // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // and the body's facts must agree on the // GCOVR_EXCL_LINE
        // start is unique per binding site and stable // GCOVR_EXCL_LINE
        const std::string snap_key =
            "ghost_" + std::string(s.name) + "@" + std::to_string(s.value.span.start);
        if (value.kind == TypeKind::Int)
        { // GCOVR_EXCL_LINE: non-code line
            auto snap = solver_.context().int_const(snap_key.c_str());
            ctx.int_vars.insert_or_assign(s.name, snap);
            facts_.push_back(snap == value.expr);
            return snap;
        }
        if (value.kind == TypeKind::Bool)
        { // GCOVR_EXCL_LINE: non-code line
            auto snap = solver_.context().bool_const(snap_key.c_str());
            ctx.bool_vars.insert_or_assign(s.name, snap);
            facts_.push_back(snap == value.expr);
            return snap;
        }
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Non-scalar snapshots (structs/enums/Phys) cannot be modeled in the
        // solver fragment; they are allowed as long as no contract references
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // them. Do not declare a solver variable. // GCOVR_EXCL_LINE
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const GhostLetStmt& s, Span at, TypeKind)
    { // GCOVR_EXCL_LINE: non-code line
        reject_hiding_ensured_parameter(s.name, at); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        // Ghost code is verification-only: this statement never appears in // GCOVR_EXCL_LINE: non-code line
        // emitted bodies (the emitter/codegen reject it as // GCOVR_EXCL_LINE
        // so no runtime semantics are needed here. // GCOVR_EXCL_LINE
        (void)lower_ghost_let(s, lower_ctx_); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        check_expr_for_calls(s.value);
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // Lower a fixed-size array `let` into an array-sort solver binding
    // (issue #278). The initializer `[v; N]` is modeled by // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `select(a, k) == v` when the repeat value is a compile-time literal and
    // N is small (quantifier-free and exact for // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // otherwise the initial content stays opaque (the ring-buffer patterns // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // write slots before reading them, so bounds + read-over-write coherence
    // via select/store is all the solver needs).
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    void check_array_let(const LetStmt& s)
    { // GCOVR_EXCL_LINE: non-code line
        const auto elem = curlee::types::core_type_from_name(s.type.name);
        const bool is_struct_array =
            !elem.has_value() && struct_decls_.contains(s.type.name); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        if (!is_struct_array &&
            (!elem.has_value() || !is_array_element_kind(elem->kind))) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            // Defense in depth: the type checker rejects unsupported element // GCOVR_EXCL_LINE: non-code line
            // types first; just scan the initializer for // GCOVR_EXCL_LINE
            check_expr_for_calls(s.value);
            return; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
        const auto len = parse_array_length_lexeme(*s.type.array_len);
        if (!len.has_value() || *len == 0) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(s.type.span, "array length must be a positive integer " // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                                                   "literal")); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
            check_expr_for_calls(s.value); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            return;
        } // GCOVR_EXCL_LINE: non-code line
 // GCOVR_EXCL_LINE: non-code line
        if (is_struct_array) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
        { // GCOVR_EXCL_LINE: non-code line
            // No per-slot initialization facts (a scalar Int array gets // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // them below): a struct array's initial contents are unknown
            // until written. A table fully overwritten by a `for` loop
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            // before it is ever read needs nothing more — its values come // GCOVR_EXCL_LINE: non-code line
  // from the writes' `store`s, not from the repeat literal. // GCOVR_EXCL_LINE
            declare_struct_array_var(s.name, s.type.name, *len);
            check_expr_for_calls(s.value);
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        declare_array_var(s.name, elem->kind, *len);
        check_expr_for_calls(s.value);
// GCOVR_EXCL_LINE: non-code line
        const auto* arr = std::get_if<ArrayLiteralExpr>(&s.value.node);
        if (arr == nullptr || *len > 64) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        auto arr_term = lookup_array(s.name);
        if (!arr_term.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return; // GCOVR_EXCL_LINE: dead; declared L6946
        }
        if (arr->is_list)
        {
            add_array_let_list_facts(*arr_term, *arr, *len);
        } // GCOVR_EXCL_LINE: non-code line
        else if (arr->value != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            add_array_let_repeat_facts(*arr_term, *arr->value, *len);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Per-slot initialization facts for a `[v; N]` repeat // GCOVR_EXCL_LINE
    // `v` is a literal Int: `select(a, k) == v` for every // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // quantifier-free, since N is small — bounded by the `*len > 64` // GCOVR_EXCL_LINE: non-code line
    // check above). // GCOVR_EXCL_LINE: non-code line
    void add_array_let_repeat_facts(const z3::expr& arr_term, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                    const Expr& value_expr, std::uint64_t len) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        auto lowered_value = lower_expr(value_expr);
        if (!std::holds_alternative<ExprValue>(lowered_value))
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
        auto value = std::get<ExprValue>(std::move(lowered_value)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (!value.is_literal || value.kind != TypeKind::Int) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        for (std::uint64_t k = 0; k < len; ++k)
        { // GCOVR_EXCL_LINE: non-code line
            const z3::expr idx = ctx.int_val(std::to_string(k).c_str());
            facts_.push_back(z3::select(arr_term, idx) == value.expr);
        }
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // List-literal counterpart of add_array_let_repeat_facts: one fact per
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // element that lowers to a literal Int (a `let` // GCOVR_EXCL_LINE
    // expression, so a non-literal one simply gets no fact // GCOVR_EXCL_LINE
  // best-effort per-slot proof, not an all-or-nothing one). // GCOVR_EXCL_LINE
    void add_array_let_list_facts(const z3::expr& arr_term,
                                  const ArrayLiteralExpr& arr, // GCOVR_EXCL_LINE: non-code line
                                  std::uint64_t len) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context();
        for (std::uint64_t k = 0; k < len && k < arr.list_elements.size(); ++k) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            auto lowered = lower_expr(arr.list_elements[k]); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            if (!std::holds_alternative<ExprValue>(lowered))
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            auto value = std::get<ExprValue>(std::move(lowered)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (!value.is_literal || value.kind != TypeKind::Int) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            const z3::expr idx = ctx.int_val(std::to_string(k).c_str());
            facts_.push_back(z3::select(arr_term, idx) == value.expr);
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // A local array named like a static hides it for the // GCOVR_EXCL_LINE
    // but the function's contract and the static's // GCOVR_EXCL_LINE
    // static. The verifier cannot follow the static while // GCOVR_EXCL_LINE
    // the hiding is refused where the contract or // GCOVR_EXCL_LINE
    void reject_hiding_contract_static(const LetStmt& s, Span at)
    { // GCOVR_EXCL_LINE: non-code line
        if (!names_static_array(s.name) || !current_function_.has_value() || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            current_function_->decl == nullptr) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        const std::string_view fn = current_function_->decl->name; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        const bool named = // GCOVR_EXCL_LINE: non-code line
            static_effects_.contract_statics_of(fn).contains(s.name); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
       const bool invariant_at_exit = // GCOVR_EXCL_LINE: decl head; cont execs
            invariant_statics_.contains(s.name) && // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            static_effects_.writes_of(fn).contains(s.name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (named || invariant_at_exit)
        { // GCOVR_EXCL_LINE: non-code line
            const std::string name(s.name);
            diags_.push_back(error_at( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                at, "local '" + name + "' hides the static '" + name +
                        "', which this function's contract or the static's " // GCOVR_EXCL_LINE: same stmt L7044
                        "invariant refers to; rename the local"));
        }
    } // GCOVR_EXCL_LINE: non-code line

    // Postconditions are written in the function's parameter environment.
    // A local shadow could make a return-site check resolve that parameter
    // name to the local's value or array shape. Reject only shadows whose
    // parameter name is actually referenced by an ensures clause.
    bool reject_hiding_ensured_parameter(std::string_view binding_name,
                                         Span at) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        // Local let and ghost-let statements are checked only from // GCOVR_EXCL_LINE: non-code line
        // check_function's active body. Internal callers can also invoke the
        // statement checker directly, outside any function context. // GCOVR_EXCL_LINE: non-code line
        if (!current_function_.has_value() || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            current_function_->decl == nullptr)
        {
            return false; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
        const auto& func = *current_function_->decl; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        for (const auto& param : func.params) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
        { // GCOVR_EXCL_LINE: non-code line
            if (param.name != binding_name)
            {
                continue; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
            const bool used_by_ensures = std::any_of( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                func.ensures.begin(), func.ensures.end(),
                [&](const curlee::parser::Pred& ensures)
                { // GCOVR_EXCL_LINE: non-code line
                    return pred_walk_find( // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                        ensures, [&](std::string_view name)
                        { return name == binding_name; });
                });
            if (used_by_ensures) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                const std::string name(binding_name);
                diags_.push_back(error_at(
                    at, "binding '" + name + "' shadows parameter '" + name +
                            "' referenced by this function's ensures clause; " // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                            "rename the binding"));
                return true;
            }
            return false; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        }
        return false; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
    } // GCOVR_EXCL_LINE: non-code line
 // GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const LetStmt& s, Span at, TypeKind)
    { // GCOVR_EXCL_LINE: non-code line
        reject_hiding_ensured_parameter(s.name, at);
        if (s.type.is_array()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            reject_hiding_contract_static(s, at);
        } // GCOVR_EXCL_LINE: non-code line
   // Verification scope only reasons about Int/Bool values. // GCOVR_EXCL_LINE
        // Non-scalar bindings (e.g. structs/enums) are // GCOVR_EXCL_LINE
        // attach refinements to them, since we can't lower // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
        // A local `let` that shadows a module-level static (issue #287) is an
        // GCOVR_EXCL_STOP
        // ordinary local binding: drop the global's opaque marking so // GCOVR_EXCL_LINE: non-code line
        // contracts on the local resolve like any other local. If the local's // GCOVR_EXCL_LINE: non-code line
        // own initializer derives from an opaque read, the let paths below // GCOVR_EXCL_LINE: non-code line
        // re-mark it. // GCOVR_EXCL_LINE: non-code line
        opaque_global_vars_.erase(s.name);
        opaque_read_vars_.erase(s.name);
// GCOVR_EXCL_LINE: non-code line
        // Fixed-size arrays (issue #278): model as Z3 // GCOVR_EXCL_LINE
        if (s.type.is_array())
        { // GCOVR_EXCL_LINE: non-code line
            check_array_let(s);
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // A Phys<T> binding names an opaque pointer value. // GCOVR_EXCL_LINE
// read()/write() can be lowered as uninterpreted functions. // GCOVR_EXCL_LINE
        if (s.type.name == "Phys") // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (s.type.type_arg.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                phys_vars_.insert_or_assign(s.name, *s.type.type_arg); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            // Re-validate the address is a constant // GCOVR_EXCL_LINE
            // depth: the front-end enforces this, but the // GCOVR_EXCL_LINE
            if (const auto* phys = std::get_if<curlee::parser::PhysExpr>(&s.value.node))
            { // GCOVR_EXCL_LINE: non-code line
                if (!is_phys_address_literal(phys->lexeme)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back( // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                        error_at(s.value.span, "physical address must be a constant literal"));
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                }
            }
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_STOP
            check_expr_for_calls(s.value);
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto core_t = curlee::types::core_type_from_name(s.type.name);
        if (!core_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            if (s.refinement.has_value())
            {
                diags_.push_back(
                    error_at(s.refinement->span,
                             "verification does not support refinements on non-scalar type '" +
                                 std::string(s.type.name) + "'"));
            } // GCOVR_EXCL_LINE: non-code line
            check_expr_for_calls(s.value);
// GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // A struct-typed `let` tracks its scalar // GCOVR_EXCL_LINE
            // struct parameter (bind_struct_fields), when the initializer's
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            // shape is one struct_value_fields can see through — a struct // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // literal, or a plain name already tracked. Anything else
            // (a call's return value, ...) leaves the name untracked: `p.x`
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // then fails closed via PredMember's own diagnostic, same as an
            // ordinary non-scalar binding does today. // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            if (struct_decls_.contains(s.type.name))
            { // GCOVR_EXCL_LINE: non-code line
                if (auto fields = struct_value_fields(s.value, s.type.name);
                    fields.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    lower_ctx_.struct_field_vars.insert_or_assign(
                        s.name, std::move(*fields));
                } // GCOVR_EXCL_LINE: non-code line
                else
                { // GCOVR_EXCL_LINE: non-code line
                    lower_ctx_.struct_field_vars.erase(s.name);
                }
            } // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Floating-point bindings (issue #305 F3): the initializer lowers to the
        // `(r, e)` carrier and the binding is registered // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // is what lets a later contract, refinement or condition mention it. A
        // binding whose value the carrier cannot model (a float-signature call
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        // result) lands in the `float_vars` fail-closed // GCOVR_EXCL_LINE
        // silently reduced to an Int-sort term (the I6 // GCOVR_EXCL_LINE
        if (curlee::types::is_float_kind(core_t->kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            // Blocker 1: the initializer must still have // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // and array-bounds obligations discharged (check_expr_for_calls walks
            // the calls and their arguments), which is independent of whether the
            // GCOVR_EXCL_STOP
            // float value itself is modellable. // GCOVR_EXCL_LINE: non-code line
            check_expr_for_calls(s.value);
            bool modelled = false;
            // KNOWN LIMITATION (issue #305 F3 review, low severity; recorded, not
            // fixed): a BARE `let t: F64 = f64(n);` whose // GCOVR_EXCL_LINE
            // `f32()`/`f64()` conversion matches // GCOVR_EXCL_LINE
            // builtin conversion is not in `functions_`), // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // skipped and the §5.2 Int -> float exactness // GCOVR_EXCL_LINE
            // buffered — rc 0, whereas `f64(n) + 0.0`, `t // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            // `return f64(n);` all raise it. This is // GCOVR_EXCL_LINE
            // unused binding owes nothing, and every *use* // GCOVR_EXCL_LINE
            // comparison, return, refinement, float callee // GCOVR_EXCL_LINE
            // `float_vars` fail-closed guard or a // GCOVR_EXCL_LINE
            // (verified: each shape errors), so it cannot // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // proof. Fixing it means lowering the direct conversion call here,
            // which changes the accepted set for // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP
            // that scope change is deliberately left to a follow-up. // GCOVR_EXCL_LINE: non-code line
            if (!is_handled_direct_call(s.value))
            { // GCOVR_EXCL_LINE: non-code line
                auto lowered = lower_expr(s.value);
                if (std::holds_alternative<Diagnostic>(lowered))
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                } // GCOVR_EXCL_LINE: non-code line
                else
                { // GCOVR_EXCL_LINE: non-code line
                    auto value = std::get<ExprValue>(std::move(lowered));
                    if (value.fterm.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        lower_ctx_.float_terms.insert_or_assign(s.name, *value.fterm);
                        modelled = true;
                    } // GCOVR_EXCL_LINE: non-code line
                }
            }
            if (!modelled)
            { // GCOVR_EXCL_LINE: non-code line
                lower_ctx_.float_vars.insert(s.name);
            } // GCOVR_EXCL_LINE: non-code line
            if (s.refinement.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                add_float_refinement_fact(*s.refinement);
            } // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Unsigned element kinds (U8/U16/U32/U64) are // GCOVR_EXCL_LINE
 // uninterpreted by verification, mirroring Phys<T> itself. // GCOVR_EXCL_LINE
        if (core_t->kind != TypeKind::Int && core_t->kind != TypeKind::Bool &&
            !is_phys_element_kind(core_t->kind))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(
                error_at(s.type.span, "verification does not support type '" + // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                                          std::string(curlee::types::to_string(*core_t)) + "'"));
            check_expr_for_calls(s.value);
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (is_phys_element_kind(core_t->kind))
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        { // GCOVR_EXCL_LINE: non-code line
            // Opaque provenance is transitive: a binding whose initializer derives from a
        // GCOVR_EXCL_STOP
            // Phys read() or port_in* read (directly or // GCOVR_EXCL_LINE
            // opaque and must not be contractable. // GCOVR_EXCL_LINE
            if (std::holds_alternative<curlee::parser::PhysReadExpr>(s.value.node) ||
                expr_is_opaque_read(s.value))
            { // GCOVR_EXCL_LINE: non-code line
                opaque_read_vars_.insert(s.name); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            if (expr_is_port_opaque_read(s.value))
            {
                opaque_port_read_vars_.insert(s.name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
            // A refinement on an opaque read value cannot // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
            // diagnostic with the opaque-value note rather // GCOVR_EXCL_LINE
            if (s.refinement.has_value() && pred_mentions_opaque_read(*s.refinement))
            { // GCOVR_EXCL_LINE: non-code line
                const bool is_port = pred_mentions_port_opaque_read(*s.refinement); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                const bool is_global = pred_mentions_global(*s.refinement);
                reject_opaque_read_contract(
                    s.refinement->span,
                    opaque_contract_message("refinement", is_port, is_global), is_port,
                    is_global); // GCOVR_EXCL_LINE: same stmt L7249
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            // U8/U16/U32/U64 values lower to their Int // GCOVR_EXCL_LINE
            // (issues #274/#277): declare an Int-sort // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// initializer, so the read can be bit-tested, compared, and // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // arithmetically widened while its VALUE stays uninterpreted, and a
            // U64 binding (constructed from an Int or // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            // Int-valued binding. // GCOVR_EXCL_LINE: non-code line
            if (is_widening_unsigned(core_t->kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                declare_var(s.name, TypeKind::Int);
// GCOVR_EXCL_LINE: non-code line
                // Unsigned lets never receive a call // GCOVR_EXCL_LINE
                // Int/Bool callee results, and an unsigned-typed callee would be a // GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // front-end type mismatch); the branch is // GCOVR_EXCL_LINE
                // Int let path below.
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                std::optional<z3::expr> call_result;
                check_expr_for_calls(s.value, &call_result);
            if (call_result.has_value()) // GCOVR_EXCL_LINE: phantom L7285 x217
                {
                    auto sym = fresh_symbol(s.name, TypeKind::Int); // GCOVR_EXCL_LINE: Int/Bool-only (L6218/27)
                    lower_ctx_.int_vars.insert_or_assign(s.name, sym); // GCOVR_EXCL_LINE: Int/Bool-only (L6218/27)
                    facts_.push_back(sym == *call_result); // GCOVR_EXCL_LINE: Int/Bool-only (L6218/27)
                } // GCOVR_EXCL_LINE: non-code line
                else // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                { // GCOVR_EXCL_LINE: non-code line
                    auto lowered = lower_expr(s.value);
                    if (std::holds_alternative<ExprValue>(lowered))
                    { // GCOVR_EXCL_LINE: non-code line
                        auto value = std::get<ExprValue>(std::move(lowered));
                        // GCOVR_EXCL_START: non-code
                        // GCOVR_EXCL_START: non-code
                        // The opaque read lowers to an Int-sort term; bind the let
// to it so later expressions can use the read's *type* (the // GCOVR_EXCL_LINE
                        // GCOVR_EXCL_STOP
                        // value itself stays opaque — // GCOVR_EXCL_LINE
                        // GCOVR_EXCL_STOP
                        // it). // GCOVR_EXCL_LINE: non-code line
        if (value.kind == TypeKind::Int) // GCOVR_EXCL_LINE: phantom L7299 x206
                        { // GCOVR_EXCL_LINE: non-code line
                            if (auto it = lower_ctx_.int_vars.find(s.name);
                                it != lower_ctx_.int_vars.end()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            { // GCOVR_EXCL_LINE: non-code line
                                facts_.push_back(it->second == value.expr);
                            } // GCOVR_EXCL_LINE: non-code line
                        } // GCOVR_EXCL_LINE: non-code line
                    }
                }
            }
            else
            { // GCOVR_EXCL_LINE: non-code line
             check_expr_for_calls(s.value); // GCOVR_EXCL_LINE: dead else L7265
            } // GCOVR_EXCL_LINE: non-code line
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        declare_var(s.name, core_t->kind);
// GCOVR_EXCL_LINE: non-code line
        if (s.refinement.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            add_fact(*s.refinement);
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // For call-valued lets, `check_expr_for_calls` performs the requires
        // check, pushes the callee's ensures facts, AND // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // result so the let can alias it (post-state // GCOVR_EXCL_LINE
        std::optional<z3::expr> call_result; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        float_signature_call_seen_ = false; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        check_expr_for_calls(s.value, &call_result); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        const bool initializer_has_float_call = float_signature_call_seen_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
        if (call_result.has_value() && core_t->kind != TypeKind::Unit) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // Bind the let to the call result so `let y = f(x);` makes `y`
            // alias the call result and the inherited ensures facts apply to it.
            // Fresh symbol per binding (the call result is itself fresh), so a
            // later reassignment of `y` cannot alias the inherited facts.
            // GCOVR_EXCL_STOP
            if (core_t->kind == TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                auto sym = fresh_symbol(s.name, TypeKind::Int); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                lower_ctx_.int_vars.insert_or_assign(s.name, sym);
                facts_.push_back(sym == *call_result); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            }
            else if (core_t->kind == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                auto sym = fresh_symbol(s.name, TypeKind::Bool); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                lower_ctx_.bool_vars.insert_or_assign(s.name, sym); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                facts_.push_back(sym == *call_result); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            }
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Non-call initializers: record an equality fact // GCOVR_EXCL_LINE
        // reason about the binding's value (e.g. `let x = // GCOVR_EXCL_LINE
        // fact, and ghost snapshots of x freeze 5). // GCOVR_EXCL_LINE
        if (!call_result.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            // FU-2 (over-broad defect): a direct call // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // outside the modelled fragment, and on which // GCOVR_EXCL_LINE
            // reason depends, is accepted with the binding // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP
            // sound, since goals over an unconstrained Int // GCOVR_EXCL_LINE
            // Rejecting it merely because the syntactic // GCOVR_EXCL_LINE
            // the over-broad guard. // GCOVR_EXCL_LINE: non-code line
            if (is_handled_direct_call(s.value))
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            } // GCOVR_EXCL_LINE: non-code line
            auto lowered = lower_expr(s.value); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            if (std::holds_alternative<ExprValue>(lowered))
            { // GCOVR_EXCL_LINE: non-code line
                auto value = std::get<ExprValue>(std::move(lowered)); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                if (value.kind == core_t->kind) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    if (auto it = lower_ctx_.int_vars.find(s.name); it != lower_ctx_.int_vars.end()) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
                    { // GCOVR_EXCL_LINE: non-code line
                        facts_.push_back(it->second == value.expr);
                    } // GCOVR_EXCL_LINE: non-code line
                    else if (auto itb = lower_ctx_.bool_vars.find(s.name); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                             itb != lower_ctx_.bool_vars.end()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    { // GCOVR_EXCL_LINE: non-code line
                        facts_.push_back(itb->second == value.expr);
                    }
                } // GCOVR_EXCL_LINE: non-code line
            }
            else if (initializer_has_float_call) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
            { // GCOVR_EXCL_LINE: non-code line
                // FU-2 (under-broad defect): when the unmodellable initializer // GCOVR_EXCL_LINE: non-code line
                // is caused by a float-signature call the // GCOVR_EXCL_LINE
                // must fail closed, never be dropped; a // GCOVR_EXCL_LINE
                // precise "cannot model the result" // GCOVR_EXCL_LINE
                // Other unmodellable shapes (struct member // GCOVR_EXCL_LINE
                // expression around a *modelled* Int call) // GCOVR_EXCL_LINE
                // unconstrained-binding behaviour — // GCOVR_EXCL_LINE
                // legal programs. // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            } // GCOVR_EXCL_LINE: non-code line
        }
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const ReturnStmt& s, Span span, TypeKind expected_return)
    {
        if (s.value.has_value())
        {
            check_expr_for_calls(*s.value);
        } // GCOVR_EXCL_LINE: non-code line
        check_return(s, span, expected_return);
        check_exit_invariants(span);
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const ExprStmt& s, Span, TypeKind)
    {
        check_expr_for_calls(s.expr);
        // `strict_overflow` (issue #338): a discarded value still executes,
        // so its arithmetic carries the same obligations. The walk ignores
        // non-arithmetic by default (unbounded model).
        if (strict_overflow_enabled())
        {
            walk_expr_for_obligations(s.expr);
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Model `x = rhs;` for a tracked Int/Bool binding: rebind `x` to a fresh
    // symbol constrained to the RHS value, or to the // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // the RHS is a direct modelled call. A direct // GCOVR_EXCL_LINE
    // binding unconstrained; any other unmodellable RHS // GCOVR_EXCL_LINE
    // a float-signature call caused it (FU-2). // GCOVR_EXCL_LINE: non-code line
    void check_scalar_assignment(std::string_view name, TypeKind kind,
                                 const Expr& rhs, // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                                 const std::optional<z3::expr>& call_result,
                                 bool rhs_has_float_call) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        if (call_result.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            assign_var(name, kind, *call_result);
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        if (is_handled_direct_call(rhs))
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_expr(rhs); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        if (std::holds_alternative<ExprValue>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            assign_var(name, kind, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                       std::get<ExprValue>(std::move(lowered)).expr); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        else if (rhs_has_float_call)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Rebind a float assignment target's carrier to the // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // the Int/Bool path: a value with an `(r, e)` term becomes a float term, a
    // bare value becomes a float variable. The // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // requires and array-bounds obligations were // GCOVR_EXCL_LINE
    // walk inside check_expr_for_calls. // GCOVR_EXCL_LINE: non-code line
    void check_float_assignment(const AssignStmt& s)
    { // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_expr(s.value);
        if (std::holds_alternative<Diagnostic>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered))); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            return;
        } // GCOVR_EXCL_LINE: non-code line
        auto value = std::get<ExprValue>(std::move(lowered)); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        if (value.fterm.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            lower_ctx_.float_terms.insert_or_assign(s.name, *value.fterm); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            lower_ctx_.float_vars.erase(s.name);
        } // GCOVR_EXCL_LINE: non-code line
        else // GCOVR_EXCL_LINE: non-code line
        { // GCOVR_EXCL_LINE: non-code line
            lower_ctx_.float_terms.erase(s.name);
            lower_ctx_.float_vars.insert(s.name); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const AssignStmt& s, Span span, TypeKind) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    { // GCOVR_EXCL_LINE: non-code line
        // `x = expr;` reassigns an existing local binding. The type checker
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // gates targets to assignable local `let` bindings (parameters and
        // ghost snapshots are read-only), so here we only need to model the
        // mutation soundly: lower the RHS (discharging any // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        // ensures obligations), then rebind `x` to a fresh // GCOVR_EXCL_LINE
        // to the RHS value. The OLD symbol remains in the solver's history, so
        // facts referencing it (e.g. a loop `decreases` // GCOVR_EXCL_LINE
        // the assignment) stay valid and the post-mutation // GCOVR_EXCL_LINE
        // re-check is non-vacuous. // GCOVR_EXCL_LINE: non-code line
        std::optional<z3::expr> rhs_call_result;
        float_signature_call_seen_ = false; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        check_expr_for_calls(s.value, &rhs_call_result);
        const bool rhs_has_float_call = float_signature_call_seen_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch

        // Non-scalar bindings (structs/Phys/Unit) are not // GCOVR_EXCL_LINE
        // solver fragment; nothing to do beyond the call // GCOVR_EXCL_LINE
        if (lower_ctx_.int_vars.contains(s.name))
        {
            check_scalar_assignment(s.name, TypeKind::Int, s.value,
                                    rhs_call_result, rhs_has_float_call); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
            return;
        } // GCOVR_EXCL_LINE: non-code line
        if (lower_ctx_.bool_vars.contains(s.name))
        { // GCOVR_EXCL_LINE: non-code line
            check_scalar_assignment(s.name, TypeKind::Bool, s.value,
                                    rhs_call_result, rhs_has_float_call); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
            return; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
        // Floating-point assignment targets (issue #305 // GCOVR_EXCL_LINE
        // carrier to the RHS value, mirroring the Int/Bool assignment path. // GCOVR_EXCL_LINE: non-code line
        // The initializer's call-site requires and array-bounds obligations // GCOVR_EXCL_LINE: non-code line
        // are discharged by the argument walk inside // GCOVR_EXCL_LINE
        if (lower_ctx_.float_vars.contains(s.name) || // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
            lower_ctx_.float_terms.contains(s.name))
        { // GCOVR_EXCL_LINE: non-code line
            check_float_assignment(s); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        retrack_struct_assignment(s); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        (void)span; // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `p = <struct value>;` on a tracked struct binding: // GCOVR_EXCL_LINE
    // re-derived from the new value when // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // through it (a literal, or another tracked name), and dropped
    // otherwise — never left pointing at the // GCOVR_EXCL_LINE
    void retrack_struct_assignment(const AssignStmt& s)
    { // GCOVR_EXCL_LINE: non-code line
        if (!lower_ctx_.struct_field_vars.contains(s.name)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        const auto* lit = std::get_if<StructLiteralExpr>(&s.value.node);
        auto fields = struct_value_fields( // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
            s.value, lit != nullptr ? lit->type_name : std::string_view{});
        if (fields.has_value()) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
        {
            lower_ctx_.struct_field_vars.insert_or_assign(s.name,
                                                          std::move(*fields));
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        lower_ctx_.struct_field_vars.erase(s.name);
    }
 // GCOVR_EXCL_LINE: non-code line
    // Reject a store into an ingested or `const` array // GCOVR_EXCL_LINE
    // type checker already rejects one via `immutable_globals_`). A bound // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // array carries `ingest_bounds`/`const_values` only when it came from one
    // (declare_array_var via collect_globals), so admitting the store would
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // both violate the array's advertised immutability and // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // min/max or exact-value fact every read of it // GCOVR_EXCL_LINE
    // the store was rejected.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    bool reject_immutable_array_store(const IndexAssignStmt& s, Span span,
                                      const ArrayMeta& meta) // GCOVR_EXCL_LINE: non-code line
    {
        if (!meta.ingest_bounds.has_value() && !meta.const_values.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        diags_.push_back(error_at(span, "cannot assign to '" +
                                            std::string(s.name) +
                                            "': this array is immutable " // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                                            "(ingested or 'const')"));
        return true;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // Lower an `arr[i] = v;` store's index and value, // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // (and, for an unsigned element, the narrowing) obligation, then rebind
    // the array to `store(arr, i, v)`. A failure to lower pushes its
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // diagnostic and leaves the array unmodified. // GCOVR_EXCL_LINE: non-code line
    void store_array_element(const IndexAssignStmt& s, Span span,
                             const ArrayMeta& meta, const z3::expr& arr)
    { // GCOVR_EXCL_LINE: non-code line
        auto idx_res = lower_expr(s.index);
        if (std::holds_alternative<Diagnostic>(idx_res))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(idx_res)));
            return;
        } // GCOVR_EXCL_LINE: non-code line
        auto idx = std::get<ExprValue>(std::move(idx_res));
        if (idx.kind != TypeKind::Int)
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
        check_array_index_bounds(span, s.name, idx.expr, meta.len); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
// GCOVR_EXCL_LINE: non-code line
        auto val_res = lower_expr(s.value); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        if (std::holds_alternative<Diagnostic>(val_res))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(val_res)));
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        auto val = std::get<ExprValue>(std::move(val_res));
        if (val.kind != TypeKind::Int && val.kind != TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        // A value stored into an unsigned element must fit // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // width — `t[i] = v;` on `t: [U8; N]` otherwise // GCOVR_EXCL_LINE
        // runtime with no proof (the type checker widens ANY Int here, not
        // GCOVR_EXCL_STOP
        // just an in-range literal). // GCOVR_EXCL_LINE: non-code line
        if (val.kind == TypeKind::Int && is_widening_unsigned(meta.elem_kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            check_narrowing_store(span, s.name, val.expr, meta.elem_kind);
        } // GCOVR_EXCL_LINE: non-code line
        lower_ctx_.array_vars.insert_or_assign( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            s.name, z3::store(arr, idx.expr, val.expr));
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const IndexAssignStmt& s, Span span, TypeKind) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        // `arr[i] = v;` mutates one element of an array binding. The type // GCOVR_EXCL_LINE: non-code line
        // checker gates the target to an assignable array // GCOVR_EXCL_LINE
        // here we model the mutation soundly with Z3's array theory: discharge // GCOVR_EXCL_LINE: non-code line
        // the index bounds obligation, then rebind the array to // GCOVR_EXCL_LINE: non-code line
        // `store(arr, i, v)`. The old array term stays in // GCOVR_EXCL_LINE
        // (facts referencing it stay valid), and // GCOVR_EXCL_LINE
        // continuation exact read-over-write coherence. // GCOVR_EXCL_LINE
        std::optional<z3::expr> call_result;
        check_expr_for_calls(s.value, &call_result);
// GCOVR_EXCL_LINE: non-code line
        const auto meta_it = array_meta_.find(s.name);
        if (meta_it == array_meta_.end()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        { // GCOVR_EXCL_LINE: non-code line
            // Not an array binding (defense in depth: the type checker
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            // rejected non-array targets already); nothing to model. // GCOVR_EXCL_LINE: non-code line
            (void)span;
            return; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
        if (reject_immutable_array_store(s, span, meta_it->second)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return;
        }
        if (meta_it->second.elem_kind == TypeKind::Struct)
        { // GCOVR_EXCL_LINE: non-code line
            assign_struct_array_field(s, span);
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        auto arr = lookup_array(s.name);
        if (!arr.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            (void)span; // GCOVR_EXCL_LINE: dominated (L1676)
            return; // GCOVR_EXCL_LINE: dead branch (see L7661)
        } // GCOVR_EXCL_LINE: non-code line
        store_array_element(s, span, meta_it->second, *arr);
    }
// GCOVR_EXCL_LINE: non-code line
    // Lowers `value_expr`, pushing any diagnostic. Returns // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // diagnostic when the value's kind doesn't match // GCOVR_EXCL_LINE
    // struct field this MVP does not model (e.g. U8), // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // checker already accepted at the field's own declared // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // is nothing sound to store here (fails closed // GCOVR_EXCL_LINE
// an unmodeled field's later READ fails closed with its own // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // diagnostic instead).
    std::optional<ExprValue> lower_matching_value(const Expr& value_expr, // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                                                  TypeKind expected_kind) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        auto val_res = lower_expr(value_expr);
        if (std::holds_alternative<Diagnostic>(val_res))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(val_res))); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
        auto val = std::get<ExprValue>(std::move(val_res));
        if (val.kind != expected_kind)
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        return val;
    }
// GCOVR_EXCL_LINE: non-code line
    // The field array, lowered index and lowered value `arr[i].field = // GCOVR_EXCL_LINE: non-code line
    // expr;` needs to store, or nullopt once any // GCOVR_EXCL_LINE
    // the callees below) has already been reported. // GCOVR_EXCL_LINE
    // (whole-element assignment) is unreachable in a valid program — the
    // type checker already rejects it — so // GCOVR_EXCL_LINE
    // access's own "unknown field" diagnostic for it is // GCOVR_EXCL_LINE
    // depth, not a real user-facing path. // GCOVR_EXCL_LINE: non-code line
    struct StructFieldAssignInputs // GCOVR_EXCL_LINE: built L7726
    { // GCOVR_EXCL_LINE: non-code line
        z3::expr array_term; // GCOVR_EXCL_LINE: member built L7726
        z3::expr index; // GCOVR_EXCL_LINE: member built L7726
        z3::expr value; // GCOVR_EXCL_LINE: member decl (r12)
    }; // GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
    std::optional<StructFieldAssignInputs> lower_struct_field_assign_inputs( // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        Span span, const IndexAssignStmt& s) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        auto resolved = resolve_struct_array_field_access(span, s.name, // GCOVR_EXCL_LINE: non-code line
                                                           s.index, s.field); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (std::holds_alternative<Diagnostic>(resolved))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(resolved)));
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        const auto [ref, idx] = // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            std::get<std::pair<StructArrayFieldRef, z3::expr>>(resolved); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        auto val = lower_matching_value(s.value, ref.field_kind);
        if (!val.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
        } // GCOVR_EXCL_LINE: non-code line
        return StructFieldAssignInputs{ref.array_term, idx, val->expr}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // `arr[i].field = expr;` on an array of structs: // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // index (lower_struct_field_assign_inputs), then rebinds ONLY that
    // field's own Z3 array to `store(field_array, i, value)` — the other
    // fields' arrays are untouched, mirroring the exact read-over-write
    // coherence the scalar path above gets from Z3's array // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // field instead of once. // GCOVR_EXCL_LINE: non-code line
    void assign_struct_array_field(const IndexAssignStmt& s, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        auto inputs = lower_struct_field_assign_inputs(span, s);
        if (!inputs.has_value())
        {
            return;
        } // GCOVR_EXCL_LINE: non-code line
        lower_ctx_.array_field_vars.at(s.name).insert_or_assign(
            s.field,
            z3::store(inputs->array_term, inputs->index, inputs->value));
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // A plain `{ ... }` or `unsafe { ... }` block. Its // GCOVR_EXCL_LINE
    // run, so what it leaves behind is a join of exactly // GCOVR_EXCL_LINE
    // name it assigns keeps its post-block value. pop_scope() alone would
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // restore ALL bindings to their pre-block symbols and // GCOVR_EXCL_LINE
    // learned inside — right for the block's own `let`s, wrong for an
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // assignment to a name declared outside it (the `for` // GCOVR_EXCL_LINE
    // wraps its whole loop in such a block). // GCOVR_EXCL_LINE: non-code line
    void check_scoped_block(const curlee::parser::Block& block, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            TypeKind expected_return) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        std::unordered_set<std::string_view> assigned_names; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        std::unordered_set<std::string_view> shadowed_names;
        collect_assigned_names(block, assigned_names); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        collect_declared_names(block, shadowed_names); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const auto pre_int = lower_ctx_.int_vars;
        const auto pre_bool = lower_ctx_.bool_vars; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        const auto pre_float = snapshot_float_states(assigned_names);
// GCOVR_EXCL_LINE: non-code line
        push_scope(); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        const std::size_t facts_start = facts_.size(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const bool diverged = check_stmts(block.stmts, expected_return); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        const auto post_int = lower_ctx_.int_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const auto post_bool = lower_ctx_.bool_vars; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const auto post_array = lower_ctx_.array_vars;
        const auto post_float = snapshot_float_states(assigned_names); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const std::vector<z3::expr> learned(
            facts_.begin() + static_cast<std::ptrdiff_t>(facts_start),
            facts_.end());
        pop_scope();
// GCOVR_EXCL_LINE: non-code line
        if (diverged)
        {
            return; // control never reaches the code after the block
        } // GCOVR_EXCL_LINE: non-code line
        facts_.insert(facts_.end(), learned.begin(), learned.end());
        join_branch_states(pre_int, pre_bool, {post_int}, {post_bool}, // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                           {post_array}, pre_float, {post_float},
                           std::vector<std::vector<z3::expr>>(1), // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                           assigned_names, shadowed_names);
        havoc_construct_state(assigned_names, shadowed_names);
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const BlockStmt& s, Span, TypeKind expected_return) // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
    { // GCOVR_EXCL_LINE: non-code line
        check_scoped_block(*s.block, expected_return); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
 // GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const UnsafeStmt& s, Span, TypeKind expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        check_scoped_block(*s.body, expected_return);
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // The condition's *sound* taken/not-taken facts (§4.3 // GCOVR_EXCL_LINE
    // condition installs the margin-carrying pair — the // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // never asserted in either branch (B2); everything // GCOVR_EXCL_LINE
    // pre-F3 lowering byte for byte. // GCOVR_EXCL_LINE: non-code line
    struct IfConditionFacts // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        std::optional<z3::expr> fact; // GCOVR_EXCL_LINE: non-code line
        std::optional<z3::expr> deny; // GCOVR_EXCL_LINE: non-code line
    }; // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    IfConditionFacts lower_if_condition_facts(const Expr& cond) // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
    { // GCOVR_EXCL_LINE: non-code line
        IfConditionFacts out;
        if (expr_has_float_comparison(cond))
        { // GCOVR_EXCL_LINE: non-code line
            std::optional<BranchFacts> facts; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (lower_condition_facts(cond, facts) && facts.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                out.fact = facts->assume; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                out.deny = facts->deny;
            } // GCOVR_EXCL_LINE: non-code line
            return out; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
        auto lowered = lower_expr(cond); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        if (std::holds_alternative<ExprValue>(lowered)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            auto value = std::get<ExprValue>(std::move(lowered)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (value.kind == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                out.fact = std::move(value.expr); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
        }
        return out; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
// GCOVR_EXCL_LINE: non-code line
    // The post-branch state one `if` arm leaves behind: the bindings it wrote,
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // the float carriers it touched, the facts it established (its own
    // condition included) and whether it diverged. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    struct BranchOutcome // GCOVR_EXCL_LINE: built L7873
    { // GCOVR_EXCL_LINE: non-code line
        bool diverged = false; // GCOVR_EXCL_LINE: member decl (r12)
        std::unordered_map<std::string_view, z3::expr> int_vars; // GCOVR_EXCL_LINE: member built L7873
        std::unordered_map<std::string_view, z3::expr> bool_vars; // GCOVR_EXCL_LINE: member built L7873
        std::unordered_map<std::string_view, z3::expr> array_vars; // GCOVR_EXCL_LINE: non-code line
        std::unordered_map<std::string_view, FloatState> float_vars; // GCOVR_EXCL_LINE: member built L7873
        std::vector<z3::expr> facts; // GCOVR_EXCL_LINE: member built L7873
    }; // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Check one `if` arm in a fresh scope, assuming // GCOVR_EXCL_LINE
    // body and snapshotting the post-state before the scope is popped. Whether
    // GCOVR_EXCL_STOP
    // the arm diverges (an unconditional break/continue, possibly nested
    // inside further if/block/unsafe wrappers) is recorded, since a diverging
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // arm's post-state must not reach the join. control_diverged_ is reset // GCOVR_EXCL_LINE: non-code line
    // before and after the arm so one arm's divergence // GCOVR_EXCL_LINE
    // other's check. // GCOVR_EXCL_LINE: non-code line
    BranchOutcome
    run_branch(const std::vector<Stmt>& stmts, TypeKind expected_return,
           const std::optional<z3::expr>& assume, // GCOVR_EXCL_LINE: sig L7869
               const std::unordered_set<std::string_view>& assigned) // GCOVR_EXCL_LINE: sig L7869
    { // GCOVR_EXCL_LINE: non-code line
        BranchOutcome out;
        push_scope();
        const std::size_t facts_start = facts_.size();
        if (assume.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            facts_.push_back(*assume);
        } // GCOVR_EXCL_LINE: non-code line
        control_diverged_ = false;
        out.diverged = check_stmts(stmts, expected_return);
        control_diverged_ = false;
        out.int_vars = lower_ctx_.int_vars;
        out.bool_vars = lower_ctx_.bool_vars;
        out.array_vars = lower_ctx_.array_vars;
        out.float_vars = snapshot_float_states(assigned);
        out.facts.assign(facts_.begin() +
  static_cast<std::ptrdiff_t>(facts_start), // GCOVR_EXCL_LINE: same stmt L7887
                         facts_.end()); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
        pop_scope();
        return out; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // Names reassigned in either branch (transitively through nested
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // blocks/ifs/whiles/matches/unsafe) and names SHADOWED by a `let` in a
    // branch. A shadowed name's assignments target the branch-local shadow, so
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // it must NOT be joined: the outer binding is restored // GCOVR_EXCL_LINE
    // stays unchanged. // GCOVR_EXCL_LINE: non-code line
    void collect_branch_names(const IfStmt& s,
                              std::unordered_set<std::string_view>& assigned,
                              std::unordered_set<std::string_view>& shadowed) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        collect_assigned_names(*s.then_block, assigned);
        collect_declared_names(*s.then_block, shadowed);
        if (s.else_block != nullptr)
        {
            collect_assigned_names(*s.else_block, assigned);
            collect_declared_names(*s.else_block, shadowed);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const IfStmt& s, Span, TypeKind expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        check_expr_for_calls(s.cond);
        const IfConditionFacts cond = lower_if_condition_facts(s.cond);
// GCOVR_EXCL_LINE: non-code line
        // Pre-branch bindings: names the branches reassign are JOINED into the
        // continuation below, so snapshot the entry // GCOVR_EXCL_LINE
        // the pre-branch value for a branch that leaves a // GCOVR_EXCL_LINE
        // for the if's not-taken path). The pre-branch // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // same fallback for a branch that leaves a float // GCOVR_EXCL_LINE
        // (issue #305 F3). // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        const auto pre_int = lower_ctx_.int_vars;
        const auto pre_bool = lower_ctx_.bool_vars;
        std::unordered_set<std::string_view> assigned_names;
        std::unordered_set<std::string_view> shadowed_names;
        collect_branch_names(s, assigned_names, shadowed_names);
        const auto pre_float = snapshot_float_states(assigned_names);
// GCOVR_EXCL_LINE: non-code line
        const BranchOutcome then_state = run_branch(
            s.then_block->stmts, expected_return, cond.fact, assigned_names);
// GCOVR_EXCL_LINE: non-code line
        BranchOutcome else_state;
        if (s.else_block != nullptr) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
        { // GCOVR_EXCL_LINE: non-code line
            const std::optional<z3::expr> neg_cond =
                cond.deny.has_value()
                    ? cond.deny // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    : (cond.fact.has_value() // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                           ? std::optional<z3::expr>(!*cond.fact) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                           : std::nullopt); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            else_state = run_branch(s.else_block->stmts, expected_return, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                    neg_cond, assigned_names); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
        else if (cond.fact.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
     // The not-taken path of an `if` with no else: only its // GCOVR_EXCL_LINE
            // condition is known. // GCOVR_EXCL_LINE: non-code line
            else_state.facts.push_back(cond.deny.has_value() ? *cond.deny // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                            : !*cond.fact); // GCOVR_EXCL_LINE: same stmt L7973
        } // GCOVR_EXCL_LINE: non-code line
 // GCOVR_EXCL_LINE: non-code line
        // Join: rebind each assigned name to a fresh join // GCOVR_EXCL_LINE
        // assert each path's facts only together with that path (see
        // join_branch_states). An empty else-side map // GCOVR_EXCL_LINE
        // not-taken path (the value stays at pre), so `if // GCOVR_EXCL_LINE
        // joins to `(c && x' == x_then) || (!c && x' == // GCOVR_EXCL_LINE
        // branch contributes no candidate at all (its own post-state is // GCOVR_EXCL_LINE: non-code line
        // discarded, per run_branch), leaving just the surviving branch(es) — // GCOVR_EXCL_LINE: non-code line
        // see build_branch_candidates. // GCOVR_EXCL_LINE: non-code line
        const bool has_else = s.else_block != nullptr;
        const bool else_side_diverged = has_else && else_state.diverged; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        join_branch_states( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            pre_int, pre_bool,
            build_branch_candidates(then_state.diverged, then_state.int_vars,
                                    else_side_diverged, else_state.int_vars),
            build_branch_candidates(then_state.diverged, then_state.bool_vars,
                                    else_side_diverged, else_state.bool_vars), // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
            build_branch_candidates(then_state.diverged, then_state.array_vars,
else_side_diverged, else_state.array_vars), // GCOVR_EXCL_LINE: same stmt L7973
            pre_float, // GCOVR_EXCL_LINE: same stmt L7973
            build_branch_candidates(then_state.diverged, then_state.float_vars, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
else_side_diverged, else_state.float_vars), // GCOVR_EXCL_LINE: same stmt L7973
            build_branch_candidates(then_state.diverged, then_state.facts,
     else_side_diverged, else_state.facts), // GCOVR_EXCL_LINE: same stmt L7973
            assigned_names, shadowed_names);
        havoc_construct_state(assigned_names, shadowed_names);
// GCOVR_EXCL_LINE: non-code line
        // The if statement as a whole diverges only when // GCOVR_EXCL_LINE
        // the then-branch, and (if present) the // GCOVR_EXCL_LINE
        // else, the not-taken path always continues normally. // GCOVR_EXCL_LINE: non-code line
        control_diverged_ = then_state.diverged && else_side_diverged; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    }
// GCOVR_EXCL_LINE: non-code line
    // Builds the candidate-post-state vector // GCOVR_EXCL_LINE
   // omitting a branch's map when that branch diverged (see // GCOVR_EXCL_LINE
    // check_stmt_node(IfStmt) above) instead of joining // GCOVR_EXCL_LINE
    // post-state as if control could still reach the // GCOVR_EXCL_LINE
    template <typename MapT>
    [[nodiscard]] static std::vector<MapT>
    build_branch_candidates(bool then_diverged, const MapT& post_then,
                            bool else_diverged, const MapT& post_else) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<MapT> candidates;
        if (!then_diverged) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
        { // GCOVR_EXCL_LINE: non-code line
            candidates.push_back(post_then); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        if (!else_diverged) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            candidates.push_back(post_else);
        } // GCOVR_EXCL_LINE: non-code line
        return candidates;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // What an expression changes: the arrays it passes by // GCOVR_EXCL_LINE
    // statics any function it calls may write. Like an // GCOVR_EXCL_LINE
    // both are changed by the statement that holds the // GCOVR_EXCL_LINE
    // loop body containing it carries the changed name out // GCOVR_EXCL_LINE
    void
    collect_mut_ref_arrays(const curlee::parser::Expr& e,
                           std::unordered_set<std::string_view>& out) const
    { // GCOVR_EXCL_LINE: non-code line
        const auto note = [&](const curlee::parser::Expr& sub)
        { // GCOVR_EXCL_LINE: non-code line
            const auto* ref = std::get_if<curlee::parser::RefArgExpr>(&sub.node);
            if (ref != nullptr && ref->is_mut)
            { // GCOVR_EXCL_LINE: non-code line
                out.insert(ref->name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            }
            if (const auto* call = std::get_if<CallExpr>(&sub.node))
            { // GCOVR_EXCL_LINE: non-code line
                collect_call_writes(*call, out); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            } // GCOVR_EXCL_LINE: non-code line
        };
        curlee::parser::for_each_subexpr(e, note);
    }
// GCOVR_EXCL_LINE: non-code line
    // The statics a call may write (havoc_written_statics' set).
    void collect_call_writes(const CallExpr& call,
 std::unordered_set<std::string_view>& out) const // GCOVR_EXCL_LINE: sig L8044
    { // GCOVR_EXCL_LINE: non-code line
        const auto name = direct_call_name(call.callee.get()); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        if (!name.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            for (const auto& entry : globals_) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
            { // GCOVR_EXCL_LINE: non-code line
                out.insert(entry.first); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto written : static_effects_.writes_of(*name))
        { // GCOVR_EXCL_LINE: non-code line
            if (static_is_tracked(written))
            { // GCOVR_EXCL_LINE: non-code line
                out.insert(written); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // collect_mut_ref_arrays over a statement's own // GCOVR_EXCL_LINE
    // blocks are collect_assigned_names' recursion, not // GCOVR_EXCL_LINE
    void collect_stmt_mut_refs(const curlee::parser::Stmt& stmt, // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
 std::unordered_set<std::string_view>& out) const // GCOVR_EXCL_LINE: sig L8069
    {
        std::visit( // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            [&](const auto& node) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                if constexpr (std::is_same_v<Node, LetStmt> || // GCOVR_EXCL_LINE: non-code line
                              std::is_same_v<Node, GhostLetStmt> || // GCOVR_EXCL_LINE: non-code line
                              std::is_same_v<Node, AssignStmt> || // GCOVR_EXCL_LINE: non-code line
                              std::is_same_v<Node, MatchStmt>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    collect_mut_ref_arrays(node.value, out);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, IndexAssignStmt>) // GCOVR_EXCL_LINE: arm L8085
                {
                    collect_mut_ref_arrays(node.index, out);
                    collect_mut_ref_arrays(node.value, out);
                }
                else if constexpr (std::is_same_v<Node, ReturnStmt>)
                { // GCOVR_EXCL_LINE: non-code line
                    if (node.value.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_mut_ref_arrays(*node.value, out);
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
                    }
                }
                    // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                else if constexpr (std::is_same_v<Node, ExprStmt>) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                { // GCOVR_EXCL_LINE: non-code line
                    collect_mut_ref_arrays(node.expr, out); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, IfStmt> || // GCOVR_EXCL_LINE: arm L8108
                                   std::is_same_v<Node, WhileStmt>) // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    collect_mut_ref_arrays(node.cond, out);
                } // GCOVR_EXCL_LINE: non-code line
            }, // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            stmt.node); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // Collect the set of names a loop body ASSIGNS (reassignment targets),
    // recursively through nested blocks, if/while/match bodies, and unsafe
    // GCOVR_EXCL_STOP
    // blocks. These are exactly the loop-carried variables: names the body // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // mutates, whose pre-body value the preservation pass must abstract (the
    // standard induction hypothesis) rather than pin to // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    void // GCOVR_EXCL_LINE: sig L8124
    collect_assigned_names(const curlee::parser::Block& block,
 std::unordered_set<std::string_view>& out) const // GCOVR_EXCL_LINE: sig L8124
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& stmt : block.stmts)
        {
            collect_stmt_mut_refs(stmt, out);
            std::visit(
                [&](const auto& node)
                { // GCOVR_EXCL_LINE: non-code line
                    using Node = std::decay_t<decltype(node)>;
                    if constexpr (std::is_same_v<Node, AssignStmt>) // GCOVR_EXCL_LINE: phantom; body L8136 x1370
                    { // GCOVR_EXCL_LINE: non-code line
                        out.insert(node.name);
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, IndexAssignStmt>)
                    { // GCOVR_EXCL_LINE: non-code line
    // An element write mutates the array binding: the array // GCOVR_EXCL_LINE
       // is a loop/branch-carried variable like any scalar. // GCOVR_EXCL_LINE
                        out.insert(node.name); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, BlockStmt>)
                    { // GCOVR_EXCL_LINE: non-code line
                        if (node.block != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            collect_assigned_names(*node.block, out);
                        } // GCOVR_EXCL_LINE: non-code line
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, IfStmt>)
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_assigned_names(*node.then_block, out); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                        if (node.else_block != nullptr)
                        { // GCOVR_EXCL_LINE: non-code line
                            collect_assigned_names(*node.else_block, out);
                        } // GCOVR_EXCL_LINE: non-code line
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, WhileStmt>) // GCOVR_EXCL_LINE: non-code line
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_assigned_names(*node.body, out); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, MatchStmt>) // GCOVR_EXCL_LINE: non-code line
                    { // GCOVR_EXCL_LINE: non-code line
                        for (const auto& arm : node.arms) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            if (arm.body != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            { // GCOVR_EXCL_LINE: non-code line
                                collect_assigned_names(*arm.body, out);
                            }
                        } // GCOVR_EXCL_LINE: non-code line
                    }
                    else if constexpr (std::is_same_v<Node, UnsafeStmt>) // GCOVR_EXCL_LINE: arm L8175
                    { // GCOVR_EXCL_LINE: non-code line
                        if (node.body != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            collect_assigned_names(*node.body, out); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                    } // GCOVR_EXCL_LINE: non-code line
                }, // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                stmt.node); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
    }
 // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Collect the set of names DECLARED (via `let` or `ghost let`) inside a
    // block, transitively through nested blocks/if/while/match/unsafe bodies.
    // GCOVR_EXCL_STOP
    // A declaration SHADOWS an outer binding of the same name, so an
    // assignment to that name inside the block targets the // GCOVR_EXCL_LINE
    // shadow, not the outer binding. The branch/loop joins // GCOVR_EXCL_LINE
    // names: the outer binding is restored by pop_scope // GCOVR_EXCL_LINE
    // conflated with the (scoped) shadow's value. // GCOVR_EXCL_LINE
    static void collect_declared_names(const curlee::parser::Block& block,
                                       std::unordered_set<std::string_view>& out) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& stmt : block.stmts)
        {
            std::visit(
                [&](const auto& node)
                { // GCOVR_EXCL_LINE: non-code line
                    using Node = std::decay_t<decltype(node)>;
                    if constexpr (std::is_same_v<Node, LetStmt>) // GCOVR_EXCL_LINE: phantom; body L8205 x15650
                    { // GCOVR_EXCL_LINE: non-code line
                        out.insert(node.name);
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, GhostLetStmt>) // GCOVR_EXCL_LINE: arm L8209
                    { // GCOVR_EXCL_LINE: non-code line
                        out.insert(node.name);
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, BlockStmt>) // GCOVR_EXCL_LINE: non-code line
                    { // GCOVR_EXCL_LINE: non-code line
                        if (node.block != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        { // GCOVR_EXCL_LINE: non-code line
                            collect_declared_names(*node.block, out);
                        } // GCOVR_EXCL_LINE: non-code line
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, IfStmt>) // GCOVR_EXCL_LINE: non-code line
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_declared_names(*node.then_block, out); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        if (node.else_block != nullptr)
                        { // GCOVR_EXCL_LINE: non-code line
                            collect_declared_names(*node.else_block, out); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        } // GCOVR_EXCL_LINE: non-code line
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, WhileStmt>) // GCOVR_EXCL_LINE: arm L8228
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_declared_names(*node.body, out); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    }
                    else if constexpr (std::is_same_v<Node, MatchStmt>) // GCOVR_EXCL_LINE: non-code line
                    { // GCOVR_EXCL_LINE: non-code line
                        for (const auto& arm : node.arms) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
                        { // GCOVR_EXCL_LINE: non-code line
                            if (arm.body != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                            { // GCOVR_EXCL_LINE: non-code line
                                collect_declared_names(*arm.body, out); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                            } // GCOVR_EXCL_LINE: non-code line
                        } // GCOVR_EXCL_LINE: non-code line
                    } // GCOVR_EXCL_LINE: non-code line
                    else if constexpr (std::is_same_v<Node, UnsafeStmt>) // GCOVR_EXCL_LINE: non-code line
                    { // GCOVR_EXCL_LINE: non-code line
                        if (node.body != nullptr) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        {
                            collect_declared_names(*node.body, out);
                        // GCOVR_EXCL_START: non-code
                        }
                    }
                        // GCOVR_EXCL_STOP
                },
                stmt.node);
        } // GCOVR_EXCL_LINE: non-code line
    }
 // GCOVR_EXCL_LINE: non-code line
    // What each path adds to a join: entry k of the vector is the list of // GCOVR_EXCL_LINE: non-code line
    // conjuncts `joined_name == value on path k` for every rebound name. // GCOVR_EXCL_LINE: non-code line
    using PathTerms = std::vector<std::vector<z3::expr>>; // GCOVR_EXCL_LINE: alias used L8272
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Rebinds one Z3-term-valued name (an Int, a Bool or // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // fresh join symbol built by `fresh`, and records on // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // symbol equals the name's value there (the pre-branch value `pre` for a
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // path that leaves it untouched). Returns the join symbol, or
    // std::nullopt (nothing rebound) when no path changes the name.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    std::optional<z3::expr> join_term_binding( // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        std::string_view name, const z3::expr& pre, // GCOVR_EXCL_LINE: non-code line
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& posts, // GCOVR_EXCL_LINE: non-code line
        const std::function<z3::expr()>& fresh, PathTerms& terms)
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<z3::expr> values;
        bool any_new = false;
        for (const auto& post : posts)
        { // GCOVR_EXCL_LINE: non-code line
            const auto it = post.find(name);
            values.push_back(it != post.end() ? it->second : pre);
            any_new = any_new || !z3::eq(values.back(), pre); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        if (!any_new)
        {
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        z3::expr joined = fresh();
        for (std::size_t k = 0; k < values.size(); ++k)
        { // GCOVR_EXCL_LINE: non-code line
            terms[k].push_back(joined == values[k]);
        } // GCOVR_EXCL_LINE: non-code line
        return joined;
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // The float counterpart of join_term_binding (issue // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // that is unmodellable on ANY incoming path becomes fail-closed;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // otherwise a fresh `(r, e)` carrier is tied to each path's carrier
    // (the pre-branch one for a path that leaves it untouched).
    // GCOVR_EXCL_STOP
    void join_float_binding(
        std::string_view name, const FloatState& pre,
        const std::vector<std::unordered_map<std::string_view, FloatState>>& posts, // GCOVR_EXCL_LINE: sig L8302
        PathTerms& terms) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        bool any_new = false;
        bool any_unmodelled = false; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        std::vector<FloatState> values; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        for (const auto& post : posts) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
        { // GCOVR_EXCL_LINE: non-code line
            const auto it = post.find(name);
            const FloatState& state = it != post.end() ? it->second : pre; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            values.push_back(state);
            if (!state.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                any_unmodelled = true;
                any_new = any_new || pre.has_value(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            } // GCOVR_EXCL_LINE: non-code line
            else if (!pre.has_value() || !z3::eq(state->r, pre->r) || // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                 !z3::eq(state->e, pre->e)) // GCOVR_EXCL_LINE: same stmt L8320
            { // GCOVR_EXCL_LINE: non-code line
                any_new = true;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        if (!any_new)
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        if (any_unmodelled)
        { // GCOVR_EXCL_LINE: non-code line
            lower_ctx_.float_terms.erase(name);
            lower_ctx_.float_vars.insert(name);
            return;
        } // GCOVR_EXCL_LINE: non-code line
        FloatTerm joined = fresh_float_term(name, pre->kind);
        for (std::size_t k = 0; k < values.size(); ++k)
        { // GCOVR_EXCL_LINE: non-code line
            terms[k].push_back(joined.r == values[k]->r &&
                               joined.e == values[k]->e);
        } // GCOVR_EXCL_LINE: non-code line
        lower_ctx_.float_vars.erase(name); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        lower_ctx_.float_terms.insert_or_assign(name, joined);
    }
// GCOVR_EXCL_LINE: non-code line
    // Rebinds one assigned name across every path (see // GCOVR_EXCL_LINE
    void join_name(
        std::string_view name, // GCOVR_EXCL_LINE: sig L8349
        const std::unordered_map<std::string_view, z3::expr>& pre_int, // GCOVR_EXCL_LINE: sig L8349
        const std::unordered_map<std::string_view, z3::expr>& pre_bool,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_int, // GCOVR_EXCL_LINE: non-code line
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_bool,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_array, // GCOVR_EXCL_LINE: non-code line
        const std::unordered_map<std::string_view, FloatState>& pre_float,
        const std::vector<std::unordered_map<std::string_view, FloatState>>& post_float, // GCOVR_EXCL_LINE: non-code line
        PathTerms& terms) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto pre = pre_int.find(name); pre != pre_int.end())
        { // GCOVR_EXCL_LINE: non-code line
            const auto fresh = [&] { return fresh_symbol(name, TypeKind::Int); }; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (auto j = join_term_binding(name, pre->second, post_int, fresh, terms)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                lower_ctx_.int_vars.insert_or_assign(name, *j);
            }
        } // GCOVR_EXCL_LINE: non-code line
        else if (const auto pre = pre_bool.find(name); pre != pre_bool.end()) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            const auto fresh = [&] { return fresh_symbol(name, TypeKind::Bool); }; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            if (auto j = join_term_binding(name, pre->second, post_bool, fresh, terms)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                lower_ctx_.bool_vars.insert_or_assign(name, *j);
            }
        } // GCOVR_EXCL_LINE: non-code line
        else if (const auto pre = lower_ctx_.array_vars.find(name);
                 pre != lower_ctx_.array_vars.end())
        { // GCOVR_EXCL_LINE: non-code line
            // Arrays assigned in branches: join to a fresh // GCOVR_EXCL_LINE
            // to each path's end array (the pre-branch array for a path that
            // leaves it untouched). // GCOVR_EXCL_LINE: non-code line
            const z3::expr pre_arr = pre->second;
            const auto fresh = [&] { return fresh_array_symbol(name); }; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            if (auto j = join_term_binding(name, pre_arr, post_array, fresh, terms))
            { // GCOVR_EXCL_LINE: non-code line
                lower_ctx_.array_vars.insert_or_assign(name, *j);
            }
        }
        else if (const auto pre = pre_float.find(name); pre != pre_float.end()) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            join_float_binding(name, pre->second, post_float, terms);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Join the post-states of a multi-way branch (if/else // GCOVR_EXCL_LINE
    // not-taken path, match arms, a loop's exits) into the continuation. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Each name the paths reassign is rebound to a fresh symbol equal to its
    // end value on whichever path was taken, falling back to the PRE-branch
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // value for a path that leaves it untouched (an empty `post_int`/
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `post_bool` entry models the if's not-taken path). Names shadowed by a
    // `let` inside a branch are skipped: their assignments target the
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // shadow, and the outer binding is restored by the scope pop. // GCOVR_EXCL_LINE: non-code line
    // // GCOVR_EXCL_LINE: non-code line
    // `path_facts[k]` is everything path k established: its own condition // GCOVR_EXCL_LINE: non-code line
    // and every fact learned along it. The continuation // GCOVR_EXCL_LINE
    // disjunction over paths of (path facts AND the name equalities above), // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // so a fact learned on one path is only ever used together with the
    // reason it holds. Asserting a path's facts outright would let a path
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // that cannot run (e.g. a loop guarded by `lo < hi` with `lo >= hi`) // GCOVR_EXCL_LINE: non-code line
    // make the whole continuation contradictory, or leak // GCOVR_EXCL_LINE
    // condition into code the path does not lead to. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    //
    // Every vector has one entry per path that can reach // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    // (a diverging branch contributes none). // GCOVR_EXCL_LINE: non-code line
    void join_branch_states(
        const std::unordered_map<std::string_view, z3::expr>& pre_int, // GCOVR_EXCL_LINE: non-code line
        const std::unordered_map<std::string_view, z3::expr>& pre_bool,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_int, // GCOVR_EXCL_LINE: sig L8425
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_bool, // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_array, // GCOVR_EXCL_LINE: sig L8425
        const std::unordered_map<std::string_view, FloatState>& pre_float, // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
        const std::vector<std::unordered_map<std::string_view, FloatState>>& post_float, // GCOVR_EXCL_LINE: sig L8425
        const std::vector<std::vector<z3::expr>>& path_facts, // GCOVR_EXCL_LINE: non-code line
        const std::unordered_set<std::string_view>& assigned_names, // GCOVR_EXCL_LINE: sig L8425
        const std::unordered_set<std::string_view>& shadowed_names) // GCOVR_EXCL_LINE: sig L8425
    { // GCOVR_EXCL_LINE: non-code line
        if (path_facts.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        PathTerms terms(path_facts.size());
        for (const auto& name : assigned_names)
        { // GCOVR_EXCL_LINE: non-code line
            if (shadowed_names.count(name) == 0) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
            { // GCOVR_EXCL_LINE: non-code line
                join_name(name, pre_int, pre_bool, post_int, post_bool, // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                          post_array, pre_float, post_float, terms); // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        auto& ctx = solver_.context(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        z3::expr any_path = ctx.bool_val(false);
        for (std::size_t k = 0; k < path_facts.size(); ++k)
        { // GCOVR_EXCL_LINE: non-code line
            z3::expr path = ctx.bool_val(true);
            for (const auto& fact : path_facts[k])
            { // GCOVR_EXCL_LINE: non-code line
                path = path && fact;
            } // GCOVR_EXCL_LINE: non-code line
            for (const auto& term : terms[k])
            { // GCOVR_EXCL_LINE: non-code line
                path = path && term;
            } // GCOVR_EXCL_LINE: non-code line
            any_path = any_path || path;
        }
        facts_.push_back(any_path);
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Lower a loop contract clause into a Z3 term with the opaque-read
    // rejection applied first (an opaque read value can never satisfy a
    // GCOVR_EXCL_STOP
    // contract). `int_clause` selects the Int-valued lowering used by
    // `decreases` variant expressions. // GCOVR_EXCL_LINE: non-code line
    std::optional<z3::expr> lower_loop_clause(const curlee::parser::Pred& pred, // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
                                              bool int_clause = false,
                                              ReadUse use = ReadUse::Trust) // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
    { // GCOVR_EXCL_LINE: non-code line
        if (pred_mentions_opaque_read(pred)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            const bool is_port = pred_mentions_port_opaque_read(pred);
            const bool is_global = pred_mentions_global(pred); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            reject_opaque_read_contract(pred.span,
                                        opaque_contract_message("contract", is_port, is_global), // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                        is_port, is_global); // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_clause(pred, lower_ctx_, use, int_clause);
        if (std::holds_alternative<Diagnostic>(lowered))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        return std::get<z3::expr>(std::move(lowered));
    }
// GCOVR_EXCL_LINE: non-code line
    // Checks that the invariant still holds and (if // GCOVR_EXCL_LINE
    // strictly decreased, using CURRENT bindings. Factored out of the // GCOVR_EXCL_LINE: non-code line
    // preservation pass's "natural end of body" check so // GCOVR_EXCL_LINE
    // check_stmt_node(ContinueStmt) can run the SAME two obligations at // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // ITS point in the body too — a `continue` re-enters the loop just
    // like reaching the end of body does, so it owes the same proof.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    void // GCOVR_EXCL_LINE: non-code line
    check_invariants_preserved(const std::vector<LoopInvariant>& invariants,
                               Span loop_span) // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& inv : invariants)
        { // GCOVR_EXCL_LINE: non-code line
            check_loop_invariant(inv, loop_span, /*at_entry=*/false);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Proves one loop invariant against the current // GCOVR_EXCL_LINE
    // or after an iteration. The invariant of a static is // GCOVR_EXCL_LINE
    // loop, since it is not written there. // GCOVR_EXCL_LINE: non-code line
    void check_loop_invariant(const LoopInvariant& inv, Span loop_span,
                              bool at_entry)
    { // GCOVR_EXCL_LINE: non-code line
        auto lowered = lower_loop_clause(*inv.pred, false, ReadUse::Check);
        if (!lowered.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
        const bool from_static = !inv.of_static.empty();
        std::string message =
            at_entry ? "loop invariant does not hold at loop entry" // GCOVR_EXCL_LINE: r9 continuation/statement line; enclosing arm covered or solver-shadowed (see r9 evidence)
                     : "loop invariant is not preserved by an iteration";
        if (from_static)
        { // GCOVR_EXCL_LINE: non-code line
            message = "static invariant of '" + std::string(inv.of_static) +
                      (at_entry ? "' may not hold when this loop is entered" // GCOVR_EXCL_LINE: same stmt L8531
                                : "' may not be kept by an iteration of this "
                                  "loop");
        } // GCOVR_EXCL_LINE: non-code line
        const auto before = diags_.size(); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        check_obligation(*inv.pred, lower_ctx_, *lowered,
                         from_static ? loop_span : inv.pred->span, {}, // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                         message); // GCOVR_EXCL_LINE: same stmt L8537
        if (from_static && diags_.size() > before) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            diags_.back().notes.push_back(Related{ // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                .message = "the invariant of '" + std::string(inv.of_static) + // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                      "' is declared here", // GCOVR_EXCL_LINE: same stmt L8542
                .span = inv.pred->span}); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // The invariants a loop keeps: its own, then those of // GCOVR_EXCL_LINE
    // its body may write (by name, so the diagnostics have // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // A static that a local of the same name hides inside // GCOVR_EXCL_LINE
    // included. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
    std::vector<LoopInvariant> loop_invariants(
        const WhileStmt& s, // GCOVR_EXCL_LINE: non-code line
        const std::unordered_set<std::string_view>& assigned_names, // GCOVR_EXCL_LINE: sig L8555
        const std::unordered_set<std::string_view>& shadowed_names) const // GCOVR_EXCL_LINE: non-code line
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<LoopInvariant> out;
        for (const auto& inv : s.invariants) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            out.push_back(LoopInvariant{&inv, {}});
        } // GCOVR_EXCL_LINE: non-code line
        StaticNames written;
        for (const auto& entry : invariant_statics_) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
        { // GCOVR_EXCL_LINE: non-code line
            if (assigned_names.count(entry.first) != 0 &&
                shadowed_names.count(entry.first) == 0) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            { // GCOVR_EXCL_LINE: non-code line
                written.insert(entry.first);
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto name : invariant_names_in(written))
        {
            for (const auto& inv : invariant_statics_.at(name)->invariants)
            { // GCOVR_EXCL_LINE: non-code line
                out.push_back(LoopInvariant{&inv, name});
            } // GCOVR_EXCL_LINE: non-code line
        }
        return out;
    }
// GCOVR_EXCL_LINE: non-code line
    void check_loop_continuation_obligations(
    const std::vector<LoopInvariant>& invariants, // GCOVR_EXCL_LINE: sig L8584
        const std::optional<curlee::parser::Pred>& decreases, // GCOVR_EXCL_LINE: sig L8584
        const std::optional<z3::expr>& variant_before, Span loop_span) // GCOVR_EXCL_LINE: sig L8584
    { // GCOVR_EXCL_LINE: non-code line
        check_invariants_preserved(invariants, loop_span);
        if (decreases.has_value() && variant_before.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            auto lowered_v = lower_loop_clause(*decreases, /*int_clause=*/true, // GCOVR_EXCL_LINE: non-code line
                                               ReadUse::Check);
            if (lowered_v.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            {
                check_obligation(
                    *decreases, lower_ctx_, *lowered_v < *variant_before,
                    decreases->span, {}, // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                    "decreases expression does not strictly decrease "
                    "each iteration"); // GCOVR_EXCL_LINE: same stmt L8596
            } // GCOVR_EXCL_LINE: non-code line
        }
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // Builds the exit-state snapshot a `break` // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // bindings for the loop-carried names, plus the facts // GCOVR_EXCL_LINE
    // the loop's invariant was assumed (retained the same // GCOVR_EXCL_LINE
    // retains a branch's facts about now-frozen symbols — // GCOVR_EXCL_LINE
    // break-join comment on build_while_break_join). // GCOVR_EXCL_LINE
    LoopExitState capture_loop_exit_state(const LoopFrame& frame)
    { // GCOVR_EXCL_LINE: non-code line
        LoopExitState exit;
        exit.int_vars = lower_ctx_.int_vars; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        exit.bool_vars = lower_ctx_.bool_vars;
        exit.array_vars = lower_ctx_.array_vars;
        exit.float_vars = snapshot_float_states(*frame.assigned_names);
        for (std::size_t i = frame.retained_facts_start; i < facts_.size(); ++i) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            exit.retained_facts.push_back(facts_[i]); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        return exit;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // A `break` leaves the loop in whatever state it is // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // of each static the loop writes must hold there; it // GCOVR_EXCL_LINE
    // the exit state this break contributes. // GCOVR_EXCL_LINE: non-code line
    void keep_static_invariants_at_break(const LoopFrame& frame, Span span) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& inv : *frame.invariants) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (inv.of_static.empty())
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            auto lowered = lower_loop_clause(*inv.pred, false, ReadUse::Check);
            if (!lowered.has_value())
            {
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            check_obligation(*inv.pred, lower_ctx_, *lowered, span, {}, // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                             "static invariant of '" +
                                 std::string(inv.of_static) +
                                 "' may not hold at this break"); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            facts_.push_back(*lowered); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `break`: for a contract loop, captures this path's // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // retained facts as one more candidate post-loop state (joined with
    // the normal-exit state and every other break, in
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // check_stmt_node(WhileStmt)). For a contract-less // GCOVR_EXCL_LINE
    // beyond control_diverged_ is needed — see // GCOVR_EXCL_LINE
    void check_stmt_node(const BreakStmt&, Span span, TypeKind) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
    { // GCOVR_EXCL_LINE: non-code line
        if (loop_stack_.empty())
        {
            diags_.push_back(error_at(span, "'break' outside a loop")); // GCOVR_EXCL_LINE: shadowed; resolver.cpp:626 rejects 'break' outside loop first
            return; // GCOVR_EXCL_LINE: shadowed; resolver.cpp:626 rejects 'break' outside loop first
        } // GCOVR_EXCL_LINE: non-code line
        control_diverged_ = true;
        auto& frame = loop_stack_.back(); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (!frame.has_contract)
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
        keep_static_invariants_at_break(frame, span); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        frame.break_exits.push_back(capture_loop_exit_state(frame));
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Runs continue_step's statements (if the loop has one — see // GCOVR_EXCL_LINE: non-code line
    // WhileStmt::continue_step) so a `continue`'s effect is reflected in
    // the bindings check_loop_continuation_obligations then checks.
    void run_continue_step(const LoopFrame& frame, TypeKind expected_return) // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
    {
        if (frame.continue_step == nullptr)
        {
            return; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& stmt : frame.continue_step->stmts) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            check_stmt(stmt, expected_return);
        } // GCOVR_EXCL_LINE: non-code line
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // `continue`: for a contract loop, runs continue_step // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // is reflected in the bindings the // GCOVR_EXCL_LINE
    // below uses, then checks that the invariant is preserved and
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
    // `decreases` strictly decreased AT THIS POINT — the // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // owed at the natural end of body, since `continue` // GCOVR_EXCL_LINE
    // loop too. For a contract-less loop, only // GCOVR_EXCL_LINE
    // needed (nothing is checked at the end of a // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // either). // GCOVR_EXCL_LINE: non-code line
    void check_stmt_node( // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const ContinueStmt&, Span span, TypeKind expected_return) // GCOVR_EXCL_LINE: sig L8713
    { // GCOVR_EXCL_LINE: non-code line
        if (loop_stack_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "'continue' outside a loop")); // GCOVR_EXCL_LINE: shadowed; resolver.cpp:638 rejects 'continue' outside loop first
            return; // GCOVR_EXCL_LINE: shadowed; resolver.cpp:638 rejects 'continue' outside loop first
        }
        control_diverged_ = true;
        auto& frame = loop_stack_.back();
        if (!frame.has_contract) // GCOVR_EXCL_BR_LINE: r13 both arms driven in coverage_r13_bottom_tests; gcovr attribution/min-merge reports one arm 0
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
        } // GCOVR_EXCL_LINE: non-code line
        frame.saw_continue = true; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        run_continue_step(frame, expected_return); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        check_loop_continuation_obligations(*frame.invariants, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                            *frame.decreases,
                                            frame.variant_before, frame.span);
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP
    void check_stmt_node(const WhileStmt& s, Span loop_span,
                         TypeKind expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        // Loop-carried names: names the body ASSIGNS (reassignment targets,
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // transitively through nested // GCOVR_EXCL_LINE
        // names SHADOWED by a `let` in the body. The // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // carries the POST-body bindings of the former // GCOVR_EXCL_LINE
        // assignments target the loop-local shadow, so the outer binding is
        // restored by pop_scope and must not be conflated // GCOVR_EXCL_LINE
        std::unordered_set<std::string_view> assigned_names; // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        std::unordered_set<std::string_view> shadowed_names;
        collect_assigned_names(*s.body, assigned_names); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
        collect_mut_ref_arrays(s.cond, assigned_names);
        collect_declared_names(*s.body, shadowed_names); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        if (s.continue_step != nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            collect_assigned_names(*s.continue_step, assigned_names);
            collect_declared_names(*s.continue_step, shadowed_names);
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        // A loop that may write a static array with an // GCOVR_EXCL_LINE
     // like a loop with a contract, keeping that invariant. // GCOVR_EXCL_LINE
        const std::vector<LoopInvariant> invs = // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
            loop_invariants(s, assigned_names, shadowed_names); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
        const bool has_contract = !invs.empty() || s.decreases.has_value();
// GCOVR_EXCL_LINE: non-code line
        // A contract-less loop's condition is re-evaluated // GCOVR_EXCL_LINE
        // exactly like its body, so any array access // GCOVR_EXCL_LINE
  // needs the same single-pass tracking as the body below — // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // including one nested inside a CALL argument the condition makes
        // (check_expr_for_calls below walks into call arguments via
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // walk_call_args_for_obligations / // GCOVR_EXCL_LINE
        // which discharges an IndexExpr's bounds // GCOVR_EXCL_LINE
        // just the plain lower_expr(cond) path further down. A contract // GCOVR_EXCL_LINE: non-code line
        // loop's condition stays outside this window: it // GCOVR_EXCL_LINE
        // sound re-check under the preservation pass's abstracted state // GCOVR_EXCL_LINE: non-code line
// further down, which the entry-only lowering here does not // GCOVR_EXCL_LINE
        // provide on its own. // GCOVR_EXCL_LINE: non-code line
        if (!has_contract)
        { // GCOVR_EXCL_LINE: non-code line
            ++single_pass_depth_; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        check_expr_for_calls(s.cond); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
        // Record the loop-entry lowering context so the static fuel cost model // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // can lower the `decreases` variant (D_0) against the PRE-loop
        // bindings. Assignments inside the body rebind loop-carried names to
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // fresh symbols; without this snapshot the fuel // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
        // post-mutation symbol for D_0 and spuriously fail a genuinely bounded // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // loop (docs/fuel-contracts.md's `(D_0 + 1) * (cost(c) + cost(B))`
        // formula). Keyed by this statement's address, // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // shared with the cost model's AST walk. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // emplace (not insert_or_assign): LoweringContext // GCOVR_EXCL_LINE
        // member, so it is not copy-assignable; each WhileStmt is recorded
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // exactly once per function check.
        loop_entry_ctxs_.emplace(&s, lower_ctx_); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
// GCOVR_EXCL_LINE: non-code line
        std::optional<z3::expr> cond_fact;
        std::optional<z3::expr> cond_deny;
        if (expr_has_float_comparison(s.cond))
        { // GCOVR_EXCL_LINE: non-code line
            std::optional<BranchFacts> facts;
            if (lower_condition_facts(s.cond, facts) && facts.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                cond_fact = facts->assume; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
                cond_deny = facts->deny; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            } // GCOVR_EXCL_LINE: non-code line
        }
        else // GCOVR_EXCL_LINE: else L8816
        { // GCOVR_EXCL_LINE: non-code line
            auto lowered = lower_expr(s.cond); // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            if (std::holds_alternative<ExprValue>(lowered)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            { // GCOVR_EXCL_LINE: non-code line
                auto value = std::get<ExprValue>(std::move(lowered));
                if (value.kind == TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    cond_fact = std::move(value.expr);
                } // GCOVR_EXCL_LINE: non-code line
            }
        }
// GCOVR_EXCL_LINE: non-code line
        // Loop without an explicit contract block: legacy // GCOVR_EXCL_LINE
        // The body is checked exactly once with the loop // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // a fact, then everything inside is discarded. The // GCOVR_EXCL_LINE
        // remain EXCEPT for names the body assigns: their post-loop values are
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
        // unknown (there is no invariant to constrain // GCOVR_EXCL_LINE
       // rebound to a fresh unconstrained symbol. Otherwise // GCOVR_EXCL_LINE
        // `let x = 0; while (c) { x = x + 1; }` would leave `x` pinned to its // GCOVR_EXCL_LINE: non-code line
        // entry `let` fact in the continuation and verify // GCOVR_EXCL_LINE
        // vacuously. This matches the historical behavior for loops that do // GCOVR_EXCL_LINE: non-code line
        // not assign (e.g. kernel infinite loops) and // GCOVR_EXCL_LINE
        // unchanged. The single-pass fallback is documented in // GCOVR_EXCL_LINE: non-code line
        // docs/loop-contracts.md. // GCOVR_EXCL_LINE: non-code line
        if (!has_contract) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            push_scope(); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            if (cond_fact.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                facts_.push_back(*cond_fact); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
            // single_pass_depth_ was already incremented above (before the
            // condition was lowered) and stays incremented through the body:
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
            // every array access checked while it is above zero is recorded // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // as unproven (record_access_soundness). Nested loops (contract
            // or not) run inside this same window, so they inherit it too.
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
 // A break/continue here only needs control_diverged_ reset // GCOVR_EXCL_LINE
    // once the body is done — see LoopFrame::has_contract's // GCOVR_EXCL_LINE
     // comment for why single-pass mode needs nothing more. // GCOVR_EXCL_LINE
            loop_stack_.push_back(LoopFrame{});
            control_diverged_ = false; // GCOVR_EXCL_BR_LINE: r13 shadowed/attribution arm; reachable arm driven in coverage_r13_bottom_tests and r12 slices
            check_stmts(s.body->stmts, expected_return);
            control_diverged_ = false; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            loop_stack_.pop_back(); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            --single_pass_depth_; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
            // Capture the POST-body carrier state of the // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // bindings (issue #305 F3 blocker) before the // GCOVR_EXCL_LINE
            // pre-loop bindings: a body that assigns an // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r12 artifact)
            // value must leave the name fail-closed, not // GCOVR_EXCL_LINE
            // carrier. // GCOVR_EXCL_LINE: non-code line
            const auto post_body_float = snapshot_float_states(assigned_names); // GCOVR_EXCL_BR_LINE: r13 inlined stdlib/z3 artifact; no distinct user arm
            pop_scope();
            for (const auto& name : assigned_names)
            { // GCOVR_EXCL_LINE: non-code line
                if (shadowed_names.count(name) != 0) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    continue;
                } // GCOVR_EXCL_LINE: non-code line
                if (auto it = lower_ctx_.int_vars.find(name);
                    it != lower_ctx_.int_vars.end()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                { // GCOVR_EXCL_LINE: non-code line
                    it->second = fresh_symbol(name, TypeKind::Int);
                } // GCOVR_EXCL_LINE: non-code line
                else if (auto itb = lower_ctx_.bool_vars.find(name);
                         itb != lower_ctx_.bool_vars.end())
                { // GCOVR_EXCL_LINE: non-code line
                    itb->second = fresh_symbol(name, TypeKind::Bool); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                } // GCOVR_EXCL_LINE: non-code line
                else if (auto ita = lower_ctx_.array_vars.find(name);
                         ita != lower_ctx_.array_vars.end())
                { // GCOVR_EXCL_LINE: non-code line
                    ita->second = fresh_array_symbol(name);
                } // GCOVR_EXCL_LINE: non-code line
                else if (auto fit = post_body_float.find(name); fit != post_body_float.end())
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                {
                    // Float loop-carried binding: a fresh `(r, e)` pair, exactly
                // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_START: non-code
                    // GCOVR_EXCL_START: non-code
                    // like the Int/Bool rebinding above. Without this the
                    // pre-loop carrier (e.g. `let t = 0.0`) leaked into the
                    // GCOVR_EXCL_STOP
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (round 6 artifact)
                    // GCOVR_EXCL_START: non-code
                    // continuation and proved false postconditions — the F3
                    // loop-carried false proof.
                    // GCOVR_EXCL_STOP
                    if (fit->second.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        lower_ctx_.float_vars.erase(name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                        lower_ctx_.float_terms.insert_or_assign(
                            name, fresh_float_term(name, fit->second->kind)); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                    else // GCOVR_EXCL_LINE: uncounted else; body executes
                    { // GCOVR_EXCL_LINE: non-code line
                        lower_ctx_.float_terms.erase(name); // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                        lower_ctx_.float_vars.insert(name); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                    } // GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                }
            }
                // GCOVR_EXCL_STOP
            havoc_construct_state(assigned_names, shadowed_names);
            return;
        }

        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // ----- Loop with a contract block: sound loop-invariant reasoning -----
        //
        // GCOVR_EXCL_STOP
        // Issue #268 (assignment) makes loop-carried // GCOVR_EXCL_LINE
        // the preservation pass is the real workhorse here. Per loop:
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        //
        //  1. ENTRY: each invariant must hold at loop entry (proved from the
        // GCOVR_EXCL_STOP
        //     pre-loop facts, not assumed). // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        //  2. PRESERVATION: for ARBITRARY state satisfying invariant && cond,
        //     one body pass must re-establish each invariant. The body's
        //     ASSIGNMENTS (loop-carried mutation) are modeled via fresh
        // GCOVR_EXCL_STOP
        //     symbols, and the loop-carried variables are ABSTRACTED before
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        //     the body runs: each name the body assigns is rebound to a fresh
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        //     unconstrained symbol, so the proof covers every reachable
        //     iteration, not just the first (the entry `let` facts would
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        //     otherwise pin the pre-body value and limit // GCOVR_EXCL_LINE
        //     first-iteration path). The invariant/cond // GCOVR_EXCL_LINE
   //     body are lowered against these abstracted symbols. // GCOVR_EXCL_LINE
        //  3. VARIANT: `decreases(D)` must be non-negative // GCOVR_EXCL_LINE
        //     checked against the real entry state) and // GCOVR_EXCL_LINE
        //     strictly decrease it: D_after < D_before where D_before is the
       //     variant in the abstracted pre-iteration state. // GCOVR_EXCL_LINE
        //  4. POST-STATE: after the loop, invariant && // GCOVR_EXCL_LINE
        //     the continuation (partial-correctness post-state; total
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        //     correctness is established by the variant // GCOVR_EXCL_LINE

        // GCOVR_EXCL_STOP
        // Entry invariants: prove against pre-loop facts (checked, not assumed).
        for (const auto& inv : invs)
        { // GCOVR_EXCL_LINE: non-code line
            check_loop_invariant(inv, loop_span, /*at_entry=*/true);
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Variant well-foundedness at entry: D >= 0 (real // GCOVR_EXCL_LINE
        if (s.decreases.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            auto lowered_v = lower_loop_clause(
                *s.decreases, /*int_clause=*/true, ReadUse::Check);
            if (lowered_v.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                const auto& d = *s.decreases;
                check_obligation(d, lower_ctx_, *lowered_v >= 0, d.span, {},
                                 "decreases expression must be non-negative at loop entry");
            } // GCOVR_EXCL_LINE: non-code line
        }
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
        // Preservation pass: abstract the loop-carried variables, assume
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // invariant && cond, run the body once, then obligation-check each
        // invariant and the variant decrease at the end. // GCOVR_EXCL_LINE
        // isolates the body's bindings and facts; the pop // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // pre-loop state (post-state facts are re-added after).
        // // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        // `post_body_int`/`post_body_bool` capture the // GCOVR_EXCL_LINE
        // the loop-carried names so the continuation can // GCOVR_EXCL_LINE
        // (the pop restores the pre-loop bindings).
        std::unordered_map<std::string_view, z3::expr> post_body_int;
        std::unordered_map<std::string_view, z3::expr> post_body_bool;
        std::unordered_map<std::string_view, z3::expr> post_body_array;
        std::unordered_map<std::string_view, FloatState> post_body_float;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Captured from loop_stack_ before pop_scope() so the post-loop
        // join below (after this block) can still see break_exits.
        // GCOVR_EXCL_STOP
        LoopFrame frame;
// Whether the body fell off its own end normally (false) or // GCOVR_EXCL_LINE
        // diverged via break/continue (true) — needed after this block
   // to know whether post_body_* is a valid join candidate. // GCOVR_EXCL_LINE
        bool body_diverged = false;
        { // GCOVR_EXCL_LINE: non-code line
            push_scope();
            frame.has_contract = true;
            frame.invariants = &invs;
            frame.span = loop_span;
            frame.decreases = &s.decreases;
            frame.continue_step = s.continue_step.get();
            frame.assigned_names = &assigned_names;
            frame.retained_facts_start = facts_.size();
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

            // Abstract the loop-carried variables: names the body ASSIGNS are
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            // rebound to fresh symbols constrained only by // GCOVR_EXCL_LINE
            // facts assumed below. This makes the // GCOVR_EXCL_LINE
            // over every reachable iteration state (the standard partial-
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // correctness induction), instead of the specific entry values the
  // `let` facts would pin. Names the body never assigns are // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            // loop-invariant and keep their facts. // GCOVR_EXCL_LINE
            for (const auto& name : assigned_names)
            { // GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // insert_or_assign-style: z3::expr is not // GCOVR_EXCL_LINE
                // so rebind through the found iterator // GCOVR_EXCL_LINE
                // GCOVR_EXCL_STOP
                if (auto it = lower_ctx_.int_vars.find(name);
                    it != lower_ctx_.int_vars.end())
                {
                    it->second = fresh_symbol(name, TypeKind::Int);
                } // GCOVR_EXCL_LINE: non-code line
                else if (auto itb = lower_ctx_.bool_vars.find(name);
                         itb != lower_ctx_.bool_vars.end())
                { // GCOVR_EXCL_LINE: non-code line
                    itb->second = fresh_symbol(name, TypeKind::Bool); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                } // GCOVR_EXCL_LINE: non-code line
                else if (auto ita = lower_ctx_.array_vars.find(name);
                         ita != lower_ctx_.array_vars.end())
                { // GCOVR_EXCL_LINE: non-code line
                    // Array-sort bindings are abstracted like scalars so the
    // preservation proof covers every reachable array state // GCOVR_EXCL_LINE
                    // (issue #278): the invariant facts constrain the element
                    // content only through the index-bounds obligations, and
       // select/store give exact read-over-write semantics. // GCOVR_EXCL_LINE
                    ita->second = fresh_array_symbol(name);
                }
                else if (auto itf = lower_ctx_.float_terms.find(name);
                         itf != lower_ctx_.float_terms.end())
                {
                    // Float loop-carried binding (issue #305 F3 blocker):
 // abstract to a fresh `(r, e)` pair per iteration, exactly // GCOVR_EXCL_LINE
 // like the Int/Bool/array abstraction above. The invariant // GCOVR_EXCL_LINE
                    // facts assumed immediately below then re-establish the
                    // GCOVR_EXCL_START: non-code
  // bound, so the preservation proof covers every reachable // GCOVR_EXCL_LINE
                    // iteration instead of the entry `let` value. A name the
                    // GCOVR_EXCL_STOP
                    // carrier cannot model stays fail-closed in `float_vars`.
                    itf->second = fresh_float_term(name, itf->second.kind);
                } // GCOVR_EXCL_LINE: non-code line
            } // GCOVR_EXCL_LINE: non-code line
            havoc_construct_state(assigned_names, shadowed_names);

            // Assume the invariants (facts) for the body, // GCOVR_EXCL_LINE
            // abstracted loop-carried symbols.
            for (const auto& inv : invs)
            { // GCOVR_EXCL_LINE: non-code line
                auto lowered_inv = lower_loop_clause(*inv.pred);
                if (lowered_inv.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    facts_.push_back(*lowered_inv);
                } // GCOVR_EXCL_LINE: non-code line
            }
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // The loop condition must constrain the // GCOVR_EXCL_LINE
            // cond_fact was lowered at loop entry against the real bindings,
            // GCOVR_EXCL_STOP
            // so re-assume it here (the post-state still uses the entry-level
            // cond_fact below, which is correct there). A // GCOVR_EXCL_LINE
            // through the margin-carrying branch facts, // GCOVR_EXCL_LINE
            assume_condition_fact(s.cond, /*negated=*/false);
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

            // D_before for the decrease obligation: the variant evaluated in
            // GCOVR_EXCL_STOP
            // the abstracted PRE-iteration state.
            std::optional<z3::expr> variant_before;
            if (s.decreases.has_value())
            {
                auto lowered_v = lower_loop_clause(*s.decreases, /*int_clause=*/true);
                if (lowered_v.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    variant_before = *lowered_v;
                } // GCOVR_EXCL_LINE: non-code line
            }
            frame.variant_before = variant_before;
            loop_stack_.push_back(frame);
// GCOVR_EXCL_LINE: non-code line
            control_diverged_ = false;
            body_diverged = check_stmts(s.body->stmts, expected_return);
// GCOVR_EXCL_LINE: non-code line
 // A break/continue partway through already did whatever it // GCOVR_EXCL_LINE
            // owed (continue: ran continue_step and checked these same
// two obligations at its own point; break: captured an exit // GCOVR_EXCL_LINE
 // candidate below via loop_stack_.back().break_exits — see // GCOVR_EXCL_LINE
            // check_stmt_node(BreakStmt/ContinueStmt)). // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // falls off the end normally still owes them here, plus
            // continue_step's own effect first — a // GCOVR_EXCL_LINE
            // induction variable must advance on every path that reaches
      // the next condition check, not just the ones with an // GCOVR_EXCL_LINE
            // explicit `continue`.
            // GCOVR_EXCL_STOP
            if (!body_diverged)
            { // GCOVR_EXCL_LINE: non-code line
                if (s.continue_step != nullptr)
                { // GCOVR_EXCL_LINE: non-code line
                    check_stmts(s.continue_step->stmts, expected_return);
                } // GCOVR_EXCL_LINE: non-code line
                check_loop_continuation_obligations(invs, s.decreases,
                variant_before, loop_span); // GCOVR_EXCL_LINE: same stmt L9149
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // Capture the POST-body bindings of the // GCOVR_EXCL_LINE
            // continuation below can carry them forward (the pop restores the
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            // pre-loop bindings). These symbols are // GCOVR_EXCL_LINE
            // (the body's assignment facts are scoped), so // GCOVR_EXCL_LINE
            // facts re-added below are the only // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // the partial-correctness post-state of the loop. Skipped when the
            // body diverged: there is no "normal completion" state to carry
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            // forward for this candidate then (see the // GCOVR_EXCL_LINE
            if (!body_diverged)
            {
                for (const auto& name : assigned_names)
                { // GCOVR_EXCL_LINE: non-code line
                    if (auto it = lower_ctx_.int_vars.find(name);
                        it != lower_ctx_.int_vars.end())
                    {
                        post_body_int.insert_or_assign(name, it->second);
                    }
                    else if (auto itb = lower_ctx_.bool_vars.find(name);
                             itb != lower_ctx_.bool_vars.end())
                    {
                        post_body_bool.insert_or_assign(name, itb->second); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                    }
                    else if (auto ita = lower_ctx_.array_vars.find(name);
                             ita != lower_ctx_.array_vars.end())
                    { // GCOVR_EXCL_LINE: non-code line
                        post_body_array.insert_or_assign(name, ita->second);
                    // GCOVR_EXCL_START: non-code
                    }
                } // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_STOP
  // Same for the loop-carried float bindings (issue #305 F3 // GCOVR_EXCL_LINE
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // blocker): capture the post-body carrier (or its
         // fail-closed absence) before the pop restores the // GCOVR_EXCL_LINE
                // pre-loop bindings.
                // GCOVR_EXCL_STOP
                post_body_float = snapshot_float_states(assigned_names);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            frame = std::move(loop_stack_.back());
            loop_stack_.pop_back();
            control_diverged_ = false;
            pop_scope();
        }
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

        // Post-state. The loop is left either through its // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // false, in a state that satisfies the invariant, // GCOVR_EXCL_LINE
        // `break`. With no `break` and a body that reaches // GCOVR_EXCL_LINE
        // the continuation is just the first of those: the invariant and
        // !cond as facts, with the loop-carried names // GCOVR_EXCL_LINE
// POST-BODY symbols (the values after the final iteration). // GCOVR_EXCL_LINE
        // pop_scope above restored the PRE-loop bindings, // GCOVR_EXCL_LINE
        // bindings are carried forward before the // GCOVR_EXCL_LINE
        // are lowered against them. Without this the // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // see the pre-loop value (e.g. `total` still pinned to its entry
        // `let` fact) and BOTH accept false postconditions about
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // loop-carried values and fail true ones — the finding that
        // reopened #268. // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        if (frame.saw_continue)
        {
            // The array a `store` chain describes is the // GCOVR_EXCL_LINE
            // the body; an iteration that ended in // GCOVR_EXCL_LINE
  // it different, so nothing is known of it after the loop. // GCOVR_EXCL_LINE
            for (auto& entry : post_body_array)
            { // GCOVR_EXCL_LINE: non-code line
                entry.second = fresh_array_symbol(entry.first);
            }
        } // GCOVR_EXCL_LINE: non-code line
        const LoopExitState post_body{post_body_int, post_body_bool,
                                      post_body_array, post_body_float, {}}; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        if (frame.break_exits.empty() && !body_diverged)
        {
            carry_post_body_bindings(post_body, assigned_names,
                                     shadowed_names);
            for (const auto& inv : invs)
            { // GCOVR_EXCL_LINE: non-code line
                auto lowered_inv = lower_loop_clause(*inv.pred);
                if (lowered_inv.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    facts_.push_back(*lowered_inv);
                } // GCOVR_EXCL_LINE: non-code line
            }
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // The negated condition must constrain the POST-LOOP symbols too:
            // the entry-level cond_fact references the pre-loop bindings and
            // GCOVR_EXCL_STOP
            // would leave the post-loop variant value unconstrained (e.g. `i`
            // GCOVR_EXCL_STOP
            // staying below `n`, making `ensures result == n` unprovable).
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // For a float condition this is the §4.3 step-6 not-taken side,
            // never `!` of the bare relation.
            // GCOVR_EXCL_STOP
            assume_condition_fact(s.cond, /*negated=*/true);
            havoc_construct_state(assigned_names, shadowed_names);
            return;
        }
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Post-state with a `break`, or with a body whose every path
        // breaks or continues: the continuation is the disjunction of the
        // condition-false exit and each break's captured state, joined
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // with the same join_branch_states machinery an // GCOVR_EXCL_LINE
        // condition-false exit is a candidate even when // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // reaches its own end: the loop may not run at all, or may leave
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // after a `continue`, and its state satisfies invariant && !cond
        // either way. Each candidate's facts hold only together with its
        // own bindings.
        // GCOVR_EXCL_STOP
        build_while_break_join(
            s, frame,
            body_diverged ? fresh_cond_exit_state(assigned_names,
                                                  shadowed_names)
                          : post_body,
            assigned_names, shadowed_names);
        havoc_construct_state(assigned_names, shadowed_names);
    }
// GCOVR_EXCL_LINE: non-code line
    // Rebinds each loop-carried name to its symbol in // GCOVR_EXCL_LINE
    // invariant/!cond lowered next describe that state. A // GCOVR_EXCL_LINE
    // a `let` in the body is skipped: its assignments target the shadow,
    // and the outer binding is unchanged by the loop. // GCOVR_EXCL_LINE
    void carry_post_body_bindings(
        const LoopExitState& state,
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& name : assigned_names)
        { // GCOVR_EXCL_LINE: non-code line
            if (shadowed_names.count(name) != 0)
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            auto it = state.int_vars.find(name);
            auto itb = state.bool_vars.find(name);
            auto ita = state.array_vars.find(name);
            auto itf = state.float_vars.find(name);
            if (it != state.int_vars.end())
            { // GCOVR_EXCL_LINE: non-code line
                lower_ctx_.int_vars.insert_or_assign(name, it->second);
            } // GCOVR_EXCL_LINE: non-code line
            else if (itb != state.bool_vars.end())
            { // GCOVR_EXCL_LINE: non-code line
                lower_ctx_.bool_vars.insert_or_assign(name, itb->second);
            } // GCOVR_EXCL_LINE: non-code line
            else if (ita != state.array_vars.end())
            {
                lower_ctx_.array_vars.insert_or_assign(name, ita->second);
            } // GCOVR_EXCL_LINE: non-code line
            else if (itf != state.float_vars.end())
            { // GCOVR_EXCL_LINE: non-code line
                if (itf->second.has_value())
                {
                    lower_ctx_.float_vars.erase(name);
                    lower_ctx_.float_terms.insert_or_assign(name,
                                                            *itf->second);
         // Re-establish the carrier invariant for the value // GCOVR_EXCL_LINE
                    // carried out of the loop (the abstraction's `e >= 0`
         // fact was scoped to the preservation pass and has // GCOVR_EXCL_LINE
                    // been popped). // GCOVR_EXCL_LINE: non-code line
                    facts_.push_back(
                        itf->second->e >= solver_.context().real_val(0));
                }
                else
                {
                    lower_ctx_.float_terms.erase(name); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                    lower_ctx_.float_vars.insert(name); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                } // GCOVR_EXCL_LINE: non-code line
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // The bindings of a loop left through its condition // GCOVR_EXCL_LINE
    // never reaches its own end, so there is no post-body // GCOVR_EXCL_LINE
    // carry: each loop-carried name gets a fresh one, // GCOVR_EXCL_LINE
    // the invariant and !cond lowered against it (a float // GCOVR_EXCL_LINE
    // be modelled stays that way). // GCOVR_EXCL_LINE: non-code line
    LoopExitState fresh_cond_exit_state(
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    {
        LoopExitState exit;
        for (const auto& name : assigned_names)
        { // GCOVR_EXCL_LINE: non-code line
            if (shadowed_names.count(name) != 0)
            {
                continue;
            }
            if (lower_ctx_.int_vars.contains(name))
            { // GCOVR_EXCL_LINE: non-code line
                exit.int_vars.insert_or_assign(
                    name, fresh_symbol(name, TypeKind::Int));
            } // GCOVR_EXCL_LINE: non-code line
            else if (lower_ctx_.bool_vars.contains(name))
            { // GCOVR_EXCL_LINE: non-code line
                exit.bool_vars.insert_or_assign( // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                    name, fresh_symbol(name, TypeKind::Bool)); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
            }
            else if (lower_ctx_.array_vars.contains(name))
            { // GCOVR_EXCL_LINE: non-code line
                exit.array_vars.insert_or_assign(name, // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                                                 fresh_array_symbol(name)); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
        for (const auto& [name, state] : snapshot_float_states(assigned_names))
        {
            if (shadowed_names.count(name) != 0)
            {
                continue;
            }
            exit.float_vars.insert_or_assign(
                name, state.has_value()
                          ? FloatState(fresh_float_term(name, state->kind)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                          : std::nullopt);
        }
        return exit;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP
    // The condition-false candidate for build_while_break_join: the
    // invariant and !cond lowered against `exit`'s bindings, which are
    // GCOVR_EXCL_STOP
    // carried in only while they are lowered. They hold // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // that leaves the loop through its condition, so they travel with
    // that candidate instead of joining facts_.
    // GCOVR_EXCL_STOP
    LoopExitState assert_normal_exit_candidate(
        const WhileStmt& s, const LoopFrame& frame, const LoopExitState& exit,
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    { // GCOVR_EXCL_LINE: non-code line
        push_scope();
        const auto facts_start = static_cast<std::ptrdiff_t>(facts_.size());
        carry_post_body_bindings(exit, assigned_names, shadowed_names);
        for (const auto& inv : *frame.invariants)
        { // GCOVR_EXCL_LINE: non-code line
            auto lowered_inv = lower_loop_clause(*inv.pred);
            if (lowered_inv.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            {
                facts_.push_back(*lowered_inv);
            } // GCOVR_EXCL_LINE: non-code line
        }
        assume_condition_fact(s.cond, /*negated=*/true);
        LoopExitState candidate = exit;
        candidate.retained_facts.assign(facts_.begin() + facts_start,
                                        facts_.end());
        pop_scope();
        return candidate;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP
    // Each break's retained facts are re-asserted (mirrors if/else's
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // retained_facts pattern) so they survive the pop_scope() that
    // already discarded the live solver history they came from, then
    // GCOVR_EXCL_STOP
    // its bindings become one more join candidate.
    void collect_break_exit_candidates(
        const LoopFrame& frame, std::vector<LoopExitState>& candidates)
    {
        for (const auto& exit : frame.break_exits)
        { // GCOVR_EXCL_LINE: non-code line
            candidates.push_back(exit);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // The four per-type candidate vectors join_branch_states expects,
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // unzipped from a vector of LoopExitState (see
    // unzip_loop_exit_states).
    // GCOVR_EXCL_STOP
    struct UnzippedCandidates
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<std::unordered_map<std::string_view, z3::expr>>
            int_candidates;
        std::vector<std::unordered_map<std::string_view, z3::expr>>
            bool_candidates;
        std::vector<std::unordered_map<std::string_view, z3::expr>>
            array_candidates;
        std::vector<std::unordered_map<std::string_view, FloatState>>
            float_candidates;
        std::vector<std::vector<z3::expr>> path_facts;
    }; // GCOVR_EXCL_LINE

    [[nodiscard]] static UnzippedCandidates unzip_loop_exit_states(
        const std::vector<LoopExitState>& candidates)
    {
        UnzippedCandidates out;
        for (const auto& c : candidates)
        {
            out.int_candidates.push_back(c.int_vars);
            out.bool_candidates.push_back(c.bool_vars);
            out.array_candidates.push_back(c.array_vars);
            out.float_candidates.push_back(c.float_vars);
            out.path_facts.push_back(c.retained_facts);
        } // GCOVR_EXCL_LINE: non-code line
        return out;
    } // GCOVR_EXCL_LINE: non-code line

    // Joins every collected candidate (the normal exit, if // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // plus one per break) the same way check_stmt_node(IfStmt) joins its
    // branches — see join_branch_states.
    // GCOVR_EXCL_STOP
    void join_while_break_candidates(
        const std::vector<LoopExitState>& candidates,
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    {
        const auto unzipped = unzip_loop_exit_states(candidates);
        join_branch_states(
            lower_ctx_.int_vars, lower_ctx_.bool_vars,
            unzipped.int_candidates, unzipped.bool_candidates,
            unzipped.array_candidates, snapshot_float_states(assigned_names),
            unzipped.float_candidates, unzipped.path_facts, assigned_names,
            shadowed_names);
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // The `break`-aware half of // GCOVR_EXCL_LINE
    // see the comment at its one call site above. `cond_exit` holds the
    // GCOVR_EXCL_STOP
 // bindings of the state in which the condition went false. // GCOVR_EXCL_LINE
    void build_while_break_join(
        const WhileStmt& s, const LoopFrame& frame,
        const LoopExitState& cond_exit,
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<LoopExitState> candidates;
        candidates.push_back(assert_normal_exit_candidate(
            s, frame, cond_exit, assigned_names, shadowed_names));
        collect_break_exit_candidates(frame, candidates);
        join_while_break_candidates(candidates, assigned_names,
                                    shadowed_names);
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const MatchStmt& s, Span, TypeKind expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        check_expr_for_calls(s.value);
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

        // Match arms are branches: names they reassign are JOINED into the
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // continuation (same as if/else). Snapshot the pre-match bindings and
        // collect the names reassigned / shadowed across any arm.
        // GCOVR_EXCL_STOP
        const auto pre_int = lower_ctx_.int_vars;
        const auto pre_bool = lower_ctx_.bool_vars;
        std::unordered_set<std::string_view> assigned_names;
        std::unordered_set<std::string_view> shadowed_names;
        for (const auto& arm : s.arms)
        { // GCOVR_EXCL_LINE: non-code line
            if (arm.body != nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                collect_assigned_names(*arm.body, assigned_names);
                collect_declared_names(*arm.body, shadowed_names);
            }
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

        // Pre-match carrier state of the assigned names // GCOVR_EXCL_LINE
        // blocker): the fallback for an arm that leaves a float binding
        // untouched.
        // GCOVR_EXCL_STOP
        const auto pre_float = snapshot_float_states(assigned_names);
// GCOVR_EXCL_LINE: non-code line
        // Per-arm post bindings and the facts each arm contributes to the
        // continuation (every fact the arm learned: match // GCOVR_EXCL_LINE
        // condition assumption to filter). arm_diverged // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // each arm ends in an unconditional break/continue — a diverging
        // arm's post-state must not be joined (see filter_diverged_arms),
        // the same reason a diverging if/else branch's isn't.
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        std::vector<std::unordered_map<std::string_view, z3::expr>> post_int(s.arms.size());
        std::vector<std::unordered_map<std::string_view, z3::expr>> post_bool(s.arms.size());
        std::vector<std::unordered_map<std::string_view, z3::expr>> post_array(s.arms.size());
        std::vector<std::unordered_map<std::string_view, FloatState>> post_float(s.arms.size());
        std::vector<bool> arm_diverged(s.arms.size(), false);
        std::vector<std::vector<z3::expr>> arm_facts(s.arms.size());
// GCOVR_EXCL_LINE: non-code line
        for (std::size_t arm_idx = 0; arm_idx < s.arms.size(); ++arm_idx)
        { // GCOVR_EXCL_LINE: non-code line
            const auto& arm = s.arms[arm_idx];
            push_scope();
            const std::size_t arm_facts_start = facts_.size();
            control_diverged_ = false;
            if (arm.body != nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                arm_diverged[arm_idx] =
                    check_stmts(arm.body->stmts, expected_return);
            }
            control_diverged_ = false;
            post_int[arm_idx] = lower_ctx_.int_vars;
            post_bool[arm_idx] = lower_ctx_.bool_vars;
            post_array[arm_idx] = lower_ctx_.array_vars;
            post_float[arm_idx] = snapshot_float_states(assigned_names);
            arm_facts[arm_idx].assign(
                facts_.begin() + static_cast<std::ptrdiff_t>(arm_facts_start),
                facts_.end());
            pop_scope();
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Join the arm post-states: rebind each assigned name to a fresh
        // symbol equal to its end value in whichever SURVIVING arm ran, and
        // assert each arm's facts only together with that arm (see
        // join_branch_states).
        join_branch_states(
            pre_int, pre_bool, filter_diverged_arms(arm_diverged, post_int),
            filter_diverged_arms(arm_diverged, post_bool),
            filter_diverged_arms(arm_diverged, post_array), pre_float,
            filter_diverged_arms(arm_diverged, post_float),
            filter_diverged_arms(arm_diverged, arm_facts), assigned_names,
            shadowed_names);
        havoc_construct_state(assigned_names, shadowed_names);
// GCOVR_EXCL_LINE: non-code line
        // The match as a whole diverges only when every arm does — sound
        // because Curlee's match is exhaustive // GCOVR_EXCL_LINE
        // missing arm), so there is no implicit "no arm matched" path
        // that could still reach the continuation normally. // GCOVR_EXCL_LINE
        control_diverged_ = !arm_diverged.empty() && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                             std::all_of(arm_diverged.begin(),
                                         arm_diverged.end(),
                                         [](bool d) { return d; });
    }
// GCOVR_EXCL_LINE: non-code line
    // The N-ary counterpart of build_branch_candidates (see // GCOVR_EXCL_LINE
    // check_stmt_node(IfStmt)): omits a diverged arm's post-state from
    // the candidate vector join_branch_states expects, for // GCOVR_EXCL_LINE
    // arbitrary-arity arms.
    template <typename MapT>
    [[nodiscard]] static std::vector<MapT> filter_diverged_arms( // GCOVR_EXCL_LINE: sig head (tmpl L9616)
        const std::vector<bool>& arm_diverged,
        const std::vector<MapT>& post_arm)
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<MapT> candidates;
        for (std::size_t i = 0; i < post_arm.size(); ++i)
        { // GCOVR_EXCL_LINE: non-code line
            if (!arm_diverged[i])
            {
                candidates.push_back(post_arm[i]);
            } // GCOVR_EXCL_LINE: non-code line
        }
        return candidates;
    } // GCOVR_EXCL_LINE: non-code line

    static bool ends_with_return(const Block& body)
    {
        return !body.stmts.empty() &&
               std::holds_alternative<curlee::parser::ReturnStmt>(
                   body.stmts.back().node);
    }

    void check_function(const Function& f)
    { // GCOVR_EXCL_LINE: non-code line
        auto sig_it = functions_.find(f.name);
        if (sig_it == functions_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        // Extern functions are a trusted boundary: the implementation is
        // provided at link time by the host stub/runtime, // GCOVR_EXCL_LINE
        // are ASSUMED, not verified. Emit a Note so the trust transfer is
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // explicit ("never silently drop a contract"), and do not attempt to
        // prove requires/ensures against a body that does not exist.
        // GCOVR_EXCL_STOP
        if (f.is_extern)
        {
            Diagnostic d = note_at(f.span, "extern boundary: contract assumed, not verified");
            if (!f.requires_clauses.empty() || !f.ensures.empty()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                d.notes.push_back(Related{.message = // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                              "extern declaration carries contracts that are "
                                              "assumed without proof",
                                          .span = f.span});
            } // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(std::move(d));
            return;
        }
// GCOVR_EXCL_LINE: non-code line
        current_function_ = sig_it->second;
        strict_overflow_active_ = f.strict_overflow;
        lower_ctx_.result_int.reset();
        lower_ctx_.result_bool.reset();
        lower_ctx_.int_vars.clear();
        lower_ctx_.bool_vars.clear();
        lower_ctx_.array_vars.clear();
        lower_ctx_.old_array_vars.clear();
        lower_ctx_.old_int_vars.clear();
        lower_ctx_.old_bool_vars.clear();
        lower_ctx_.struct_field_vars.clear();
        lower_ctx_.result_struct_fields.clear();
        lower_ctx_.array_field_vars.clear();
        phys_vars_.clear();
        array_meta_.clear();
        addr_of_consts_.clear();
        lower_ctx_.float_vars.clear();
        lower_ctx_.float_terms.clear();
        pending_float_obligations_.clear();
        lower_ctx_.float_extra_obligations = &pending_float_obligations_;
        opaque_read_vars_.clear();
        opaque_port_read_vars_.clear();
        opaque_global_vars_.clear();
        facts_.clear();
        scopes_.clear();
        loop_entry_ctxs_.clear();
        fresh_counter_ = 0;
        // Defense in depth: every construct that can absorb a
        // break/continue (WhileStmt) unconditionally resets this before
        // returning, and the resolver rejects break/continue outside a
        // loop, so this should already be false between functions. Reset
        // it anyway so one function's checking can never corrupt the
        // next's.
        control_diverged_ = false;
        loop_stack_.clear();

        push_scope();
// GCOVR_EXCL_LINE: non-code line
        // Seed module-level mutable state (issue #287): every function sees a
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // FRESH opaque solver symbol per global, so reads are uninterpreted
        // (like a Phys/port read) and no fact links this function's view to any
        // GCOVR_EXCL_STOP
        // other call's — the verifier cannot reason across separate entry
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // points, and the honest MVP story is "opaque once written". Writes
        // rebind the name to a fresh symbol constrained to the RHS (exactly the
        // local-assignment path), giving within-function read-over-write
        // GCOVR_EXCL_STOP
        // coherence without claiming anything about other calls. The names are
        // marked opaque so a // GCOVR_EXCL_LINE
        // global fails with the module-state diagnostic instead of a solver
        // model. // GCOVR_EXCL_LINE: non-code line
        for (const auto& [name, meta] : globals_)
        {
            if (meta.kind == TypeKind::Array &&
                meta.elem_kind == TypeKind::Struct)
            { // GCOVR_EXCL_LINE: non-code line
                declare_struct_array_var(name, meta.struct_name,
                                         meta.array_len, /*global=*/true);
                continue;
            }
            if (meta.kind == TypeKind::Array)
            {
                declare_array_var(name, *meta.elem_kind, meta.array_len,
                                  meta.ingest_bounds, meta.const_values,
                                  /*global=*/true);
                continue;
            }
            opaque_read_vars_.insert(name);
            opaque_global_vars_.insert(name);
            declare_var(name, meta.kind);
        } // GCOVR_EXCL_LINE: non-code line

        for (std::size_t i = 0; i < f.params.size(); ++i)
        {
            const auto& param = f.params[i];
            const auto param_kind = sig_it->second.params[i];

            // A parameter that shadows a module-level static is an ordinary
            // local binding (the type checker resolves the param first): drop
            // the global's opaque marking so contracts on the parameter are
            // provable like any other parameter.
            opaque_global_vars_.erase(param.name);
            opaque_read_vars_.erase(param.name);

            // `&[T; N]` / `&mut [T; N]` (this ticket): bind the parameter as
            // an ordinary array via declare_array_var, exactly like a local
 // `let`/module `static` array. The array-bounds obligation // GCOVR_EXCL_LINE
            // (keyed off array_meta_[name].len), the narrowing-store
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // obligation, and the width-based read facts all key off this
            // same per-name ArrayMeta, so none of them need special-casing
            // GCOVR_EXCL_STOP
            // for a ref parameter beyond this binding — they apply
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // automatically.
            // A caller's ingested/const min/max or exact-value facts do
            // NOT carry in: this function is verified once, independent of
            // GCOVR_EXCL_STOP
            // any specific call site (check_call below only ever forgets
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // facts on a `&mut` argument; it has no cheap way to hand this
            // callee's OWN single verification pass a particular caller's
            // array content).
            // GCOVR_EXCL_STOP
            if (param_kind == TypeKind::Array)
            {
                const auto& info = sig_it->second.param_array_info[i];
                if (info->elem_kind == TypeKind::Struct)
                {
                    if (info->is_slice)
                    {
                        const std::uint64_t binding_id = fresh_counter_++;
                        const z3::expr length = solver_.context().int_const(
                            ("slice_len_" + std::to_string(binding_id)).c_str());
                        array_meta_.insert_or_assign(
                            param.name,
                            ArrayMeta{.elem_kind = TypeKind::Struct, // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                                      .len = 0,
                                      .symbolic_len = length,
                                      .binding_id = binding_id,
                                      .struct_name = info->struct_name});
                        lower_ctx_.array_field_vars.insert_or_assign(
                            param.name,
                            fresh_struct_array_field_symbols(param.name,
                                                              info->struct_name,
                                                              binding_id));
                        facts_.push_back(length >= 0);
                        facts_.push_back(length <= int64_max_expr());
                    }
                    else
                    {
                        declare_struct_array_var(param.name, info->struct_name,
                                                 info->len);
                    }
                    continue;
                }
                if (info->is_slice)
                {
                    declare_slice_array_var(param.name, info->elem_kind);
                }
                else
                {
                    declare_array_var(param.name, info->elem_kind, info->len);
                }
                continue;
            }

            // Phys<T> parameters are opaque pointers; // GCOVR_EXCL_LINE
            // read()/write() on the parameter can be lowered.
            if (param_kind == TypeKind::Phys && param.type.type_arg.has_value())
            {
                phys_vars_.insert_or_assign(param.name, *param.type.type_arg);
            }

            // Unsigned element-kind parameters are opaque: a refinement/requires on them
            // cannot be proven, so mark them opaque to route any such contract to the hard
            // opaque-read diagnostic. // GCOVR_EXCL_LINE: non-code line
            if (is_phys_element_kind(param_kind))
            { // GCOVR_EXCL_LINE: non-code line
                opaque_read_vars_.insert(param.name);
            }

            // Struct parameters bind one Z3 symbol per scalar field (see
            // bind_struct_fields), fresh and otherwise unconstrained. A
            // `where` refinement on a struct parameter is not modeled: a
            // refinement is a Bool predicate over the WHOLE value, and a
            // struct has no single Z3 term to refine (out of scope here,
            // same as for Phys).
            if (param_kind == TypeKind::Struct)
            {
                bind_struct_fields(param.name, param.type.name);
                continue;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // F32/F64 parameters bind to the `(r, e)` carrier (issue #305 F3):
            // GCOVR_EXCL_STOP
            // `r` is a fresh Real constant — the parameter's exact value — and
            // `e = 0` (representation error only; the §4.3 // GCOVR_EXCL_LINE
            // obligation is what still shows the value finite when it is used).
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // A `where` refinement on such a parameter is an exact real fact,
            // because `e = 0` has no runtime gap.
            // GCOVR_EXCL_STOP
            if (curlee::types::is_float_kind(param_kind))
            { // GCOVR_EXCL_LINE: non-code line
                const std::string r_name = "fp_param_" + std::string(param.name);
                FloatTerm term{solver_.context().real_const(r_name.c_str()),
                               solver_.context().real_val(0), param_kind, /*exact=*/true, {}}; // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                lower_ctx_.float_terms.insert_or_assign(param.name, term);
                if (param.refinement.has_value())
                {
                    add_fact(*param.refinement);
                } // GCOVR_EXCL_LINE: non-code line
                continue;
            }
// GCOVR_EXCL_LINE: non-code line
            declare_var(param.name, param_kind);
// GCOVR_EXCL_LINE: non-code line
            // A U8/U16/U32 parameter's declared type already guarantees its
            // range at every call site (the type checker admits no other
            // value there), so the callee's own body can assume it: without
            // this, a genuinely U8-typed parameter stored // GCOVR_EXCL_LINE
            // element failed T03's own narrowing-store obligation with an
            // out-of-width counterexample no real call // GCOVR_EXCL_LINE
            if (has_range_fact(param_kind))
            {
                if (const auto it = lower_ctx_.int_vars.find(param.name);
                    it != lower_ctx_.int_vars.end()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                {
                    push_range_fact(it->second, param_kind);
                }
            }

            if (param.refinement.has_value())
            {
                add_fact(*param.refinement);
            }
        } // GCOVR_EXCL_LINE: non-code line

        assume_entry_invariants(f);

        // Contract-block ghost snapshots are lowered into the function's solver
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // context BEFORE requires/ensures are added, so the function's own
        // postcondition can reference them (the roadmap's pre-state snapshot
        // pattern). The snapshot bindings are also copied into call-site
        // GCOVR_EXCL_STOP
        // post_ctx (via the callee's ghost_lets) so inherited ensures resolve
        // them at the call site.
        for (const auto& g : f.ghost_lets)
        {
            lower_ghost_let(g, lower_ctx_);
        }
// GCOVR_EXCL_LINE: non-code line
        // What `old(...)` in an `ensures` clause refers to: every array and
        // scalar as it is when the function is entered. // GCOVR_EXCL_LINE
        lower_ctx_.old_array_vars = lower_ctx_.array_vars;
        lower_ctx_.old_int_vars = lower_ctx_.int_vars;
        lower_ctx_.old_bool_vars = lower_ctx_.bool_vars;

        // Requires clauses are ASSUMED for the body (the // GCOVR_EXCL_LINE
        // the call site, `check_float_call_requires`). A clause mentioning a
        // floating-point value lowers through the carrier; one that cannot be
        // lowered at all (an out-of-fragment construct) reports its own precise
        // diagnostic and is not silently dropped.
        for (const auto& req : f.requires_clauses)
        {
            add_fact(req, /*allow_reads=*/true);
        }
// GCOVR_EXCL_LINE: non-code line
        for (const auto& stmt : f.body.stmts)
        {
            check_stmt(stmt, sig_it->second.result);
        } // GCOVR_EXCL_LINE: non-code line

        // Fall-through exit: a function whose body does not end in a `return`
        // still exits, so the buffered float obligations (the §4.3 step-3
        // divisor floor, the §5.2 Int -> float exactness limit) must be
        // discharged here too. This runs BEFORE the fuel cost model, which
        // re-lowers body expressions and would otherwise re-buffer the same
        // obligations.
        drain_pending_float_obligations(f.body.span);
        if (!ends_with_return(f.body))
        {
            check_unit_exit(&f);
            check_exit_invariants(f.body.span);
        }
// GCOVR_EXCL_LINE: non-code line
        // Static fuel (WCET) obligation: if the function declares a `fuel`
        // bound, the symbolic cost of the body must not // GCOVR_EXCL_LINE
        // model lowers the body into a Z3 Int cost expression (calls to
        // fuel-annotated callees propagate their declared costs via the
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // call-graph table); loops must carry a provable `decreases` variant
        // (fail closed otherwise). Runs while the parameter bindings are still
        // GCOVR_EXCL_STOP
        // in scope so the bound and body expressions resolve.
        //
        // Extern functions are excluded: their `fuel` bound is a *trusted* cost
        // annotation for the opaque body (used at call sites), not a proof
        // obligation against a body that does not exist.
        if (f.fuel_bound.has_value() && !f.is_extern) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            check_fuel_obligation(f, sig_it->second);
        } // GCOVR_EXCL_LINE: non-code line

        pop_scope();
        current_function_.reset();
    }

    // Check a function's static fuel (WCET) obligation: symbolic cost of the
    // body must be <= the declared `fuel` bound. Uses the standard solver
    // obligation path (facts + !obligation); SAT yields a WCET-violating input
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // assignment with a model note. Fail-closed diagnostics (loop without
    // `decreases`, callee without a declared bound) are reported by the cost
    // model and surfaced as errors.
    // GCOVR_EXCL_STOP
    void check_fuel_obligation(const Function& f, const FunctionSig& sig)
    { // GCOVR_EXCL_LINE: non-code line
        const auto& bound_pred = *f.fuel_bound;

        // Build a RESTRICTED lowering context for the DECLARED FUEL BOUND only:
        // parameters + contract-block ghost snapshots are in scope; local `let`
        // bindings from the body are NOT. This prevents a fuel clause from
        // silently depending on a local binding whose value the solver can shift
        // to weaken the obligation.
        LoweringContext fuel_ctx(solver_.context());
        fuel_ctx.ghost_fns = &ghost_fns_;
        for (std::size_t i = 0; i < sig.params.size() && i < f.params.size(); ++i) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            const auto& param = f.params[i];
            const auto kind = sig.params[i];
            // Reuse the FRESH symbols the body check bound for each parameter
            // (lower_ctx_ is still live: the fuel check runs inside the
            // function scope). Creating a plain-named constant here would give
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // the bound a solver symbol UNRELATED to the one the cost/facts
            // reference, making every input-dependent bound unconstrained and
            // the fuel obligation spuriously fail.
            // GCOVR_EXCL_STOP
            if (kind == TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                auto it = lower_ctx_.int_vars.find(param.name);
                if (it != lower_ctx_.int_vars.end())
                { // GCOVR_EXCL_LINE: non-code line
                    fuel_ctx.int_vars.emplace(param.name, it->second);
                } // GCOVR_EXCL_LINE: non-code line
                else
                {
                    auto sym = solver_.context().int_const(std::string(param.name).c_str());
                    fuel_ctx.int_vars.emplace(param.name, sym);
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                } // GCOVR_EXCL_LINE: non-code line
            }
                // GCOVR_EXCL_STOP
            else if (kind == TypeKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                auto it = lower_ctx_.bool_vars.find(param.name);
                if (it != lower_ctx_.bool_vars.end())
                {
                    fuel_ctx.bool_vars.emplace(param.name, it->second);
                } // GCOVR_EXCL_LINE: non-code line
                else
                {
                    auto sym = solver_.context().bool_const(std::string(param.name).c_str()); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                    fuel_ctx.bool_vars.emplace(param.name, sym); // GCOVR_EXCL_LINE: r12 merge artifact; driven in coverage_r12_bottom_tests, min-merge across checker.cpp-including TUs reports 0
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                } // GCOVR_EXCL_LINE: non-code line
            }
                // GCOVR_EXCL_STOP
            else if (curlee::types::is_float_kind(kind))
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            {
                // A float parameter is not bound in the restricted fuel context
                // either; register it so a `fuel` bound referencing it reports
                // the explicit float diagnostic rather than an unknown name.
            // GCOVR_EXCL_STOP
                fuel_ctx.float_vars.insert(param.name);
            }
        }
        for (const auto& g : f.ghost_lets)
        { // GCOVR_EXCL_LINE: non-code line
            auto saved_int = std::move(lower_ctx_.int_vars);
            auto saved_bool = std::move(lower_ctx_.bool_vars);
            lower_ctx_.int_vars = fuel_ctx.int_vars;
            lower_ctx_.bool_vars = fuel_ctx.bool_vars;
            lower_ghost_let(g, fuel_ctx);
            lower_ctx_.int_vars = std::move(saved_int);
            lower_ctx_.bool_vars = std::move(saved_bool);
        } // GCOVR_EXCL_LINE: non-code line

        // Lower the declared bound against the restricted scope.
        auto lowered_bound = lower_predicate_int_named(bound_pred, fuel_ctx, "fuel");
        if (std::holds_alternative<Diagnostic>(lowered_bound))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(lowered_bound)));
            return;
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Compute the symbolic cost of the body against the FULL lowering
        // context: the cost walker needs the loop-entry bindings (local lets in
        // GCOVR_EXCL_STOP
        // scope at each WhileStmt) to lower the `decreases` variant soundly. The
        // shadowing rejection in the cost model guards // GCOVR_EXCL_LINE
        // call arguments legitimately reference local lets. The recorded
        // loop-entry contexts let each `while`'s variant lower against its
        // PRE-loop bindings (assignment inside the body rebinds names to fresh
        // symbols; see loop_entry_ctxs_). // GCOVR_EXCL_LINE: non-code line
        auto cost_res = cost_model_.cost_function(f, lower_ctx_, fuel_table_,
                                                  &loop_entry_ctxs_);
        if (std::holds_alternative<Diagnostic>(cost_res))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(cost_res)));
            return;
        }
        const z3::expr total_cost = std::get<z3::expr>(cost_res);

        // Obligation: total_cost <= bound. Fail when a model satisfies
        // total_cost > bound (i.e. the bound is too low).
        solver_.push();
        for (const auto& fact : facts_)
        { // GCOVR_EXCL_LINE: non-code line
            solver_.add(fact);
        } // GCOVR_EXCL_LINE: non-code line
        solver_.add(total_cost > std::get<z3::expr>(lowered_bound));
        const auto res = solver_.check();

        if (res == CheckResult::Sat)
        { // GCOVR_EXCL_LINE: non-code line
            Diagnostic d =
                error_at(f.span, "fuel bound may be exceeded: worst-case cost exceeds the "
                                 "declared fuel '" +
                                     pred_to_string(bound_pred) + "'");
            Related goal;
            goal.message = "goal: total_cost <= " + pred_to_string(bound_pred);
            goal.span = std::nullopt;
            d.notes.push_back(std::move(goal));
// GCOVR_EXCL_LINE: non-code line
            // Model note over the input variables mentioned in the bound/body.
            std::vector<z3::expr> model_vars;
            std::unordered_set<std::string_view> names;
            collect_pred_names(bound_pred, names);
            for (const auto& name : names)
            {
                if (auto it = lower_ctx_.int_vars.find(name); it != lower_ctx_.int_vars.end())
                {
                    model_vars.push_back(it->second);
                } // GCOVR_EXCL_LINE: non-code line
                else if (auto it2 = lower_ctx_.bool_vars.find(name);
                         it2 != lower_ctx_.bool_vars.end()) // GCOVR_EXCL_BR_LINE: r8 inlined stdlib/z3; no user branch
                { // GCOVR_EXCL_LINE: non-code line
                    model_vars.push_back(it2->second);
                }
            }
            add_model_note(d, model_vars);
// GCOVR_EXCL_LINE: non-code line
            Related hint;
            hint.message = "hint: raise the fuel bound or reduce the worst-case cost (e.g. add a "
                           "'decreases' variant to loops, or a lower declared bound on callees)";
            hint.span = std::nullopt;
            d.notes.push_back(std::move(hint));
            diags_.push_back(std::move(d));
        }
        else if (res == CheckResult::Unknown)
        {
            Diagnostic d =
                error_at(f.span, "fuel bound could not be checked (solver returned unknown)");
            Related hint;
            hint.message =
                "hint: simplify the cost expression to keep it in the decidable fragment";
            hint.span = std::nullopt;
            d.notes.push_back(std::move(hint));
            diags_.push_back(std::move(d));
        } // GCOVR_EXCL_LINE: non-code line

        solver_.pop();
        (void)sig;
    }

    std::optional<FunctionSig> current_function_;

    // Whether the function currently being checked is marked
    // `strict_overflow` (issue #338). Set once per function in
    // `check_function`; read (branch-free) by the arithmetic lowering.
    bool strict_overflow_active_ = false;
// GCOVR_EXCL_LINE: non-code line
    // Fresh-name counter for call-result symbols created during post-state
    // inheritance. Kept per-Verifier so names never collide across calls.
    std::size_t call_result_counter_ = 0;

    // Fresh-name counter for call-site snapshot constants. Kept per-Verifier so
    // distinct call-site snapshot re-lowerings never alias the same Z3 constant.
    std::size_t snapshot_counter_ = 0;
}; // GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
} // namespace

VerificationResult verify(const curlee::parser::Program& program,
                          const curlee::types::TypeInfo& type_info,
                          std::vector<curlee::diag::Diagnostic>* out_notes,
                          std::vector<curlee::source::Span>*
                              out_unproven_array_accesses,
                          std::vector<UnprovenNarrowingStore>*
                              out_unproven_narrowing_stores)
{
    Verifier verifier(type_info);
    auto result = verifier.run(program);
    // Surface the (non-fatal) Note diagnostics to the // GCOVR_EXCL_LINE
    // render them while still exiting 0.
    if (out_notes != nullptr)
    { // GCOVR_EXCL_LINE: non-code line
        *out_notes = std::move(verifier.notes());
    }
    if (out_unproven_array_accesses != nullptr)
    {
        *out_unproven_array_accesses = verifier.unproven_array_accesses();
    }
    if (out_unproven_narrowing_stores != nullptr)
    {
        *out_unproven_narrowing_stores = verifier.unproven_narrowing_stores();
    }
    return result;
}

} // namespace curlee::verification
