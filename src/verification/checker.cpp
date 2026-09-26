// SPDX-License-Identifier: MIT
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

std::string pred_to_string(const curlee::parser::Pred& pred)
{
    return std::visit(
        [&](const auto& node) -> std::string
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, curlee::parser::PredInt>)
            {
                return std::string(node.lexeme);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredFloat>)
            {
                return std::string(node.lexeme);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredBool>)
            {
                return node.value ? "true" : "false";
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
            {
                return std::string(node.name);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
            {
                std::string out = std::string(node.callee) + "(";
                for (std::size_t i = 0; i < node.args.size(); ++i)
                {
                    if (i > 0)
                    {
                        out += ", ";
                    }
                    out += pred_to_string(node.args[i]);
                }
                out += ")";
                return out;
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>)
            {
                return token_to_string(node.op) + pred_to_string(*node.rhs);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
            {
                return "(" + pred_to_string(*node.lhs) + " " + token_to_string(node.op) + " " +
                       pred_to_string(*node.rhs) + ")";
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>)
            {
                return "(" + pred_to_string(*node.inner) + ")";
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredIndex>)
            {
                return std::string(node.array) + "[" +
                       pred_to_string(*node.index) + "]";
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredOld>)
            {
                return "old(" + pred_to_string(*node.inner) + ")";
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredForall>)
            {
                return "forall " + std::string(node.var) + " in " +
                       pred_to_string(*node.lo) + ".." +
                       pred_to_string(*node.hi) + ": " +
                       pred_to_string(*node.body);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredMember>)
            {
                return pred_to_string(*node.base) + "." +
                       std::string(node.field);
            }

            return "<pred>";
        },
        pred.node);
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

// True for the unsigned fixed-width integer types the verifier lowers to their
// Int value: U8/U16/U32 (issue #274) and, since issue #277, U64. A U64 binding
// is constructed from an Int (widening) or a literal in the MVP — its value IS
// the Int value (no wraparound, no overflow cases in scope) — so the same
// Int-sort lowering applies. (The front-end's operator rules still keep U64
// out of arithmetic/mixed comparisons; this only affects solver bindings.)
static bool is_widening_unsigned(TypeKind kind)
{
    return kind == TypeKind::U8 || kind == TypeKind::U16 || kind == TypeKind::U32 ||
           kind == TypeKind::U64;
}

// The largest value representable in an unsigned array element kind, as a
// decimal string: U64's max (2^64 - 1) exceeds int64_t, so this cannot be a
// plain integer — Z3's context::int_val parses an arbitrary-precision
// decimal string, matching check_array_index_bounds's own array-length
// numeral construction.
static std::string_view unsigned_max_value_decimal(TypeKind kind)
{
    switch (kind)
    {
    case TypeKind::U8:
        return "255";
    case TypeKind::U16:
        return "65535";
    case TypeKind::U32:
        return "4294967295";
    default:
        return "18446744073709551615"; // U64
    }
}

// True for the widths that get an automatic upper-bound range fact on every
// read: U8/U16/U32. U64 is excluded — it does not widen to Int at the
// type-checker level (type_check.cpp's own is_widening_unsigned), and its
// upper bound is never provable for an unconstrained value anyway (the
// verifier's Int is Z3's unbounded sort, with no relation to the real 64-bit
// machine range — see docs/loop-contracts.md's narrowing-store section), so
// no read-time fact is asserted for it here.
static bool has_range_fact(TypeKind kind)
{
    return kind == TypeKind::U8 || kind == TypeKind::U16 ||
           kind == TypeKind::U32;
}

// True if `pred` holds for any element of a list literal's own elements
// (an empty result for the repeat/ingest forms, which have none). Shared
// by the small family of recursive expr_is_*/expr_uses_* scanners so
// each only needs one line for its list-literal case, this ticket's
// third ArrayLiteralExpr shape alongside the pre-existing repeat/ingest
// ones those scanners already walk via `node.value`.
template <typename Pred>
static bool any_array_list_element(const ArrayLiteralExpr& node, Pred pred)
{
    const auto& els = node.list_elements;
    return std::any_of(els.begin(), els.end(), pred);
}

// Maps the width tag an opaque-read builtin is keyed by ("U8"/"U16"/"U32"/
// "U64", from base_phys_element_kind/runtime_phys_read_element_kind, or "b"/
// "w"/"l" from port_width_for_op) to the TypeKind whose range fact applies;
// std::nullopt for "U64" (no fact — has_range_fact excludes it too) or an
// unrecognized tag. A hardware read of a fixed width can never return
// anything wider: `phys_read_u32` physically reads 32 bits, so
// `0 <= r <= 2^32 - 1` holds regardless of what the device returns, the SAME
// width guarantee an array element's declared kind already gets
// (has_range_fact) — this does not weaken the opaque/untrusted treatment of
// the VALUE itself (still no axiom relates two reads, still rejected from a
// requires/ensures), only assumes the width.
static std::optional<TypeKind> range_fact_kind_for_tag(std::string_view tag)
{
    if (tag == "U8")
    {
        return TypeKind::U8;
    }
    if (tag == "U16" || tag == "w")
    {
        return TypeKind::U16;
    }
    if (tag == "U32" || tag == "l")
    {
        return TypeKind::U32;
    }
    if (tag == "b")
    {
        return TypeKind::U8;
    }
    return std::nullopt; // U64, or an unrecognized tag.
}

// Whether a non-negative int64_t (every value a Curlee Int can hold) fits an
// unsigned element kind's range. U64's max exceeds int64_t's own max, so
// every non-negative int64_t fits it — there is no narrower upper bound to
// check.
static bool fits_unsigned_kind(std::int64_t v, TypeKind kind)
{
    switch (kind)
    {
    case TypeKind::U8:
        return v <= 255;
    case TypeKind::U16:
        return v <= 65535;
    case TypeKind::U32:
        return v <= 4294967295LL;
    default:
        return true; // U64
    }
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
 * @brief True if the phys address lexeme is a plain constant literal.
 *
 * Accepts decimal integers and hex literals (0x...) with underscore separators.
 * This is the verifier's second-line enforcement: the front-end already rejects
 * non-literals, but the verifier must not trust the AST (defense in depth).
 */
bool is_phys_address_literal(std::string_view lexeme)
{
    if (lexeme.empty())
    {
        return false;
    }
    for (std::size_t i = 0; i < lexeme.size(); ++i)
    {
        const char c = lexeme[i];
        const bool is_digit = (c >= '0' && c <= '9');
        const bool is_hex_digit = (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        const bool is_hex_marker = (c == 'x' || c == 'X') && i == 1 && lexeme[0] == '0';
        if (!is_digit && c != '_' && !is_hex_digit && !is_hex_marker)
        {
            return false;
        }
    }
    return true;
}

/**
 * @brief True if the lexeme is a plain decimal numeral (digits only).
 *
 * Z3's numeral parser accepts such lexemes directly at arbitrary precision.
 * Hex (0x...) and underscore-separated lexemes (PhysAddrLiteral forms) need
 * conversion to a plain decimal numeral string before int_val(), so this
 * classifier decides which path the IntExpr lowering takes (issue #276).
 */
bool is_plain_decimal_literal(std::string_view lexeme)
{
    if (lexeme.empty())
    {
        return false;
    }
    for (const char c : lexeme)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
    }
    return true;
}

// Parse the compile-time array-length lexeme (`[T; N]`, issue #278) into its
// numeric value. Accepts plain decimal and hex (0x) forms with optional
// underscores; a length must fit uint64 and be >= 1 (the type checker enforces
// positivity; the verifier re-checks as defense in depth).
std::optional<std::uint64_t> parse_array_length_lexeme(std::string_view lexeme)
{
    std::string cleaned;
    cleaned.reserve(lexeme.size());
    for (const char c : lexeme)
    {
        if (c != '_')
        {
            cleaned.push_back(c);
        }
    }
    if (cleaned.empty())
    {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    const char* begin = cleaned.data();
    const char* end = cleaned.data() + cleaned.size();
    int base = 10;
    if (cleaned.size() > 2 && cleaned[0] == '0' && (cleaned[1] == 'x' || cleaned[1] == 'X'))
    {
        base = 16;
        begin += 2;
    }
    const auto res = std::from_chars(begin, end, value, base);
    if (res.ec != std::errc{} || res.ptr != end || value == 0)
    {
        return std::nullopt;
    }
    return value;
}

// Multiply a decimal numeral string by a small factor (2..16) at arbitrary
// precision: the result grows as needed, so values at or above 2^64 stay
// exact. Used by int_literal_to_decimal to convert hex/underscore lexemes to
// the plain decimal form Z3's numeral parser accepts (issue #276 review
// round 2 — converting through a fixed-width integer would overflow).
std::string mul_decimal_small(std::string_view value, unsigned factor)
{
    std::string out;
    out.reserve(value.size() + 1);
    unsigned carry = 0;
    for (auto it = value.rbegin(); it != value.rend(); ++it)
    {
        const unsigned cur = static_cast<unsigned>(*it - '0') * factor + carry;
        out.push_back(static_cast<char>('0' + (cur % 10)));
        carry = cur / 10;
    }
    while (carry != 0)
    {
        out.push_back(static_cast<char>('0' + (carry % 10)));
        carry /= 10;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

// Add a small addend (0..15) to a decimal numeral string at arbitrary
// precision (issue #276 review round 2).
std::string add_decimal_small(std::string_view value, unsigned addend)
{
    std::string out(value);
    unsigned carry = addend;
    for (auto it = out.rbegin(); it != out.rend() && carry != 0; ++it)
    {
        const unsigned cur = static_cast<unsigned>(*it - '0') + carry;
        *it = static_cast<char>('0' + (cur % 10));
        carry = cur / 10;
    }
    if (carry != 0)
    {
        out.insert(out.begin(), static_cast<char>('0' + carry));
    }
    return out;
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
    if (lexeme.size() > 2 && lexeme[0] == '0' && (lexeme[1] == 'x' || lexeme[1] == 'X'))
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
        if (ch >= '0' && ch <= '9')
        {
            digit = ch - '0';
        }
        else if (base == 16 && ch >= 'a' && ch <= 'f')
        {
            digit = ch - 'a' + 10;
        }
        else if (base == 16 && ch >= 'A' && ch <= 'F')
        {
            digit = ch - 'A' + 10;
        }
        if (digit < 0 || digit >= base)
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
    bool is_mut = false;
    // The element struct's name, set only when elem_kind == Struct.
    std::string_view struct_name{};
};

// Runs a callable when it goes out of scope, on every path out of the
// enclosing function.
class ScopeExit
{
  public:
    explicit ScopeExit(std::function<void()> on_exit)
        : on_exit_(std::move(on_exit))
    {
    }
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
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
  public:
    explicit Verifier(const curlee::types::TypeInfo& type_info)
        : type_info_(type_info), solver_(), lower_ctx_(solver_.context()),
          cost_model_(solver_.context(),
                      [this](const curlee::parser::Expr& e, const LoweringContext&)
                      {
                          // The fuel model only prices expressions; suppress
                          // the array index-bounds obligation so cost
                          // estimation never re-emits bounds diagnostics (the
                          // body checking already discharged them).
                          const bool saved = bounds_check_enabled_;
                          bounds_check_enabled_ = false;
                          auto lowered = lower_expr(e);
                          bounds_check_enabled_ = saved;
                          if (std::holds_alternative<ExprValue>(lowered))
                          {
                              return std::optional<z3::expr>{
                                  std::get<ExprValue>(std::move(lowered)).expr};
                          }
                          return std::optional<z3::expr>{};
                      })
    {
        // Wire the ghost function table into the shared lowering context so
        // predicate calls in requires/ensures lower to uninterpreted functions.
        lower_ctx_.ghost_fns = &ghost_fns_;
        lower_ctx_.array_meta = &array_meta_;
    }

    VerificationResult run(const curlee::parser::Program& program)
    {
        collect_structs(program);
        collect_globals(program);
        collect_signatures(program);
        static_effects_ = compute_static_effects(program);
        report_frame_violations();
        collect_invariant_statics(program);
        check_static_invariant_initializers();
        reject_unchecked_writers(program);

        for (const auto& f : program.functions)
        {
            check_function(f);
        }

        // Note-severity diagnostics are non-fatal: they document trust transfers
        // (e.g. extern boundaries) without failing verification. Errors and
        // warnings fail as before.
        std::vector<Diagnostic> errors;
        notes_.clear();
        for (const auto& d : diags_)
        {
            if (d.severity == Severity::Note)
            {
                notes_.push_back(d);
            }
            else
            {
                errors.push_back(d);
            }
        }
        if (!errors.empty())
        {
            return errors;
        }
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
    // two DIFFERENT arrays that share a name (a local `let` shadowing a
    // static, or nested shadowed lets) get DISTINCT constants, so the solver
    // can never prove `addr_of(static q) == addr_of(local q)` — a false fact
    // the emitted kernel contradicts at runtime (review round 1). The same
    // array binding always yields the SAME constant within a function (the
    // address of owned storage is stable — unlike an MMIO read, two
    // addr_of(arr) calls cannot differ), so `let a = addr_of(q); ...;
    // a == addr_of(q)` stays provable while the numeric VALUE stays
    // uninterpreted (trusted/opaque). Cleared per function like the other
    // binding tables.
    std::unordered_map<std::uint64_t, z3::expr> addr_of_consts_;

    // The opaque Int constant for an array binding's address (issue #286).
    // Created on first use per function; the value is never constrained, so
    // the solver knows addr_of(q) == addr_of(q) but not what the address is.
    // The solver symbol name embeds the binding id (addr_of_<name>@<id>) so
    // shadowed bindings with the same name never alias to one Z3 constant.
    z3::expr addr_of_const(std::string_view name, std::uint64_t binding_id)
    {
        if (auto it = addr_of_consts_.find(binding_id); it != addr_of_consts_.end())
        {
            return it->second;
        }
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
    // exactly the §4.3 "checked when used" rule; draining at every exit is what
    // stops a division in an Int-returning (or clause-free) function from
    // escaping its floor obligation entirely.
    std::vector<FloatObligation> pending_float_obligations_;

    // Loop-entry lowering contexts recorded at each `while` with a contract, so
    // the static fuel cost model can lower the `decreases` variant against the
    // PRE-loop bindings. Assignments inside the loop body rebind names to fresh
    // symbols; without this snapshot, a fuel obligation evaluated after the
    // body would use a post-mutation symbol for D_0 (e.g. a top-level
    // assignment after the loop) and spuriously fail a bounded loop. Keyed by
    // the WhileStmt's address: the AST is stable and shared with the cost
    // model's walk, and the cost model visits the SAME WhileStmt object stored
    // inside the parent Stmt's variant (std::get<WhileStmt>(stmt.node)), so
    // `&s` here and `&node` in cost_stmt's WhileStmt branch are identical.
    std::unordered_map<const WhileStmt*, LoweringContext> loop_entry_ctxs_;

    void push_scope()
    {
        scopes_.emplace_back();
        auto& state = scopes_.back();
        state.int_vars = lower_ctx_.int_vars;
        state.bool_vars = lower_ctx_.bool_vars;
        state.phys_vars = phys_vars_;
        state.array_vars = lower_ctx_.array_vars;
        state.array_meta = array_meta_;
        state.opaque_read_vars = opaque_read_vars_;
        state.opaque_port_read_vars = opaque_port_read_vars_;
        state.opaque_global_vars = opaque_global_vars_;
        state.float_vars = lower_ctx_.float_vars;
        state.float_terms = lower_ctx_.float_terms;
        state.struct_field_vars = lower_ctx_.struct_field_vars;
        state.array_field_vars = lower_ctx_.array_field_vars;
        state.facts_size = facts_.size();
    }

    void pop_scope()
    {
        if (scopes_.empty())
        {
            return;
        }
        const auto state = scopes_.back();
        scopes_.pop_back();
        lower_ctx_.int_vars = state.int_vars;
        lower_ctx_.bool_vars = state.bool_vars;
        phys_vars_ = state.phys_vars;
        lower_ctx_.array_vars = state.array_vars;
        array_meta_ = state.array_meta;
        opaque_read_vars_ = state.opaque_read_vars;
        opaque_port_read_vars_ = state.opaque_port_read_vars;
        opaque_global_vars_ = state.opaque_global_vars;
        lower_ctx_.float_vars = state.float_vars;
        lower_ctx_.float_terms = state.float_terms;
        lower_ctx_.struct_field_vars = state.struct_field_vars;
        lower_ctx_.array_field_vars = state.array_field_vars;
        if (facts_.size() > state.facts_size)
        {
            facts_.erase(facts_.begin() + static_cast<std::ptrdiff_t>(state.facts_size),
                         facts_.end());
        }
    }

    std::optional<TypeKind> supported_type(const curlee::parser::TypeName& name)
    {
        // Fixed-size arrays are local bindings, or — by reference (this
        // ticket) — parameters: `&[T; N]` / `&mut [T; N]`. A non-ref array
        // still cannot appear in a signature (defense in depth: the type
        // checker already rejects it upstream). collect_signatures below
        // reads `name.array_len`/`element_kind`/`is_mut` itself to fill in
        // FunctionSig::param_array_info; this function only reports the
        // scalar TypeKind used by the pre-existing Int/Bool-only checks.
        if (name.is_array())
        {
            if (!name.is_ref)
            {
                diags_.push_back(error_at(
                    name.span,
                    "array types are only supported as local 'let' bindings "
                    "in the MVP"));
                return std::nullopt;
            }
            return TypeKind::Array;
        }

        // Capability types (e.g. `cap io.stdout`) are not part of the verification logic
        // fragment. They are treated as uninterpreted values and must not block verification
        // unless used inside predicates (which are Int/Bool-only in the MVP scope).
        if (name.is_capability)
        {
            return TypeKind::Unit;
        }

        // Physical memory pointers are freestanding-only. Verification models them as opaque
        // Z3 sorts (one per element kind) with uninterpreted read/write functions, so they
        // are a distinct TypeKind here (not Unit like capabilities).
        if (name.name == "Phys")
        {
            return TypeKind::Phys;
        }

        auto t = curlee::types::core_type_from_name(name.name);
        if (!t.has_value())
        {
            // Struct/enum names (type_check.cpp already validated the
            // declaration itself): accepted as a signature type here, with
            // the field- or fully-opaque modeling collect_structs/
            // bind_struct_fields set up for below.
            if (struct_decls_.contains(name.name))
            {
                return TypeKind::Struct;
            }
            if (enums_.contains(name.name))
            {
                return TypeKind::Enum;
            }
            diags_.push_back(error_at(name.span, "unknown type '" + std::string(name.name) + "'"));
            return std::nullopt;
        }

        if (t->kind == TypeKind::Int || t->kind == TypeKind::Bool || t->kind == TypeKind::Unit ||
            is_phys_element_kind(t->kind))
        {
            return t->kind;
        }

        // Floating-point scalars (issue #305). Phase F1 ships lexing, parsing and
        // type checking, so the type must be accepted here or a program that
        // merely *computes* with F32/F64 could never pass `check`. The verifier
        // does not model float values (the real + error-term abstraction is F3):
        // nothing below binds an F32/F64 name into the Int/Bool solver context,
        // so a contract or condition that mentions one fails closed instead of
        // being silently lowered as an Int.
        if (curlee::types::is_float_kind(t->kind))
        {
            return t->kind;
        }

        diags_.push_back(error_at(name.span, "verification does not support type '" +
                                                 std::string(curlee::types::to_string(*t)) + "'"));
        return std::nullopt;
    }

    // The verifier's own MVP fragment for a struct FIELD: Int or Bool only.
    // An unsigned (U8-U64) field exists structurally (codegen and the VM
    // support it) but is not tracked as a StructFieldValue yet, so a
    // contract cannot mention one. `std::nullopt` for any other field type
    // (float, array, nested struct — all out of scope for a struct field)
    // as well.
    [[nodiscard]] static std::optional<TypeKind> scalar_struct_field_kind(
        const curlee::parser::TypeName& type)
    {
        if (type.is_array() || type.is_capability)
        {
            return std::nullopt;
        }
        auto t = curlee::types::core_type_from_name(type.name);
        if (!t.has_value() ||
            (t->kind != TypeKind::Int && t->kind != TypeKind::Bool))
        {
            return std::nullopt;
        }
        return t->kind;
    }

    // Creates one fresh Z3 symbol per Int/Bool field of `struct_name`, for a
    // struct-typed binding named `binding_name` that is otherwise
    // UNCONSTRAINED (a parameter's actual argument is unknown beyond what
    // `requires` asserts; a fresh binding from a struct literal is filled
    // in separately by lower_struct_literal_fields). A field this MVP does
    // not track (see scalar_struct_field_kind) is simply absent from the
    // map, so `p.field` fails closed through PredMember's own diagnostic
    // rather than silently.
    void bind_struct_fields(std::string_view binding_name,
                            std::string_view struct_name)
    {
        const auto it = struct_decls_.find(struct_name);
        if (it == struct_decls_.end())
        {
            return;
        }
        lower_ctx_.struct_field_vars.insert_or_assign(
            binding_name,
            fresh_struct_field_symbols(binding_name, *it->second));
    }

    // Builds one fresh Z3 symbol per Int/Bool field of `decl`, named
    // "<binding_name>.<field>" (fresh_symbol). Shared by bind_struct_fields
    // (a parameter's fields) — a struct array's own fields are built the
    // same way but as ARRAY-sort symbols instead, by
    // declare_struct_array_var.
    std::unordered_map<std::string_view, StructFieldValue>
    fresh_struct_field_symbols(std::string_view binding_name,
                               const StructDecl& decl)
    {
        std::unordered_map<std::string_view, StructFieldValue> fields;
        for (const auto& f : decl.fields)
        {
            auto kind = scalar_struct_field_kind(f.type);
            if (!kind.has_value())
            {
                continue;
            }
            const std::string sym_name =
                std::string(binding_name) + "." + std::string(f.name);
            fields.emplace(
                f.name, StructFieldValue{fresh_symbol(sym_name, *kind), *kind});
        }
        return fields;
    }

    // The verifier-modeled kind of one field of a KNOWN struct (see
    // scalar_struct_field_kind) — used wherever a field's Z3 sort must be
    // known separately from its value (a struct-array read/write, where the
    // value comes from array_field_vars rather than a fresh StructFieldValue).
    [[nodiscard]] std::optional<TypeKind> struct_field_kind(
        std::string_view struct_name, std::string_view field_name)
    {
        const auto decl_it = struct_decls_.find(struct_name);
        if (decl_it == struct_decls_.end())
        {
            return std::nullopt;
        }
        const auto* field =
            find_struct_decl_field(*decl_it->second, field_name);
        if (field == nullptr)
        {
            return std::nullopt;
        }
        return scalar_struct_field_kind(field->type);
    }

    // True when a signature mentions F32/F64 in a parameter or in its result.
    static bool signature_involves_float(const FunctionSig& sig)
    {
        if (curlee::types::is_float_kind(sig.result))
        {
            return true;
        }
        for (const auto k : sig.params)
        {
            if (curlee::types::is_float_kind(k))
            {
                return true;
            }
        }
        return false;
    }

    // The one float-bearing signature shape F3 still refuses to contract:
    // a MIXED float/Int signature. Its parameters cannot all bind to the
    // caller's argument carriers, so a clause mentioning an Int parameter would
    // resolve against the caller's own local binding of the same name — a
    // conflation that would prove the wrong thing. That stays a hard error with
    // its own span rather than a silently assumed contract. A pure-float
    // signature (every parameter and/or the result F32/F64) is contracted
    // normally through the `(r, e)` carrier.
    void reject_mixed_float_contracts(const curlee::parser::Function& f, const FunctionSig& sig)
    {
        bool any_float = false;
        for (const auto k : sig.params)
        {
            any_float = any_float || curlee::types::is_float_kind(k);
        }
        if (!any_float)
        {
            return;
        }
        for (std::size_t i = 0; i < sig.params.size(); ++i)
        {
            if (!curlee::types::is_float_kind(sig.params[i]))
            {
                for (const auto& req : f.requires_clauses)
                {
                    diags_.push_back(error_at(
                        req.span,
                        "verification does not support contracts on a signature that mixes "
                        "floating-point and Int/Bool parameters yet"));
                }
                for (const auto& ens : f.ensures)
                {
                    diags_.push_back(error_at(
                        ens.span,
                        "verification does not support contracts on a signature that mixes "
                        "floating-point and Int/Bool parameters yet"));
                }
                return;
            }
        }
    }

    // The array shape of a `&[T; N]` / `&mut [T; N]` parameter (this ticket),
    // or std::nullopt for a non-ref parameter. Mirrors collect_globals'
    // own validation of a static array's element kind/length (defense in
    // depth: the type checker already validated this upstream) so a
    // malformed ref param fails collect_signatures instead of silently
    // producing a zero-length/wrong-kind ArrayMeta later.
    std::optional<ArrayRefInfo>
    ref_array_info(const curlee::parser::TypeName& type_name)
    {
        if (!type_name.is_ref)
        {
            return std::nullopt;
        }
        const auto elem = curlee::types::core_type_from_name(type_name.name);
        const auto len = type_name.array_len.has_value()
                             ? parse_array_length_lexeme(*type_name.array_len)
                             : std::optional<std::uint64_t>{};
        const bool struct_elem =
            !elem.has_value() && struct_decls_.contains(type_name.name);
        const bool scalar_elem =
            elem.has_value() && is_array_element_kind(elem->kind);
        if (!(struct_elem || scalar_elem) || !len.has_value() || *len == 0)
        {
            diags_.push_back(
                error_at(type_name.span, "unsupported by-reference array "
                                        "parameter type"));
            return std::nullopt;
        }
        return ArrayRefInfo{
            .elem_kind = struct_elem ? TypeKind::Struct : elem->kind,
            .len = *len,
            .is_mut = type_name.is_mut,
            .struct_name = struct_elem ? type_name.name : std::string_view{}};
    }

    // Records the parameter names and unfoldable body of a ghost function
    // (see unfoldable_ghost_bodies) so predicate lowering can expand a call
    // to it in place.
    static void attach_ghost_body(const Function& f, GhostFnSig& sig,
                                  const GhostBodyTable& unfoldable)
    {
        const auto body = unfoldable.find(f.name);
        if (body == unfoldable.end())
        {
            return;
        }
        sig.body = body->second;
        for (const auto& p : f.params)
        {
            sig.param_names.push_back(p.name);
        }
    }

    void collect_signatures(const curlee::parser::Program& program)
    {
        const GhostBodyTable unfoldable = unfoldable_ghost_bodies(program);
        for (const auto& f : program.functions)
        {
            if (!f.return_type.has_value())
            {
                continue;
            }

            auto result = supported_type(*f.return_type);
            if (!result.has_value())
            {
                continue;
            }

            FunctionSig sig;
            sig.decl = &f;
            sig.result = *result;

            bool ok = true;
            for (const auto& p : f.params)
            {
                auto param_t = supported_type(p.type);
                if (!param_t.has_value())
                {
                    ok = false;
                    break;
                }
                sig.params.push_back(*param_t);
                sig.param_array_info.push_back(ref_array_info(p.type));
                if (p.type.is_ref && !sig.param_array_info.back().has_value())
                {
                    ok = false;
                    break;
                }
            }

            // A float-bearing signature is accepted (see supported_type). Its own
            // clauses cannot be modelled yet, so every requires/ensures is
            // rejected with its own span. The function is nevertheless STILL
            // registered: dropping it from functions_ would skip its whole body
            // and silently discard every obligation that does NOT depend on a
            // float value (array bounds, integer call-site requires). check_function
            // skips the already-rejected clauses and lowers the body; a predicate
            // that references a float value fails closed (see float_vars_).
            if (ok && signature_involves_float(sig))
            {
                sig.float_signature = true;
                reject_mixed_float_contracts(f, sig);
            }

            if (ok)
            {
                for (const auto& g : f.ghost_lets)
                {
                    sig.ghost_lets.push_back(&g);
                }
                functions_.emplace(f.name, std::move(sig));
            }

            // Populate the call-graph fuel table: a function is costable when it
            // declares a `fuel` bound. Extern functions must declare a trusted
            // cost (their bodies are opaque). Functions without a declared bound
            // are simply absent from the table; a call to them fails closed when
            // the caller's static fuel cost is computed.
            if (f.fuel_bound.has_value())
            {
                CostModel::FuelEntry entry;
                entry.declared_bound = &*f.fuel_bound;
                entry.decl = &f;
                entry.is_extern = f.is_extern;
                fuel_table_.emplace(f.name, std::move(entry));
            }

            // Ghost functions are additionally exposed to predicate lowering as
            // uninterpreted functions so they can be called from requires/ensures
            // clauses (issue #260, M1 part A).
            if (f.is_ghost)
            {
                GhostFnSig ghost_sig;
                ghost_sig.result = *result;
                for (const auto& p : f.params)
                {
                    auto param_t = supported_type(p.type);
                    if (!param_t.has_value())
                    {
                        ok = false;
                        break;
                    }
                    ghost_sig.params.push_back(*param_t);
                }
                if (ok)
                {
                    attach_ghost_body(f, ghost_sig, unfoldable);
                    ghost_fns_.emplace(f.name, std::move(ghost_sig));
                }
            }
        }
    }

    // Decodes an ingested array's compile-time min/max element value from
    // the resolver-populated `ingest_elements` payload. Every entry is
    // either an unsigned magnitude or an `Int`'s two's-complement int64_t
    // bit pattern (`ArrayLiteralExpr::ingest_elements`'s own doc comment);
    // both reinterpret correctly through the same cast. Returns
    // std::nullopt when the initializer is not an ingested array literal
    // (an ordinary `[v; N]` static) or has no elements (defense in depth;
    // the resolver never leaves a successfully-ingested array empty).
    static std::optional<std::pair<std::int64_t, std::int64_t>>
    ingest_min_max(const curlee::parser::Expr& initializer)
    {
        const auto* lit =
            std::get_if<curlee::parser::ArrayLiteralExpr>(&initializer.node);
        if (lit == nullptr || !lit->is_ingest || lit->ingest_elements.empty())
        {
            return std::nullopt;
        }
        std::int64_t min_v = std::numeric_limits<std::int64_t>::max();
        std::int64_t max_v = std::numeric_limits<std::int64_t>::min();
        for (const std::uint64_t raw : lit->ingest_elements)
        {
            const auto v = static_cast<std::int64_t>(raw);
            min_v = std::min(min_v, v);
            max_v = std::max(max_v, v);
        }
        return std::make_pair(min_v, max_v);
    }

    // Decodes a `const` array's list-literal elements to their compile-time
    // int64_t values. The type checker has already required every element
    // to be a plain Int/Bool literal or a negated Int literal (the same
    // "constant" scope is_constant_static_initializer requires for a
    // scalar const/static in type_check.cpp) before accepting the const
    // array declaration at all, so this re-decodes rather than re-proves
    // constancy. Returns std::nullopt for a repeat literal, an ingested
    // array, or (defense in depth) an element outside that scope.
    static std::optional<std::vector<std::int64_t>>
    const_list_values(const curlee::parser::Expr& initializer)
    {
        const auto* lit =
            std::get_if<curlee::parser::ArrayLiteralExpr>(&initializer.node);
        if (lit == nullptr || !lit->is_list || lit->list_elements.empty())
        {
            return std::nullopt;
        }
        std::vector<std::int64_t> values;
        values.reserve(lit->list_elements.size());
        for (const auto& el : lit->list_elements)
        {
            const auto v = const_list_element_value(el);
            if (!v.has_value())
            {
                return std::nullopt;
            }
            values.push_back(*v);
        }
        return values;
    }

    // One element of const_list_values, split out to stay under the
    // function-size limit.
    static std::optional<std::int64_t>
    const_list_element_value(const curlee::parser::Expr& el)
    {
        if (const auto* b = std::get_if<curlee::parser::BoolExpr>(&el.node))
        {
            return b->value ? 1 : 0;
        }
        if (const auto* i = std::get_if<curlee::parser::IntExpr>(&el.node))
        {
            return parse_decimal_i64(i->lexeme, 1);
        }
        const auto* u = std::get_if<curlee::parser::UnaryExpr>(&el.node);
        const auto minus = curlee::lexer::TokenKind::Minus;
        if (u == nullptr || u->rhs == nullptr || u->op != minus)
        {
            return std::nullopt;
        }
        const auto* i2 = std::get_if<curlee::parser::IntExpr>(&u->rhs->node);
        if (i2 == nullptr)
        {
            return std::nullopt;
        }
        return parse_decimal_i64(i2->lexeme, -1);
    }

    // Parses a plain decimal `IntExpr` lexeme, applying `sign` (1 or -1).
    // std::nullopt on any parse failure (defense in depth: the lexer/parser
    // already validated the lexeme).
    static std::optional<std::int64_t>
    parse_decimal_i64(std::string_view lexeme, int sign)
    {
        std::int64_t v = 0;
        const char* begin = lexeme.data();
        const char* end = lexeme.data() + lexeme.size();
        const auto res = std::from_chars(begin, end, v);
        if (res.ec != std::errc{} || res.ptr != end)
        {
            return std::nullopt;
        }
        return sign * v;
    }

    // The [min, max] of a non-empty vector, for a `const` array's decoded
    // list-literal values — the same fact shape ingest_min_max computes
    // from a byte payload, computed here from already-decoded values.
    static std::pair<std::int64_t, std::int64_t>
    min_max_of(const std::vector<std::int64_t>& values)
    {
        auto min_v = values.front();
        auto max_v = values.front();
        for (const auto v : values)
        {
            min_v = std::min(min_v, v);
            max_v = std::max(max_v, v);
        }
        return {min_v, max_v};
    }

    // Struct/enum declarations, by name (type_check.cpp already validated
    // them — field types, no duplicates — so this just indexes for lookup,
    // not re-validates).
    void collect_structs(const curlee::parser::Program& program)
    {
        for (const auto& s : program.structs)
        {
            struct_decls_.emplace(s.name, &s);
        }
        for (const auto& e : program.enums)
        {
            enums_.insert(e.name);
        }
    }

    // Collect module-level mutable state (issue #287) into globals_: name ->
    // scalar kind or array element-kind/length. The type checker validates the
    // declarations (supported kinds, literal initializers, duplicate names);
    // this re-checks the kinds as defense in depth and records the metadata
    // used to seed each function's solver context.
    void collect_globals(const curlee::parser::Program& program)
    {
        globals_.clear();
        for (const auto& g : program.statics)
        {
            if (g.type.is_array())
            {
                const auto elem = curlee::types::core_type_from_name(g.type.name);
                const auto len = g.type.array_len.has_value()
                                     ? parse_array_length_lexeme(*g.type.array_len)
                                     : std::optional<std::uint64_t>{};
                if (!len.has_value() || *len == 0)
                {
                    continue;
                }
                if (elem.has_value() && is_array_element_kind(elem->kind))
                {
                    // A `const` array's own decoded values (per-element
                    // facts at a constant index, min/max otherwise) take
                    // precedence over the ingest path; the two are
                    // mutually exclusive by construction (a `const` array
                    // is never `ingest(...)`).
                    const auto const_vals = const_list_values(g.value);
                    const auto bounds =
                        const_vals.has_value()
                            ? std::optional(min_max_of(*const_vals))
                            : ingest_min_max(g.value);
                    globals_.emplace(
                        g.name, GlobalMeta{.kind = TypeKind::Array,
                                           .elem_kind = elem->kind,
                                           .array_len = *len,
                                           .ingest_bounds = bounds,
                                           .const_values = const_vals});
                }
                else if (!elem.has_value() &&
                         struct_decls_.contains(g.type.name))
                {
                    globals_.emplace(g.name,
                                     GlobalMeta{.kind = TypeKind::Array,
                                                .elem_kind = TypeKind::Struct,
                                                .array_len = *len,
                                                .struct_name = g.type.name});
                }
                continue;
            }

            const auto t = curlee::types::core_type_from_name(g.type.name);
            if (!t.has_value())
            {
                continue;
            }
            if (t->kind != TypeKind::Int && t->kind != TypeKind::Bool &&
                !is_phys_element_kind(t->kind))
            {
                continue;
            }
            globals_.emplace(g.name, GlobalMeta{.kind = t->kind});
        }
    }

    std::optional<ExprValue> lookup_var(std::string_view name)
    {
        if (auto it = lower_ctx_.int_vars.find(name); it != lower_ctx_.int_vars.end())
        {
            return ExprValue{it->second, TypeKind::Int, false};
        }
        if (auto it = lower_ctx_.bool_vars.find(name); it != lower_ctx_.bool_vars.end())
        {
            return ExprValue{it->second, TypeKind::Bool, false};
        }
        // Phys<T> pointers are opaque values; a bare name reference lowers to a constant of
        // the opaque sort (used as the base of read()/write()).
        if (auto it = phys_vars_.find(name); it != phys_vars_.end())
        {
            const std::string const_name = std::string("phys_var_") + std::string(name);
            const z3::sort& sort = phys_sort(it->second);
            return ExprValue{solver_.context().constant(const_name.c_str(), sort), TypeKind::Phys,
                             false};
        }
        return std::nullopt;
    }

    // A FRESH Z3 symbol per source-level binding. The solver identifies
    // constants by name within a context, so two `int_const("i")` calls are the
    // SAME logical constant: reusing a name for a reassigned or shadowed
    // binding would conflate pre- and post-mutation values and make loop
    // `decreases`/invariant reasoning vacuous (the documented name-based
    // constant-reuse gap in docs/loop-contracts.md). Each declaration and each
    // assignment therefore gets a unique symbol name (`name@<counter>`), while
    // the lower_ctx_ maps keep the source name as the lookup key. `@` cannot
    // appear in a source identifier, so model output stays unambiguous.
    z3::expr fresh_symbol(std::string_view name, TypeKind kind)
    {
        const std::string sym_name =
            std::string(name) + "@" + std::to_string(fresh_counter_++);
        return kind == TypeKind::Int ? solver_.context().int_const(sym_name.c_str())
                                     : solver_.context().bool_const(sym_name.c_str());
    }

    // A FRESH array-sort Z3 symbol per source-level array binding (issue #278).
    // The MVP element kinds (Int/U8/U16/U32/U64) all lower to Int-sort values,
    // so every array is `(Array Int Int)`; `select` gives the element value and
    // `store` the updated array. A struct array's Bool field is the one
    // exception, `(Array Int Bool)`, chosen by `elem_kind`. Naming follows
    // fresh_symbol (`name@<counter>`) so reassignments/shadowing never conflate
    // solver constants.
    z3::expr fresh_array_symbol_with_id(std::string_view name,
                                        std::uint64_t binding_id,
                                        TypeKind elem_kind = TypeKind::Int)
    {
        const std::string sym_name =
            std::string(name) + "@" + std::to_string(binding_id);
        auto& ctx = solver_.context();
        const z3::sort elem_sort =
            elem_kind == TypeKind::Bool ? ctx.bool_sort() : ctx.int_sort();
        return ctx.constant(sym_name.c_str(),
                            ctx.array_sort(ctx.int_sort(), elem_sort));
    }

    // A fresh array-sort symbol for a REBIND of an existing binding (if/loop
    // join points): the binding identity is unchanged, so the symbol is named
    // from the per-function counter alone (no binding-id pairing needed).
    z3::expr fresh_array_symbol(std::string_view name)
    {
        return fresh_array_symbol_with_id(name, fresh_counter_++);
    }

    // Declare a fixed-size array binding in the solver. `elem_kind` must be a
    // supported array element kind (the type checker enforces this; the
    // verifier re-checks as defense in depth). Every declaration — including
    // a shadowing one — consumes a fresh binding id from the per-function
    // fresh-symbol counter, so `addr_of`'s opaque constant is keyed by this
    // declaration, never by the bare name (issue #286 review round 1).
    using IngestBounds = std::optional<std::pair<std::int64_t, std::int64_t>>;
    using ConstValues = std::optional<std::vector<std::int64_t>>;

    void declare_array_var(std::string_view name, TypeKind elem_kind,
                           std::uint64_t len,
                           IngestBounds ingest_bounds = std::nullopt,
                           ConstValues const_values = std::nullopt,
                           bool global = false)
    {
        const std::uint64_t binding_id = fresh_counter_++;
        lower_ctx_.array_vars.insert_or_assign(
            name, fresh_array_symbol_with_id(name, binding_id));
        array_meta_.insert_or_assign(name,
                                     ArrayMeta{.elem_kind = elem_kind,
                                               .len = len,
                                               .binding_id = binding_id,
                                               .ingest_bounds = ingest_bounds,
                                               .const_values = const_values,
                                               .global = global});
    }

    // Struct-array counterpart of declare_array_var: one fresh array-sort Z3
    // term per scalar field (array_field_vars), not a single array_vars term
    // — there is no single Z3 term for "the whole struct at index i". The
    // SAME binding_id suffixes every field's symbol, so a shadowed/reused
    // array name's fields never conflate with an earlier binding's.
    void declare_struct_array_var(std::string_view name,
                                  std::string_view struct_name,
                                  std::uint64_t len, bool global = false)
    {
        const std::uint64_t binding_id = fresh_counter_++;
        array_meta_.insert_or_assign(
            name, ArrayMeta{.elem_kind = TypeKind::Struct,
                            .len = len,
                            .binding_id = binding_id,
                            .struct_name = struct_name,
                            .global = global});
        lower_ctx_.array_field_vars.insert_or_assign(
            name,
            fresh_struct_array_field_symbols(name, struct_name, binding_id));
    }

    // One field's fresh array-sort symbol, named "<array_name>.<field>",
    // of the field's own element sort (`kind`).
    z3::expr fresh_struct_array_field_symbol(std::string_view array_name,
                                             std::string_view field_name,
                                             std::uint64_t binding_id,
                                             TypeKind kind)
    {
        const std::string sym_name =
            std::string(array_name) + "." + std::string(field_name);
        return fresh_array_symbol_with_id(sym_name, binding_id, kind);
    }

    // One fresh array-sort Z3 symbol per scalar field of `struct_name`,
    // named "<array_name>.<field>@<binding_id>" (fresh_array_symbol_with_id)
    // — the array_field_vars counterpart of fresh_struct_field_symbols.
    std::unordered_map<std::string_view, z3::expr>
    fresh_struct_array_field_symbols(std::string_view array_name,
                                     std::string_view struct_name,
                                     std::uint64_t binding_id)
    {
        std::unordered_map<std::string_view, z3::expr> fields;
        const auto decl_it = struct_decls_.find(struct_name);
        if (decl_it == struct_decls_.end()) // GCOVR_EXCL_LINE
        {
            return fields; // GCOVR_EXCL_LINE
        }
        for (const auto& f : decl_it->second->fields)
        {
            if (const auto kind = scalar_struct_field_kind(f.type))
            {
                fields.emplace(
                    f.name, fresh_struct_array_field_symbol(
                                array_name, f.name, binding_id, *kind));
            }
        }
        return fields;
    }

    // Rebinds each of a struct array's field arrays to a fresh symbol of
    // the same sort: its contents are unknown again. The struct-array
    // counterpart of the fresh_array_symbol rebinding a scalar array gets
    // when a branch or loop may have written it.
    void havoc_struct_array(std::string_view name)
    {
        const auto it = lower_ctx_.array_field_vars.find(name);
        if (it == lower_ctx_.array_field_vars.end())
        {
            return;
        }
        for (auto& [field, term] : it->second)
        {
            const std::string sym = std::string(name) + "." +
                                    std::string(field) + "@" +
                                    std::to_string(fresh_counter_++);
            term = solver_.context().constant(sym.c_str(), term.get_sort());
        }
    }

    // Drops what the verifier knows about struct state a branch, match
    // arm or loop body may have changed: a struct value assigned there is
    // no longer tracked (its fields fail closed), and a struct array
    // written there has fresh, unconstrained field arrays. Scalars are
    // joined to the disjunction of the branch-end values instead; doing
    // that per field would keep more facts, but this never proves
    // anything false, which is the requirement.
    void havoc_struct_state(
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    {
        for (const auto& name : assigned_names)
        {
            if (shadowed_names.count(name) != 0)
            {
                continue;
            }
            lower_ctx_.struct_field_vars.erase(name);
            havoc_struct_array(name);
        }
    }

    // Look up an array binding's current array-sort Z3 term.
    std::optional<z3::expr> lookup_array(std::string_view name) const
    {
        if (auto it = lower_ctx_.array_vars.find(name); it != lower_ctx_.array_vars.end())
        {
            return it->second;
        }
        return std::nullopt;
    }

    void declare_var(std::string_view name, TypeKind kind)
    {
        if (kind == TypeKind::Int)
        {
            lower_ctx_.int_vars.insert_or_assign(name, fresh_symbol(name, TypeKind::Int));
            return;
        }
        // U8/U16/U32/U64 values lower to their Int value in the solver
        // (issues #274/#277): the read stays opaque (uninterpreted), but its
        // *type* is usable — a port read can be bit-tested, compared, and
        // arithmetically widened, and a U64 binding (constructed from an Int
        // or literal) is a normal Int-valued binding.
        if (is_widening_unsigned(kind))
        {
            lower_ctx_.int_vars.insert_or_assign(name, fresh_symbol(name, TypeKind::Int));
            return;
        }
        if (kind == TypeKind::Bool)
        {
            lower_ctx_.bool_vars.insert_or_assign(name, fresh_symbol(name, TypeKind::Bool));
            return;
        }
    }

    // Reassign an existing binding: bind the name to a FRESH symbol constrained
    // to the RHS value. The old symbol stays in the solver's history (facts
    // referencing it describe the pre-mutation state), so `D_before` and
    // `D_after` of a loop variant remain distinct and the decrease proof is
    // non-vacuous. Only Int/Bool bindings are modeled in the solver fragment;
    // non-scalar bindings are ignored here (the type checker gates assignment
    // targets to local let bindings, and non-scalar lets are not contractable).
    void assign_var(std::string_view name, TypeKind kind, const z3::expr& value)
    {
        if (kind == TypeKind::Int)
        {
            auto fresh = fresh_symbol(name, TypeKind::Int);
            lower_ctx_.int_vars.insert_or_assign(name, fresh);
            facts_.push_back(fresh == value);
            return;
        }
        if (kind == TypeKind::Bool)
        {
            auto fresh = fresh_symbol(name, TypeKind::Bool);
            lower_ctx_.bool_vars.insert_or_assign(name, fresh);
            facts_.push_back(fresh == value);
            return;
        }
    }

    // A FRESH `(r, e)` carrier for a loop-carried or branch-carried float
    // binding (issue #305 F3 blocker). Mirrors `fresh_symbol`: the pre-mutation
    // term stays in the solver's history (facts referencing it remain valid),
    // and the name now denotes an unconstrained value whose only constraint is
    // the carrier invariant `e >= 0`. This is what stops a pre-loop /
    // pre-branch `let t = 0.0;` fact from leaking past a control-flow merge
    // that mutates `t` — the float counterpart of the Int/Bool rebinding.
    // `kind` is the binding's declared format (F32/F64); a fresh term has no
    // lexeme and is never `exact`.
    [[nodiscard]] FloatTerm fresh_float_term(std::string_view name, TypeKind kind)
    {
        auto& ctx = solver_.context();
        const std::string base = std::string(name) + "@" + std::to_string(fresh_counter_++);
        FloatTerm term{ctx.real_const((base + "_r").c_str()),
                       ctx.real_const((base + "_e").c_str()), kind, /*exact=*/false, {}};
        facts_.push_back(term.e >= ctx.real_val(0));
        return term;
    }

    // The carrier state of a float binding at a control-flow merge point
    // (issue #305 F3 blocker): the modelled `(r, e)` pair, or `nullopt` for a
    // name the carrier cannot model (the fail-closed `float_vars` set).
    using FloatState = std::optional<FloatTerm>;

    // Snapshot the carrier state of `names` in the current scope. Used by the
    // loop/branch merge points.
    [[nodiscard]] std::unordered_map<std::string_view, FloatState>
    snapshot_float_states(const std::unordered_set<std::string_view>& names) const
    {
        std::unordered_map<std::string_view, FloatState> out;
        for (const auto& name : names)
        {
            if (auto it = lower_ctx_.float_terms.find(name); it != lower_ctx_.float_terms.end())
            {
                out.emplace(name, it->second);
            }
            else if (lower_ctx_.float_vars.contains(name))
            {
                out.emplace(name, std::nullopt);
            }
        }
        return out;
    }

    // One fresh opaque Z3 sort per Phys element kind (e.g. "PhysU32").
    std::unordered_map<std::string_view, z3::sort> phys_sorts_;
    // Uninterpreted read function per element kind: phys_read : Phys<T> -> T.
    std::unordered_map<std::string_view, z3::func_decl> phys_read_fns_;
    // Uninterpreted write function per element kind: phys_write : Phys<T> x T -> Unit.
    std::unordered_map<std::string_view, z3::func_decl> phys_write_fns_;

    const z3::sort& phys_sort(std::string_view element_kind)
    {
        auto it = phys_sorts_.find(element_kind);
        if (it != phys_sorts_.end())
        {
            return it->second;
        }
        const std::string name = "Phys" + std::string(element_kind);
        auto [inserted_it, _] =
            phys_sorts_.emplace(element_kind, solver_.context().uninterpreted_sort(name.c_str()));
        return inserted_it->second;
    }

    const z3::func_decl& phys_read_fn(std::string_view element_kind)
    {
        auto it = phys_read_fns_.find(element_kind);
        if (it != phys_read_fns_.end())
        {
            return it->second;
        }
        auto& ctx = solver_.context();
        const std::string name = "phys_read_" + std::string(element_kind);
        // phys_read : Phys<T> -> Int. Values are opaque; no axioms constrain them.
        const z3::sort& sort = phys_sort(element_kind);
        auto [inserted_it, _] =
            phys_read_fns_.emplace(element_kind, ctx.function(name.c_str(), sort, ctx.int_sort()));
        return inserted_it->second;
    }

    const z3::func_decl& phys_write_fn(std::string_view element_kind)
    {
        auto it = phys_write_fns_.find(element_kind);
        if (it != phys_write_fns_.end())
        {
            return it->second;
        }
        auto& ctx = solver_.context();
        const std::string name = "phys_write_" + std::string(element_kind);
        // phys_write : Phys<T> x Int -> Unit. No axioms relate it to read().
        const z3::sort& sort = phys_sort(element_kind);
        auto [inserted_it, _] = phys_write_fns_.emplace(
            element_kind, ctx.function(name.c_str(), sort, ctx.int_sort(), ctx.int_sort()));
        return inserted_it->second;
    }

    // Element kind ("U8"/"U16"/"U32"/"U64") for a runtime-address physical
    // memory read builtin name (issue #279); empty for other names.
    static std::string_view runtime_phys_read_element_kind(std::string_view op)
    {
        if (op == "phys_read_u8")
        {
            return "U8";
        }
        if (op == "phys_read_u16")
        {
            return "U16";
        }
        if (op == "phys_read_u32")
        {
            return "U32";
        }
        if (op == "phys_read_u64")
        {
            return "U64";
        }
        return {};
    }

    // Uninterpreted read function per element kind for RUNTIME addresses:
    // phys_read_at_<kind> : Int -> Int. The address is a general Int/U64
    // expression (issue #279), unlike the literal address baked into the
    // Phys<T> sort; no axioms constrain the returned value, so it is opaque
    // to the solver exactly like phys_read_<kind> and port_in_<b|w|l>.
    std::unordered_map<std::string_view, z3::func_decl> phys_read_at_fns_;

    const z3::func_decl& phys_read_at_fn(std::string_view element_kind)
    {
        auto it = phys_read_at_fns_.find(element_kind);
        if (it != phys_read_at_fns_.end())
        {
            return it->second;
        }
        auto& ctx = solver_.context();
        const std::string name = "phys_read_at_" + std::string(element_kind);
        auto [inserted_it, _] = phys_read_at_fns_.emplace(
            element_kind, ctx.function(name.c_str(), ctx.int_sort(), ctx.int_sort()));
        return inserted_it->second;
    }

    // Element kind ("U8"/"U16"/"U32"/"U64") for a runtime-address physical
    // memory write builtin name (issue #285); empty for other names. The write
    // counterpart of runtime_phys_read_element_kind (issue #279).
    static std::string_view runtime_phys_write_element_kind(std::string_view op)
    {
        if (op == "phys_write_u8")
        {
            return "U8";
        }
        if (op == "phys_write_u16")
        {
            return "U16";
        }
        if (op == "phys_write_u32")
        {
            return "U32";
        }
        if (op == "phys_write_u64")
        {
            return "U64";
        }
        return {};
    }

    // Uninterpreted write function per element kind for RUNTIME addresses:
    // phys_write_at_<kind> : Int x Int -> Unit. The address is a general
    // Int/U64 expression and the value is an unsigned width (or an Int value,
    // adapted by the type checker); a write is a trusted/opaque side effect
    // with no verifier axioms — nothing to prove, same as Phys<T>.write() and
    // port_out_* today. No axioms relate writes to reads.
    std::unordered_map<std::string_view, z3::func_decl> phys_write_at_fns_;

    const z3::func_decl& phys_write_at_fn(std::string_view element_kind)
    {
        auto it = phys_write_at_fns_.find(element_kind);
        if (it != phys_write_at_fns_.end())
        {
            return it->second;
        }
        auto& ctx = solver_.context();
        const std::string name = "phys_write_at_" + std::string(element_kind);
        auto [inserted_it, _] = phys_write_at_fns_.emplace(
            element_kind, ctx.function(name.c_str(), ctx.int_sort(), ctx.int_sort(),
                                       ctx.int_sort()));
        return inserted_it->second;
    }

    // Width tag ("b"/"w"/"l") for a port I/O builtin name; empty for non-port names.
    static std::string_view port_width_for_op(std::string_view op)
    {
        if (op == "port_inb" || op == "port_outb")
        {
            return "b";
        }
        if (op == "port_inw" || op == "port_outw")
        {
            return "w";
        }
        if (op == "port_inl" || op == "port_outl")
        {
            return "l";
        }
        return {};
    }

    // Parse a constant port literal (decimal or 0x-hex, with optional '_'
    // separators) into its numeric value. Z3's rational parser accepts decimal
    // numerals only — not '0x' hex prefixes or '_' separators — so the port
    // must be converted to a plain decimal value before int_val(). Ports are
    // 16-bit, so uint64_t is ample.
    static std::optional<std::uint64_t> parse_port_literal(std::string_view lexeme)
    {
        std::string cleaned;
        cleaned.reserve(lexeme.size());
        for (const char ch : lexeme)
        {
            if (ch != '_')
            {
                cleaned.push_back(ch);
            }
        }
        std::uint64_t value = 0;
        const char* begin = cleaned.data();
        const char* end = cleaned.data() + cleaned.size();
        int base = 10;
        if (cleaned.size() > 2 && cleaned[0] == '0' && (cleaned[1] == 'x' || cleaned[1] == 'X'))
        {
            base = 16;
            begin += 2;
        }
        const auto res = std::from_chars(begin, end, value, base);
        if (res.ec != std::errc{} || res.ptr != end)
        {
            return std::nullopt;
        }
        return value;
    }

    // Lower a plain decimal numeral string to a Z3 Int constant. Z3's numeral
    // parser accepts any well-formed decimal numeral at arbitrary precision,
    // so a failure here means a malformed string reached the solver — catch
    // the z3::exception and let the caller report a clean diagnostic instead
    // of aborting the process (defense in depth, issue #276 review round 2:
    // the raw hex/underscore lexeme path used to throw uncaught and abort
    // with rc=134).
    std::optional<z3::expr> try_int_val(const std::string& decimal)
    {
        try
        {
            return solver_.context().int_val(decimal.c_str());
        }
        catch (const z3::exception&)
        {
            return std::nullopt;
        }
    }

    // One fresh uninterpreted read function per width: port_in_<b|w|l> : Int -> Int.
    // No axioms constrain them, so the returned value is opaque to the solver.
    std::unordered_map<std::string_view, z3::func_decl> port_in_fns_;

    const z3::func_decl& port_in_fn(std::string_view width)
    {
        auto it = port_in_fns_.find(width);
        if (it != port_in_fns_.end())
        {
            return it->second;
        }
        auto& ctx = solver_.context();
        const std::string name = "port_in_" + std::string(width);
        auto [inserted_it, _] =
            port_in_fns_.emplace(width, ctx.function(name.c_str(), ctx.int_sort(), ctx.int_sort()));
        return inserted_it->second;
    }

    // Uninterpreted write function per width: port_out_<b|w|l> : Int x Int -> Unit.
    // No axioms relate writes to reads, so writes are opaque too.
    std::unordered_map<std::string_view, z3::func_decl> port_out_fns_;

    const z3::func_decl& port_out_fn(std::string_view width)
    {
        auto it = port_out_fns_.find(width);
        if (it != port_out_fns_.end())
        {
            return it->second;
        }
        auto& ctx = solver_.context();
        const std::string name = "port_out_" + std::string(width);
        auto [inserted_it, _] = port_out_fns_.emplace(
            width, ctx.function(name.c_str(), ctx.int_sort(), ctx.int_sort(), ctx.int_sort()));
        return inserted_it->second;
    }

    std::optional<std::string_view> lookup_phys_var(std::string_view name)
    {
        if (auto it = phys_vars_.find(name); it != phys_vars_.end())
        {
            return it->second;
        }
        return std::nullopt;
    }

    bool pred_mentions_opaque_read(const curlee::parser::Pred& pred) const
    {
        bool found = false;
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
                {
                    if (opaque_read_vars_.count(node.name) != 0)
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
                {
                    for (const auto& arg : node.args)
                    {
                        if (pred_mentions_opaque_read(arg))
                        {
                            found = true;
                        }
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>)
                {
                    if (node.rhs != nullptr && pred_mentions_opaque_read(*node.rhs))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
                {
                    if (node.lhs != nullptr && pred_mentions_opaque_read(*node.lhs))
                    {
                        found = true;
                    }
                    if (node.rhs != nullptr && pred_mentions_opaque_read(*node.rhs))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredForall>)
                {
                    if (pred_mentions_opaque_read(*node.lo) ||
                        pred_mentions_opaque_read(*node.hi) ||
                        pred_mentions_opaque_read(*node.body))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>)
                {
                    if (node.inner != nullptr && pred_mentions_opaque_read(*node.inner))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredIndex>)
                {
                    if (node.index != nullptr &&
                        pred_mentions_opaque_read(*node.index))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredOld>)
                {
                    if (node.inner != nullptr &&
                        pred_mentions_opaque_read(*node.inner))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, PredMember>)
                {
                    if (node.base != nullptr &&
                        pred_mentions_opaque_read(*node.base))
                    {
                        found = true;
                    }
                }
            },
            pred.node);
        return found;
    }

    // Like pred_mentions_opaque_read, but only for module-level mutable state
    // provenance (issue #287), so the opaque diagnostic can name the right
    // kind of value.
    bool pred_mentions_global(const curlee::parser::Pred& pred) const
    {
        bool found = false;
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
                {
                    if (opaque_global_vars_.count(node.name) != 0)
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
                {
                    for (const auto& arg : node.args)
                    {
                        if (pred_mentions_global(arg))
                        {
                            found = true;
                        }
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>)
                {
                    if (node.rhs != nullptr && pred_mentions_global(*node.rhs))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
                {
                    if (node.lhs != nullptr && pred_mentions_global(*node.lhs))
                    {
                        found = true;
                    }
                    if (node.rhs != nullptr && pred_mentions_global(*node.rhs))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredForall>)
                {
                    if (pred_mentions_global(*node.lo) ||
                        pred_mentions_global(*node.hi) ||
                        pred_mentions_global(*node.body))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>)
                {
                    if (node.inner != nullptr && pred_mentions_global(*node.inner))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredIndex>)
                {
                    if (node.index != nullptr &&
                        pred_mentions_global(*node.index))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredOld>)
                {
                    if (node.inner != nullptr &&
                        pred_mentions_global(*node.inner))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, PredMember>)
                {
                    if (node.base != nullptr &&
                        pred_mentions_global(*node.base))
                    {
                        found = true;
                    }
                }
            },
            pred.node);
        return found;
    }

    // Like pred_mentions_opaque_read, but only for port_in* provenance, so the
    // opaque diagnostic can name the right access kind.
    bool pred_mentions_port_opaque_read(const curlee::parser::Pred& pred) const
    {
        bool found = false;
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
                {
                    if (opaque_port_read_vars_.count(node.name) != 0)
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
                {
                    for (const auto& arg : node.args)
                    {
                        if (pred_mentions_port_opaque_read(arg))
                        {
                            found = true;
                        }
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>)
                {
                    if (node.rhs != nullptr && pred_mentions_port_opaque_read(*node.rhs))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
                {
                    if (node.lhs != nullptr && pred_mentions_port_opaque_read(*node.lhs))
                    {
                        found = true;
                    }
                    if (node.rhs != nullptr && pred_mentions_port_opaque_read(*node.rhs))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredForall>)
                {
                    if (pred_mentions_port_opaque_read(*node.lo) ||
                        pred_mentions_port_opaque_read(*node.hi) ||
                        pred_mentions_port_opaque_read(*node.body))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>)
                {
                    if (node.inner != nullptr && pred_mentions_port_opaque_read(*node.inner))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredIndex>)
                {
                    if (node.index != nullptr &&
                        pred_mentions_port_opaque_read(*node.index))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredOld>)
                {
                    if (node.inner != nullptr &&
                        pred_mentions_port_opaque_read(*node.inner))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, PredMember>)
                {
                    if (node.base != nullptr &&
                        pred_mentions_port_opaque_read(*node.base))
                    {
                        found = true;
                    }
                }
            },
            pred.node);
        return found;
    }

    // True if a predicate mentions the special `result` symbol.
    bool pred_mentions_result(const curlee::parser::Pred& pred) const
    {
        bool found = false;
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
                {
                    if (node.name == "result")
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
                {
                    for (const auto& arg : node.args)
                    {
                        if (pred_mentions_result(arg))
                        {
                            found = true;
                        }
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>)
                {
                    if (node.rhs != nullptr && pred_mentions_result(*node.rhs))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
                {
                    if (node.lhs != nullptr && pred_mentions_result(*node.lhs))
                    {
                        found = true;
                    }
                    if (node.rhs != nullptr && pred_mentions_result(*node.rhs))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredForall>)
                {
                    if (pred_mentions_result(*node.lo) ||
                        pred_mentions_result(*node.hi) ||
                        pred_mentions_result(*node.body))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>)
                {
                    if (node.inner != nullptr && pred_mentions_result(*node.inner))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredIndex>)
                {
                    if (node.index != nullptr &&
                        pred_mentions_result(*node.index))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node,
                                                  curlee::parser::PredOld>)
                {
                    if (node.inner != nullptr &&
                        pred_mentions_result(*node.inner))
                    {
                        found = true;
                    }
                }
                else if constexpr (std::is_same_v<Node, PredMember>)
                {
                    if (node.base != nullptr &&
                        pred_mentions_result(*node.base))
                    {
                        found = true;
                    }
                }
            },
            pred.node);
        return found;
    }

    // Resolve the element kind name of a Phys base expression: either a NameExpr bound to a
    // Phys<T> variable, or a direct PhysExpr literal.
    std::string_view base_phys_element_kind(const Expr& base)
    {
        if (const auto* name = std::get_if<NameExpr>(&base.node))
        {
            if (auto found = lookup_phys_var(name->name); found.has_value())
            {
                return *found;
            }
            return {};
        }
        if (const auto* phys = std::get_if<curlee::parser::PhysExpr>(&base.node))
        {
            return phys->element_kind;
        }
        return {};
    }

    // True if an expression derives from an opaque read (MMIO or port I/O),
    // transitively. A value is opaque if it is a PhysReadExpr, a port_in*
    // PortIOExpr, or a NameExpr bound to an opaque read (directly or via
    // aliases), or a compound expression containing one.
    bool expr_is_opaque_read(const Expr& e) const
    {
        return std::visit(
            [&](const auto& node) -> bool
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::PhysReadExpr>)
                {
                    return true;
                }
                else if constexpr (std::is_same_v<Node, PortIOExpr>)
                {
                    return node.op.rfind("port_in", 0) == 0;
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>)
                {
                    // A runtime-address phys read (issue #279) is opaque like
                    // any other MMIO read: no axioms constrain the value.
                    return true;
                }
                else if constexpr (std::is_same_v<Node, NameExpr>)
                {
                    return opaque_read_vars_.count(node.name) != 0;
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                {
                    return node.inner != nullptr && expr_is_opaque_read(*node.inner);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                {
                    return node.rhs != nullptr && expr_is_opaque_read(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
                {
                    if (node.lhs != nullptr && expr_is_opaque_read(*node.lhs))
                    {
                        return true;
                    }
                    return node.rhs != nullptr && expr_is_opaque_read(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, IndexExpr>)
                {
                    // An element READ of an array is a plain value; only the
                    // index expression can carry opaque provenance.
                    return node.index != nullptr && expr_is_opaque_read(*node.index);
                }
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                {
                    return array_lit_is_opaque_read(node);
                }
                return false;
            },
            e.node);
    }

    // The ArrayLiteralExpr case of expr_is_opaque_read, split out so that
    // deeply-nested visitor body stays within the column limit.
    bool array_lit_is_opaque_read(const ArrayLiteralExpr& node) const
    {
        if (node.value != nullptr && expr_is_opaque_read(*node.value))
        {
            return true;
        }
        auto pred = [&](const Expr& el) { return expr_is_opaque_read(el); };
        return any_array_list_element(node, pred);
    }

    // Like expr_is_opaque_read but restricted to port_in* provenance, so the
    // opaque diagnostic can name the right access kind.
    bool expr_is_port_opaque_read(const Expr& e) const
    {
        return std::visit(
            [&](const auto& node) -> bool
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, PortIOExpr>)
                {
                    return node.op.rfind("port_in", 0) == 0;
                }
                else if constexpr (std::is_same_v<Node, NameExpr>)
                {
                    return opaque_port_read_vars_.count(node.name) != 0;
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                {
                    return node.inner != nullptr && expr_is_port_opaque_read(*node.inner);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                {
                    return node.rhs != nullptr && expr_is_port_opaque_read(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
                {
                    if (node.lhs != nullptr && expr_is_port_opaque_read(*node.lhs))
                    {
                        return true;
                    }
                    return node.rhs != nullptr && expr_is_port_opaque_read(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, IndexExpr>)
                {
                    return node.index != nullptr && expr_is_port_opaque_read(*node.index);
                }
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                {
                    return array_lit_is_port_opaque_read(node);
                }
                return false;
            },
            e.node);
    }

    // The ArrayLiteralExpr case of expr_is_port_opaque_read, split out for
    // the same column-limit reason as array_lit_is_opaque_read.
    bool array_lit_is_port_opaque_read(const ArrayLiteralExpr& node) const
    {
        if (node.value != nullptr && expr_is_port_opaque_read(*node.value))
        {
            return true;
        }
        auto pred = [&](const Expr& el)
        {
            return expr_is_port_opaque_read(el);
        };
        return any_array_list_element(node, pred);
    }

    // True if an expression reads module-level mutable state (issue #287),
    // transitively like expr_is_opaque_read. A global's value is opaque to the
    // solver, so passing it (or an expression built from it) into a call whose
    // parameter carries a contract is unprovable.
    bool expr_is_global_read(const Expr& e) const
    {
        return std::visit(
            [&](const auto& node) -> bool
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, NameExpr>)
                {
                    return opaque_global_vars_.count(node.name) != 0;
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                {
                    return node.inner != nullptr && expr_is_global_read(*node.inner);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                {
                    return node.rhs != nullptr && expr_is_global_read(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
                {
                    if (node.lhs != nullptr && expr_is_global_read(*node.lhs))
                    {
                        return true;
                    }
                    return node.rhs != nullptr && expr_is_global_read(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, IndexExpr>)
                {
                    return node.index != nullptr && expr_is_global_read(*node.index);
                }
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                {
                    return array_lit_is_global_read(node);
                }
                return false;
            },
            e.node);
    }

    // The ArrayLiteralExpr case of expr_is_global_read, split out for the
    // same column-limit reason as array_lit_is_opaque_read.
    bool array_lit_is_global_read(const ArrayLiteralExpr& node) const
    {
        if (node.value != nullptr && expr_is_global_read(*node.value))
        {
            return true;
        }
        auto pred = [&](const Expr& el) { return expr_is_global_read(el); };
        return any_array_list_element(node, pred);
    }

    void add_opaque_read_note(Diagnostic& d, bool is_port, bool is_global)
    {
        Related note;
        if (is_global)
        {
            note.message = "module-level mutable state is opaque to the verifier; "
                           "cannot prove this contract";
        }
        else
        {
            note.message = is_port ? "port I/O read is opaque; cannot prove this contract"
                                   : "MMIO read is opaque; cannot prove this contract";
        }
        note.span = std::nullopt;
        d.notes.push_back(std::move(note));
    }

    // Pick the opaque-contract message for a clause kind ("refinement",
    // "ensures", "contract", "call contract") and the value's provenance.
    // Module-level mutable state (issue #287) gets its own message so the
    // diagnostic says WHY the contract is unprovable, not "MMIO read". The
    // noun preserves the wording the opaque-read diagnostics used before
    // #287: "argument" for call-contract checks (the value crossed a call
    // boundary as an argument), "result" for ensures-on-return checks, and
    // "value" elsewhere.
    static std::string opaque_contract_message(std::string_view clause, bool is_port,
                                               bool is_global, const char* noun = "value")
    {
        if (is_global)
        {
            return "cannot prove " + std::string(clause) +
                   " on module-level mutable state (opaque to the verifier)";
        }
        return is_port
                   ? "cannot prove " + std::string(clause) + " on opaque port I/O read " + noun
                   : "cannot prove " + std::string(clause) + " on opaque MMIO read " + noun;
    }

    // Hard diagnostic for a contract that mentions an opaque read value
    // (MMIO, port I/O, or module-level mutable state). The build must fail
    // rather than silently accept an unprovable contract.
    void reject_opaque_read_contract(Span span, std::string_view message, bool is_port = false,
                                     bool is_global = false)
    {
        auto d = error_at(span, std::string(message));
        add_opaque_read_note(d, is_port, is_global);
        diags_.push_back(std::move(d));
    }

    // Whether the array element reads a clause made are proved in bounds
    // (Check) or only assumed to have been (Trust). A clause is checked
    // where it is first stated or proved: a `requires` in its own function,
    // an `ensures` at each exit, a loop invariant at entry and after each
    // iteration. Where the clause is only relied on (a callee's `requires`
    // at a call site, an inherited `ensures`, an invariant assumed at a loop
    // head) its reads were already checked at the place it was stated.
    enum class ReadUse
    {
        Check,
        Trust,
    };

    static z3::expr bind_quantified(const z3::expr& body,
                                    const std::vector<z3::expr>& vars)
    {
        if (vars.empty())
        {
            return body;
        }
        z3::expr_vector bound(body.ctx());
        for (const auto& v : vars)
        {
            bound.push_back(v);
        }
        return z3::forall(bound, body);
    }

    z3::expr read_in_bounds(const ArrayRead& read, const ArrayMeta& meta)
    {
        const z3::expr len =
            solver_.context().int_val(std::to_string(meta.len).c_str());
        return read.index >= 0 && read.index < len;
    }

    // What is known about the value of an element read, under the same
    // rules as an element read in an expression: the exact value of a
    // `const` array at a constant index, else an ingested or `const` array's
    // value range, else the element width's range.
    std::optional<z3::expr> element_fact(const ArrayRead& read,
                                         const ArrayMeta& meta)
    {
        auto& ctx = solver_.context();
        std::int64_t const_idx = 0;
        if (meta.const_values.has_value() &&
            read.index.is_numeral_i64(const_idx) && const_idx >= 0 &&
            static_cast<std::size_t>(const_idx) < meta.const_values->size())
        {
            return read.element ==
                   ctx.int_val((*meta.const_values)[static_cast<std::size_t>(
                       const_idx)]);
        }
        if (meta.ingest_bounds.has_value())
        {
            return read.element >= ctx.int_val(meta.ingest_bounds->first) &&
                   read.element <= ctx.int_val(meta.ingest_bounds->second);
        }
        if (has_range_fact(meta.elem_kind))
        {
            const z3::expr max = ctx.int_val(
                std::string(unsigned_max_value_decimal(meta.elem_kind))
                    .c_str());
            return read.element >= 0 && read.element <= max;
        }
        return std::nullopt;
    }

    // Proves that a read's index is in bounds wherever the read is
    // evaluated, given the facts in force and `extra_facts`.
    void check_read_in_bounds(const ArrayRead& read, const ArrayMeta& meta,
                              const std::vector<z3::expr>& extra_facts)
    {
        const z3::expr goal = bind_quantified(
            z3::implies(read.guard, read_in_bounds(read, meta)),
            read.bound_vars);
        solver_.push();
        for (const auto& fact : facts_)
        {
            solver_.add(fact);
        }
        for (const auto& fact : extra_facts)
        {
            solver_.add(fact);
        }
        solver_.add(!goal);
        const auto res = solver_.check();
        if (res != CheckResult::Unsat)
        {
            report_read_out_of_bounds(read, meta, res);
        }
        solver_.pop();
    }

    void report_read_out_of_bounds(const ArrayRead& read,
                                   const ArrayMeta& meta, CheckResult res)
    {
        std::string message =
            "array index out of bounds for '" + std::string(read.array) +
            "' in a contract (array length " + std::to_string(meta.len) + ")";
        if (res == CheckResult::Unknown)
        {
            message += " (solver returned unknown)";
        }
        Diagnostic d = error_at(read.span, message);
        if (res == CheckResult::Sat && read.bound_vars.empty() &&
            read.index.is_const())
        {
            add_model_note(d, {read.index});
        }
        d.notes.push_back(
            Related{.message = "guard the read, e.g. `0 <= i && i < " +
                               std::to_string(meta.len) + " && " +
                               std::string(read.array) + "[i] ...`",
                    .span = std::nullopt});
        diags_.push_back(std::move(d));
    }

    // Records what the reads of one lowered clause imply, then (for Check)
    // proves their bounds. The facts are added first: an index may itself
    // be an element read (`a[b[i]]`).
    void process_array_reads(
        const std::vector<ArrayRead>& reads,
        const std::unordered_map<std::string_view, ArrayMeta>& metas,
        ReadUse use, const std::vector<z3::expr>& extra_facts)
    {
        for (const auto& read : reads)
        {
            const ArrayMeta& meta = metas.at(read.array);
            if (const auto fact = element_fact(read, meta))
            {
                facts_.push_back(bind_quantified(
                    z3::implies(read.guard && read_in_bounds(read, meta),
                                *fact),
                    read.bound_vars));
            }
        }
        for (const auto& read : reads)
        {
            if (use == ReadUse::Check)
            {
                check_read_in_bounds(read, metas.at(read.array), extra_facts);
            }
        }
    }

    // Lowers a contract clause that may read array elements. `base` says
    // which arrays exist and what they hold. Returns the clause, or the
    // diagnostic that stopped it.
    std::variant<z3::expr, Diagnostic>
    lower_clause(const curlee::parser::Pred& pred, const LoweringContext& base,
                 ReadUse use, bool int_valued = false,
                 const std::vector<z3::expr>& extra_facts = {})
    {
        std::vector<ArrayRead> reads;
        LoweringContext ctx = base;
        ctx.array_reads = &reads;
        auto lowered = int_valued ? lower_predicate_int(pred, ctx)
                                  : lower_predicate(pred, ctx);
        if (std::holds_alternative<Diagnostic>(lowered))
        {
            return std::get<Diagnostic>(std::move(lowered));
        }
        process_array_reads(reads, *ctx.array_meta, use, extra_facts);
        return std::get<z3::expr>(std::move(lowered));
    }

    // Assumes `pred` for the rest of the scope. A `requires` may read
    // array elements; every other caller (a refinement) may not.
    void add_fact(const curlee::parser::Pred& pred, bool allow_reads = false)
    {
        // Opaque read values can never satisfy a contract: reject unconditionally
        // before attempting to lower, so no opaque-derived contract can silently pass.
        if (pred_mentions_opaque_read(pred))
        {
            const bool is_port = pred_mentions_port_opaque_read(pred);
            const bool is_global = pred_mentions_global(pred);
            reject_opaque_read_contract(pred.span,
                                        opaque_contract_message("contract", is_port, is_global),
                                        is_port, is_global);
            return;
        }
        auto lowered = allow_reads
                           ? lower_clause(pred, lower_ctx_, ReadUse::Check)
                           : lower_predicate(pred, lower_ctx_);
        if (std::holds_alternative<Diagnostic>(lowered))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return;
        }
        facts_.push_back(std::get<z3::expr>(lowered));
    }

    // Discharge a float-specific obligation discovered while lowering — the
    // §4.3 step-3 divisor floor, the §4.3 step-4 magnitude bound, or the §5.2
    // Int -> float exactness limit. SAT is a *verification failure* with a
    // model, never a hard error: the construct is in fragment, the proof just
    // fails. (The B1 rule that makes this an obligation rather than an
    // assumption.)
    void check_float_obligation(Span span, const z3::expr& obligation, const std::string& message,
                                const std::vector<z3::expr>& model_vars)
    {
        solver_.push();
        for (const auto& fact : facts_)
        {
            solver_.add(fact);
        }
        solver_.add(!obligation);
        const auto res = solver_.check();

        if (res == CheckResult::Sat)
        {
            Diagnostic d = error_at(span, message);
            add_model_note(d, model_vars);
            add_hint_note(d);
            diags_.push_back(std::move(d));
        }
        else if (res == CheckResult::Unknown)
        {
            Diagnostic d = error_at(span, message + " (solver returned unknown)");
            add_hint_note(d);
            diags_.push_back(std::move(d));
        }

        solver_.pop();
    }

    // The §4.3 step-4 magnitude/finiteness obligation, raised for every float
    // term a proved clause depends on: `|r| <= MAX(F)` must be proven, and
    // operand-magnitude bounds that justify the step-3 error terms must be
    // pinned. Unprovable ⇒ verification failure, never an assumption — this is
    // what stops an intermediate overflow to Inf from being "proved" bounded.
    void check_float_magnitudes(Span span, const std::vector<FloatTerm>& terms,
                                const std::vector<FloatObligation>& extra_obligations)
    {
        // The extra obligations (the §4.3 step-3 divisor floor, the §5.2
        // Int -> float exactness limit) come FIRST: an unproven floor means the
        // runtime divisor can cross zero (and Inf is not modelled), so the
        // division's own term is not meaningfully bounded — reporting the
        // magnitude failure for it as well would be noise on top of the real
        // finding. Each obligation carries its own message and model variables,
        // and the list is drained exactly once (no duplicated diagnostics).
        for (const auto& obligation : extra_obligations)
        {
            check_float_obligation(span, obligation.goal, obligation.message,
                                   obligation.model_vars);
        }
        for (const auto& term : terms)
        {
            // No model variables: the obligation's term is a compound Real
            // expression, so a model over it would print internal sub-terms
            // rather than anything a user could act on.
            check_float_obligation(
                span, float_abs(term.r) <= float_max_finite(solver_.context(), term.kind),
                "floating-point magnitude obligation not discharged: |r| can exceed the finite "
                "range of " +
                    std::string(curlee::types::to_string(term.kind)),
                {});
        }
    }

    // Discharge every float obligation lowering buffered but no clause or float
    // return consumed — the §4.3 step-3 divisor floor of a division and the §5.2
    // Int -> float exactness limit of `f32(x)`/`f64(x)`. Called on EVERY function
    // exit path (a `return`, or falling off the end of the body) so a division
    // in an Int-returning (or clause-free) function can never leave its floor
    // obligation undischarged (issue #305 phase F3 review).
    void drain_pending_float_obligations(Span span)
    {
        std::vector<FloatObligation> pending;
        pending.swap(pending_float_obligations_);
        for (const auto& obligation : pending)
        {
            check_float_obligation(span, obligation.goal, obligation.message,
                                   obligation.model_vars);
        }
    }

    // Prove a clause that mentions floating-point values (issue #305 §4.3 step
    // 5): the obligation is the *margin-dominated* relation, and every float
    // term the clause depends on carries the step-4 magnitude obligation. Both
    // are verification failures when unprovable, never assumptions.
    void check_float_clause(const curlee::parser::Pred& clause, const LoweringContext& ctx,
                            const std::vector<z3::expr>& extra_facts, const std::string& message)
    {
        std::vector<FloatTerm> terms;
        std::vector<FloatObligation> floor_obligations;
        // Drain the obligations discovered while the enclosing expressions were
        // lowered (a division in an initializer, an Int -> float conversion), so
        // they are discharged at this first use rather than dropped.
        floor_obligations.swap(pending_float_obligations_);
        LoweringContext clause_ctx = ctx;
        clause_ctx.float_term_log = &terms;
        clause_ctx.float_extra_obligations = &floor_obligations;
        auto lowered = lower_predicate_obligation(clause, clause_ctx);
        if (std::holds_alternative<Diagnostic>(lowered))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return;
        }
        auto obligation = std::get<FloatClauseObligation>(std::move(lowered));
        check_obligation(clause, clause_ctx, obligation.goal, clause.span, extra_facts, message);
        check_float_magnitudes(clause.span, terms, floor_obligations);
    }

    // A `where` refinement on a *computed* float binding (issue #305 §4.3 step
    // 6, B2): legal only once its margin obligation and the magnitude
    // obligations are discharged; the discharged relation is then assumed (which
    // is sound because every downstream obligation re-applies the margin rule).
    void add_float_refinement_fact(const curlee::parser::Pred& refinement)
    {
        if (pred_mentions_opaque_read(refinement))
        {
            const bool is_port = pred_mentions_port_opaque_read(refinement);
            const bool is_global = pred_mentions_global(refinement);
            reject_opaque_read_contract(
                refinement.span, opaque_contract_message("refinement", is_port, is_global),
                is_port, is_global);
            return;
        }
        check_float_clause(refinement, lower_ctx_, {},
                           "floating-point refinement is not discharged");
        auto assumed = lower_predicate(refinement, lower_ctx_);
        if (std::holds_alternative<z3::expr>(assumed))
        {
            facts_.push_back(std::get<z3::expr>(std::move(assumed)));
        }
    }

    // Discharge a float-bearing callee's `requires` clauses at the call site
    // (issue #305 F3). Only a signature whose parameters are ALL floating point
    // reaches here: for one, every parameter binds to the caller's argument
    // carrier directly, so no synthetic symbol is needed and the caller's local
    // bindings cannot be mistaken for the callee's parameters (a mixed
    // float/Int signature keeps the F1 fail-closed diagnostic instead).
    void check_float_call_requires(const CallExpr& call, const FunctionSig& sig)
    {
        if (sig.decl == nullptr || sig.decl->requires_clauses.empty())
        {
            return;
        }
        LoweringContext call_ctx(solver_.context());
        call_ctx.ghost_fns = &ghost_fns_;
        for (std::size_t i = 0; i < call.args.size() && i < sig.params.size(); ++i)
        {
            if (!curlee::types::is_float_kind(sig.params[i]))
            {
                // Only the float parameters are bound here; the Int/Bool ones are
                // the Int/Bool path's business (and a mixed signature never
                // reaches this point — collect_signatures rejects its clauses).
                continue;
            }
            auto arg_res = lower_expr(call.args[i]);
            if (std::holds_alternative<Diagnostic>(arg_res))
            {
                diags_.push_back(std::get<Diagnostic>(std::move(arg_res)));
                return;
            }
            auto value = std::get<ExprValue>(std::move(arg_res));
            if (!value.fterm.has_value())
            {
                // The argument is not modellable; the requires clause cannot be
                // discharged, and assuming it would be unsound.
                diags_.push_back(error_at(
                    call.args[i].span,
                    "verification cannot model this floating-point argument, so the callee's "
                    "'requires' clause cannot be discharged"));
                return;
            }
            call_ctx.float_terms.emplace(sig.decl->params[i].name, *value.fterm);
        }
        for (const auto& req : sig.decl->requires_clauses)
        {
            check_float_clause(req, call_ctx, {}, "requires clause not satisfied");
        }
    }

    // `f64(x)` / `f32(x)` (issue #305 §5.2): the only explicit Int <-> float and
    // F32 <-> F64 conversions. An Int -> float conversion is exact only up to
    // the format's exact-integer limit, so the limit is raised as an obligation
    // rather than assumed; F32 -> F64 widening is exact; F64 -> F32 rounds and
    // adds the F32 rounding term.
    ExprLowerResult lower_float_conversion(const Expr& e, const NameExpr& conv, const Expr& arg)
    {
        const TypeKind target = (conv.name == "f32") ? TypeKind::F32 : TypeKind::F64;
        // The ordinary argument walk (check_expr_for_calls) already discharged
        // any array-bounds obligation inside the argument, so the conversion
        // lowers it with the bounds check suppressed — no duplicate diagnostic.
        const bool saved = bounds_check_enabled_;
        bounds_check_enabled_ = false;
        auto arg_res = lower_expr(arg);
        bounds_check_enabled_ = saved;
        if (std::holds_alternative<Diagnostic>(arg_res))
        {
            return std::get<Diagnostic>(std::move(arg_res));
        }
        auto value = std::get<ExprValue>(std::move(arg_res));

        z3::context& c = solver_.context();
        if (value.fterm.has_value())
        {
            FloatTerm term = *value.fterm;
            if (term.kind == TypeKind::F32 && target == TypeKind::F64)
            {
                term.kind = TypeKind::F64;
            }
            else if (term.kind == TypeKind::F64 && target == TypeKind::F32)
            {
                term.e = term.e + float_unit_roundoff(c, TypeKind::F32) * float_abs(term.r);
                term.exact = false;
                term.kind = TypeKind::F32;
            }
            term.lexeme = {};
            record_float_term(lower_ctx_, term);
            return ExprValue{c.bool_val(true), target, false, std::move(term), std::nullopt};
        }

        if (value.kind != TypeKind::Int && !is_phys_element_kind(value.kind))
        {
            return error_at(e.span,
                            "a floating-point conversion expects an Int or floating-point "
                            "operand");
        }
        const z3::expr real = z3::to_real(value.expr);
        const z3::expr exact_bound =
            float_abs(real) <= float_exact_int_limit(c, target);
        FloatTerm term{real, c.real_val(0), target, false, {}};
        record_float_term(lower_ctx_, term);
        if (lower_ctx_.float_extra_obligations != nullptr)
        {
            lower_ctx_.float_extra_obligations->push_back(
                FloatObligation{exact_bound, std::string(kIntToFloatExactnessMessage),
                                {value.expr}});
        }
        else
        {
            check_float_obligation(e.span, exact_bound, std::string(kIntToFloatExactnessMessage),
                                   {value.expr});
        }
        return ExprValue{c.bool_val(true), target, false, std::move(term), std::nullopt};
    }

    // True when `e` contains a floating-point ordering comparison — the only
    // shape whose condition lowering needs the §4.3 step-6 asymmetric branch
    // facts. Everything else keeps the pre-F3 exact lowering, byte for byte.
    bool expr_has_float_comparison(const Expr& e) const
    {
        return std::visit(
            [&](const auto& node) -> bool
            {
                using Node = std::decay_t<decltype(node)>;
                using curlee::lexer::TokenKind;
                if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
                {
                    const bool comparison =
                        node.op == TokenKind::Less || node.op == TokenKind::LessEqual ||
                        node.op == TokenKind::Greater || node.op == TokenKind::GreaterEqual ||
                        node.op == TokenKind::EqualEqual || node.op == TokenKind::BangEqual;
                    if (comparison &&
                        (expr_is_float(*node.lhs) || expr_is_float(*node.rhs)))
                    {
                        return true;
                    }
                    return expr_has_float_comparison(*node.lhs) ||
                           expr_has_float_comparison(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                {
                    return expr_has_float_comparison(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                {
                    return expr_has_float_comparison(*node.inner);
                }
                return false;
            },
            e.node);
    }

    // Build the §4.3 step-6 branch facts of a condition. Non-float sub-formulas
    // contribute their exact term (assume == prove == value, deny == !value);
    // `&&`/`||`/`!` combine them, which is what makes a *mixed* condition like
    // `v >= lo && i < n` sound. Returns false when a sub-expression cannot be
    // lowered (the ordinary lowering already reported why).
    bool lower_condition_facts(const Expr& e, std::optional<BranchFacts>& out)
    {
        return std::visit(
            [&](const auto& node) -> bool
            {
                using Node = std::decay_t<decltype(node)>;
                using curlee::lexer::TokenKind;
                if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                {
                    return lower_condition_facts(*node.inner, out);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                {
                    if (node.op != TokenKind::Bang)
                    {
                        return false;
                    }
                    std::optional<BranchFacts> inner;
                    if (!lower_condition_facts(*node.rhs, inner) || !inner.has_value())
                    {
                        return false;
                    }
                    // Negation role composition, mirroring the predicate
                    // lowering site (predicate_lowering.cpp):
                    //   assume(!A) = deny(A)      `!A => deny(A)`
                    //   prove(!A)  = !assume(A)   contrapositive of
                    //                             `A => assume(A)`
                    //   deny(!A)   = assume(A)    `!!A = A` and `A => assume(A)`
                    // `deny(A)` is only necessary for `!A`, never sufficient,
                    // so it must not stand in for `prove(!A)`.
                    out = BranchFacts{inner->deny, !inner->assume, inner->assume};
                    return true;
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
                {
                    const bool is_and = node.op == TokenKind::AndAnd;
                    const bool is_or = node.op == TokenKind::OrOr;
                    if (is_and || is_or)
                    {
                        std::optional<BranchFacts> lhs;
                        std::optional<BranchFacts> rhs;
                        if (!lower_condition_facts(*node.lhs, lhs) ||
                            !lower_condition_facts(*node.rhs, rhs) || !lhs.has_value() ||
                            !rhs.has_value())
                        {
                            return false;
                        }
                        out = is_and
                                  ? BranchFacts{lhs->assume && rhs->assume,
                                                lhs->prove && rhs->prove,
                                                lhs->deny || rhs->deny}
                                  : BranchFacts{lhs->assume || rhs->assume,
                                                lhs->prove || rhs->prove,
                                                lhs->deny && rhs->deny};
                        return true;
                    }
                }
                auto lowered = lower_expr(e);
                if (!std::holds_alternative<ExprValue>(lowered))
                {
                    return false;
                }
                auto value = std::get<ExprValue>(std::move(lowered));
                if (value.facts.has_value())
                {
                    out = *value.facts;
                    return true;
                }
                if (value.kind != TypeKind::Bool)
                {
                    return false;
                }
                out = BranchFacts{value.expr, value.expr, !value.expr};
                return true;
            },
            e.node);
    }

    // Assume a condition (or its negation) in the current context. A float
    // condition must go through the branch facts: assuming the bare relation is
    // the reviewed soundness bug (B2).
    void assume_condition_fact(const Expr& cond, bool negated)
    {
        if (expr_has_float_comparison(cond))
        {
            std::optional<BranchFacts> facts;
            if (lower_condition_facts(cond, facts) && facts.has_value())
            {
                facts_.push_back(negated ? facts->deny : facts->assume);
            }
            return;
        }
        auto lowered_cond = lower_expr(cond);
        if (std::holds_alternative<ExprValue>(lowered_cond))
        {
            auto cond_value = std::get<ExprValue>(std::move(lowered_cond));
            if (cond_value.kind == TypeKind::Bool)
            {
                facts_.push_back(negated ? !cond_value.expr : cond_value.expr);
            }
        }
    }

    // A struct array's field, resolved once: its own metadata (length,
    // struct name), its Z3 array-sort term, and the field's verifier kind
    // (Int/Bool) — bundled so callers need one lookup, not three. Finding
    // the field in array_field_vars already means scalar_struct_field_kind
    // succeeded for it when the array was declared (the only way in —
    // fresh_struct_array_field_symbols), so find_struct_array_field's own
    // re-derivation of the kind below cannot fail.
    struct StructArrayFieldRef
    {
        const ArrayMeta* meta;
        z3::expr array_term;
        TypeKind field_kind;
    };

    Diagnostic unknown_array_error(Span span, std::string_view array_name)
    {
        return error_at(span,
                        "unknown array '" + std::string(array_name) + "'");
    }

    std::variant<StructArrayFieldRef, Diagnostic> find_struct_array_field(
        Span span, std::string_view array_name, std::string_view field_name)
    {
        const auto meta_it = array_meta_.find(array_name);
        if (meta_it == array_meta_.end() ||
            meta_it->second.elem_kind != TypeKind::Struct)
        {
            return unknown_array_error(span, array_name);
        }
        const ArrayMeta& meta = meta_it->second;
        const auto& arr_fields = lower_ctx_.array_field_vars.at(array_name);
        const auto field_it = arr_fields.find(field_name);
        if (field_it == arr_fields.end())
        {
            return error_at(span, "unknown or unmodeled struct field '" +
                                      std::string(field_name) + "'");
        }
        const auto kind = struct_field_kind(meta.struct_name, field_name);
        return StructArrayFieldRef{&meta, field_it->second, *kind};
    }

    // Lowers `index_expr`, validates it is Int-kinded, and (when enabled)
    // discharges its bounds obligation against `len` — every step a
    // struct array's field read/write needs before touching its own Z3
    // array term.
    std::variant<ExprValue, Diagnostic> lower_checked_index(
        Span span, std::string_view array_name, const Expr& index_expr,
        std::uint64_t len)
    {
        auto idx_res = lower_expr(index_expr);
        if (std::holds_alternative<Diagnostic>(idx_res))
        {
            return std::get<Diagnostic>(std::move(idx_res));
        }
        auto idx = std::get<ExprValue>(std::move(idx_res));
        if (idx.kind != TypeKind::Int)
        {
            return error_at(span, "array index must be an Int expression");
        }
        if (bounds_check_enabled_)
        {
            check_array_index_bounds(span, array_name, idx.expr, len);
        }
        return idx;
    }

    // Resolves `array_name.field_name` at `index_expr` to its field ref
    // and its lowered, bounds-checked index — the shared first half of
    // both a struct array field READ (lower_struct_array_field_read) and
    // WRITE (lower_struct_field_assign_inputs).
    std::variant<std::pair<StructArrayFieldRef, z3::expr>, Diagnostic>
    resolve_struct_array_field_access(Span span, std::string_view array_name,
                                      const Expr& index_expr,
                                      std::string_view field_name)
    {
        auto found = find_struct_array_field(span, array_name, field_name);
        if (std::holds_alternative<Diagnostic>(found))
        {
            return std::get<Diagnostic>(std::move(found));
        }
        const auto ref = std::get<StructArrayFieldRef>(found);
        auto idx_res =
            lower_checked_index(span, array_name, index_expr, ref.meta->len);
        if (std::holds_alternative<Diagnostic>(idx_res))
        {
            return std::get<Diagnostic>(std::move(idx_res));
        }
        return std::pair{ref, std::get<ExprValue>(std::move(idx_res)).expr};
    }

    // The value read from a struct array's field at `idx`. A module-level
    // array's contents are opaque (a call may have written it, and no
    // per-function state follows that), so each read is a fresh
    // unconstrained symbol; a local array's read is exact (select).
    z3::expr struct_array_read_term(const StructArrayFieldRef& ref,
                                    const z3::expr& idx)
    {
        if (ref.meta->global)
        {
            return fresh_symbol("global_struct_field", ref.field_kind);
        }
        return z3::select(ref.array_term, idx);
    }

    // `a[i].x`: a struct array element's field, composed directly rather
    // than through lower_expr's own IndexExpr case — there is no single Z3
    // term for "the whole struct at index i" (see array_field_vars's own
    // comment), only one per field.
    ExprLowerResult lower_struct_array_field_read(Span span,
                                                  std::string_view array_name,
                                                  const Expr& index_expr,
                                                  std::string_view field_name)
    {
        auto resolved = resolve_struct_array_field_access(
            span, array_name, index_expr, field_name);
        if (std::holds_alternative<Diagnostic>(resolved))
        {
            return std::get<Diagnostic>(std::move(resolved));
        }
        const auto [ref, idx] =
            std::get<std::pair<StructArrayFieldRef, z3::expr>>(resolved);
        return ExprValue{struct_array_read_term(ref, idx), ref.field_kind,
                         false};
    }

    // `p.x`: a plain struct-typed name's field, or `result.x` — though
    // `result` never appears in lower_expr's own input (only in a Pred, via
    // PredMember), so struct_field_vars is the only source here.
    ExprLowerResult lower_struct_field_read(Span span,
                                            std::string_view base_name,
                                            std::string_view field_name)
    {
        const auto vars_it = lower_ctx_.struct_field_vars.find(base_name);
        if (vars_it == lower_ctx_.struct_field_vars.end())
        {
            return error_at(span, "'" + std::string(base_name) +
                                      "' is not a struct value here");
        }
        const auto field_it = vars_it->second.find(field_name);
        if (field_it == vars_it->second.end())
        {
            return error_at(span, "unknown or unmodeled struct field '" +
                                      std::string(field_name) + "'");
        }
        return ExprValue{field_it->second.expr, field_it->second.kind, false};
    }

    ExprLowerResult lower_expr(const Expr& e)
    {
        return std::visit(
            [&](const auto& node) -> ExprLowerResult
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::IntExpr>)
                {
                    // Plain decimal Int literals are accepted directly by Z3's
                    // numeral parser (arbitrary precision): keep them on that
                    // path so literals in [2^63, 2^64-1] stay positive (review
                    // finding, issue #276 — routing them through int64_t
                    // corrupted them to negative) and literals >= 2^64 verify
                    // exactly. Hex/underscore lexemes (PhysAddrLiteral forms,
                    // e.g. `0x0E` inside a runtime port offset or a write()
                    // value) are not accepted by Z3's numeral parser, so
                    // convert them to a plain decimal numeral STRING first
                    // (issue #276: a runtime port like `io_base + 0x0E` lowers
                    // through here).
                    std::string numeral(node.lexeme);
                    if (!is_plain_decimal_literal(node.lexeme))
                    {
                        // Arbitrary-precision conversion: hex/underscore
                        // lexemes at or above 2^64 (e.g.
                        // `0x1_0000_0000_0000_0000` or
                        // `18_446_744_073_709_551_616`) overflow
                        // parse_port_literal's uint64_t, so routing through a
                        // fixed-width integer is not an option — the raw
                        // lexeme sent to int_val() would make Z3 throw
                        // z3::exception and abort the process (review round 2,
                        // rc=134). The decimal string keeps Z3's
                        // arbitrary-precision path, so 2^64 verifies like its
                        // plain-decimal form. Malformed lexemes get a clean
                        // diagnostic instead of a crash.
                        const auto decimal = int_literal_to_decimal(node.lexeme);
                        if (!decimal.has_value())
                        {
                            return error_at(e.span, "invalid integer literal '" +
                                                        std::string(node.lexeme) + "'");
                        }
                        numeral = std::move(*decimal);
                    }
                    auto lowered = try_int_val(numeral);
                    if (!lowered.has_value())
                    {
                        return error_at(e.span, "invalid integer literal '" +
                                                    std::string(node.lexeme) + "'");
                    }
                    return ExprValue{std::move(*lowered), TypeKind::Int, true};
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::FloatExpr>)
                {
                    // F3 (issue #305 §4.3 step 2): the literal lowers to its
                    // `(r, e)` carrier — `r` the exact decimal value, `e` the
                    // exact rounding residual in the recorded format (F64 when
                    // the type checker recorded none). The lexeme is kept so a
                    // sibling operand of the other format can re-interpret it.
                    const auto recorded = type_info_.type_of(e.id);
                    const TypeKind kind =
                        (recorded.has_value() && curlee::types::is_float_kind(recorded->kind))
                            ? recorded->kind
                            : TypeKind::F64;
                    std::string literal_error;
                    auto term =
                        lower_float_literal(lower_ctx_.ctx, node.lexeme, kind, literal_error);
                    if (!term.has_value())
                    {
                        return error_at(e.span, literal_error);
                    }
                    record_float_term(lower_ctx_, *term);
                    return ExprValue{lower_ctx_.ctx.bool_val(true), kind, true, *term, std::nullopt};
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BoolExpr>)
                {
                    return ExprValue{solver_.context().bool_val(node.value), TypeKind::Bool, true};
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::StringExpr>)
                {
                    return error_at(e.span, "verification does not support String expressions");
                }
                else if constexpr (std::is_same_v<Node, NameExpr>)
                {
                    if (auto found = lookup_var(node.name); found.has_value())
                    {
                        return *found;
                    }
                    // A float-typed binding the carrier models lowers through
                    // its `(r, e)` pair (issue #305 F3). Only a float name with
                    // NO carrier falls through to the fail-closed diagnostic.
                    if (auto it = lower_ctx_.float_terms.find(node.name);
                        it != lower_ctx_.float_terms.end())
                    {
                        record_float_term(lower_ctx_, it->second);
                        return ExprValue{lower_ctx_.ctx.bool_val(true), it->second.kind, false,
                                         it->second, std::nullopt};
                    }
                    if (lower_ctx_.float_vars.contains(node.name))
                    {
                        return error_at(e.span, "verification cannot model the floating-point "
                                                "value '" +
                                                    std::string(node.name) + "' here");
                    }
                    return error_at(e.span, "unknown name '" + std::string(node.name) + "'");
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                {
                    auto rhs_res = lower_expr(*node.rhs);
                    if (std::holds_alternative<Diagnostic>(rhs_res))
                    {
                        return std::get<Diagnostic>(rhs_res);
                    }
                    auto rhs = std::get<ExprValue>(rhs_res);

                    using curlee::lexer::TokenKind;
                    if (node.op == TokenKind::Minus)
                    {
                        if (rhs.fterm.has_value())
                        {
                            // Negation is exact: `r` flips, `e` is unchanged. The
                            // lexeme is dropped (the token carries no sign, so a
                            // later re-interpretation must not resurrect `+v`).
                            FloatTerm term = *rhs.fterm;
                            term.r = -term.r;
                            term.lexeme = {};
                            record_float_term(lower_ctx_, term);
                            return ExprValue{lower_ctx_.ctx.bool_val(true), rhs.kind,
                                             rhs.is_literal, term, std::nullopt};
                        }
                        if (rhs.kind != TypeKind::Int)
                        {
                            return error_at(e.span, "unary '-' expects Int expression");
                        }
                        return ExprValue{-rhs.expr, TypeKind::Int, rhs.is_literal};
                    }
                    if (node.op == TokenKind::Bang)
                    {
                        if (rhs.kind != TypeKind::Bool)
                        {
                            return error_at(e.span, "unary '!' expects Bool expression");
                        }
                        return ExprValue{!rhs.expr, TypeKind::Bool, false};
                    }
                    // Bitwise complement: exact two's-complement identity
                    // ~x == -x - 1 over the 64-bit Int model (issue #270).
                    if (node.op == TokenKind::Tilde)
                    {
                        if (rhs.kind != TypeKind::Int &&
                            !curlee::types::is_phys_element_kind(rhs.kind))
                        {
                            return error_at(e.span, "unary '~' expects Int expression");
                        }
                        return ExprValue{(-rhs.expr) - 1, TypeKind::Int, rhs.is_literal};
                    }

                    return error_at(e.span, "unsupported unary operator in expression");
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
                {
                    auto lhs_res = lower_expr(*node.lhs);
                    if (std::holds_alternative<Diagnostic>(lhs_res))
                    {
                        return std::get<Diagnostic>(lhs_res);
                    }
                    auto rhs_res = lower_expr(*node.rhs);
                    if (std::holds_alternative<Diagnostic>(rhs_res))
                    {
                        return std::get<Diagnostic>(rhs_res);
                    }
                    auto lhs = std::get<ExprValue>(lhs_res);
                    auto rhs = std::get<ExprValue>(rhs_res);

                    using curlee::lexer::TokenKind;

                    // Floating point (issue #305 F3 §4.3). A float operand may
                    // only meet another float operand — never an Int/Bool one
                    // (step 1's "no coercion"), and the two share the carrier
                    // helpers with the predicate path so the error bounds cannot
                    // drift apart. A float ordering comparison produces a Bool
                    // *with branch facts*; only the if/while handlers may consume
                    // it (a Bool binding is already a front-end hard error).
                    if (lhs.fterm.has_value() || rhs.fterm.has_value())
                    {
                        if (!(lhs.fterm.has_value() && rhs.fterm.has_value()))
                        {
                            return error_at(e.span,
                                            "a floating-point value cannot be combined with an "
                                            "Int/Bool value in a verification expression");
                        }
                        switch (node.op)
                        {
                        case TokenKind::Plus:
                        case TokenKind::Minus:
                        case TokenKind::Star:
                        case TokenKind::Slash:
                        {
                            auto op_res = float_binary_op(lower_ctx_, node.op, e.span,
                                                          *lhs.fterm, *rhs.fterm);
                            if (std::holds_alternative<Diagnostic>(op_res))
                            {
                                return std::get<Diagnostic>(std::move(op_res));
                            }
                            FloatTerm term = std::get<FloatTerm>(std::move(op_res));
                            return ExprValue{lower_ctx_.ctx.bool_val(true), term.kind, false,
                                             std::move(term), std::nullopt};
                        }
                        case TokenKind::Less:
                        case TokenKind::LessEqual:
                        case TokenKind::Greater:
                        case TokenKind::GreaterEqual:
                        case TokenKind::EqualEqual:
                        case TokenKind::BangEqual:
                        {
                            const bool ordering = node.op != TokenKind::EqualEqual &&
                                                  node.op != TokenKind::BangEqual;
                            auto facts_res =
                                ordering ? float_relation(lower_ctx_, node.op, e.span, *lhs.fterm,
                                                          *rhs.fterm)
                                         : float_equality_facts(lower_ctx_, node.op, e.span,
                                                                *lhs.fterm, *rhs.fterm);
                            if (std::holds_alternative<Diagnostic>(facts_res))
                            {
                                return std::get<Diagnostic>(std::move(facts_res));
                            }
                            BranchFacts facts = std::get<BranchFacts>(std::move(facts_res));
                            return ExprValue{facts.assume, TypeKind::Bool, false, std::nullopt,
                                             facts};
                        }
                        default:
                            return error_at(e.span,
                                            "this operator is not supported on floating-point "
                                            "operands in verification");
                        }
                    }

                    switch (node.op)
                    {
                    case TokenKind::Plus:
                    case TokenKind::Minus:
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int)
                        {
                            return error_at(e.span, "arithmetic expects Int expressions");
                        }
                        return ExprValue{node.op == TokenKind::Plus ? (lhs.expr + rhs.expr)
                                                                    : (lhs.expr - rhs.expr),
                                         TypeKind::Int, lhs.is_literal && rhs.is_literal};

                    case TokenKind::Star:
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int)
                        {
                            return error_at(e.span, "'*' expects Int expressions");
                        }
                        if (!lhs.is_literal && !rhs.is_literal)
                        {
                            return error_at(e.span, "non-linear multiplication is not supported");
                        }
                        return ExprValue{lhs.expr * rhs.expr, TypeKind::Int,
                                         lhs.is_literal && rhs.is_literal};

                    // Division: truncating toward zero (C11 6.5.5), matching
                    // the VM and codegen — see trunc_div's doc comment
                    // (predicate_lowering.h) for why Z3's own `/` (Euclidean)
                    // disagrees for a negative operand.
                    case TokenKind::Slash:
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int)
                        {
                            return error_at(e.span, "'/' expects Int expressions");
                        }
                        {
                            const z3::expr div = trunc_div(lhs.expr, rhs.expr);
                            const bool lit = lhs.is_literal && rhs.is_literal;
                            return ExprValue{div, TypeKind::Int, lit};
                        }

                    // Modulo: sign follows the dividend (C11 6.5.5), matching
                    // the VM and codegen — see trunc_rem's doc comment
                    // (predicate_lowering.h).
                    case TokenKind::Percent:
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int)
                        {
                            return error_at(e.span, "'%' expects Int expressions");
                        }
                        {
                            const z3::expr rem = trunc_rem(lhs.expr, rhs.expr);
                            const bool lit = lhs.is_literal && rhs.is_literal;
                            return ExprValue{rem, TypeKind::Int, lit};
                        }

                    // Bitwise operators (issue #270): bit-precise 64-bit model.
                    // Int (and unsigned element kinds, which the verifier treats
                    // as Int-sort values) are lowered through Z3's bit-vector
                    // theory: int2bv(64, x) takes the 64-bit two's-complement
                    // pattern, the bitwise op runs in that domain, and
                    // bv2int(_, signed) interprets the result back as a signed
                    // Int. Right shift is ARITHMETIC (bvashr), per the documented
                    // Int semantics. Shift amounts are taken mod 64 by Z3's bv
                    // semantics; protocol code uses constant small shifts.
                    case TokenKind::Amp:
                    case TokenKind::Pipe:
                    case TokenKind::Caret:
                    case TokenKind::ShiftLeft:
                    case TokenKind::ShiftRight:
                    {
                        const bool lhs_ok =
                            lhs.kind == TypeKind::Int ||
                            curlee::types::is_phys_element_kind(lhs.kind);
                        const bool rhs_ok =
                            rhs.kind == TypeKind::Int ||
                            curlee::types::is_phys_element_kind(rhs.kind);
                        if (!lhs_ok || !rhs_ok)
                        {
                            return error_at(e.span, "bitwise operators expect Int expressions");
                        }
                        if (node.op == TokenKind::ShiftRight)
                        {
                            if (const auto shifted =
                                    constant_shift_right(lhs.expr, rhs.expr))
                            {
                                return ExprValue{*shifted, TypeKind::Int,
                                                 lhs.is_literal &&
                                                     rhs.is_literal};
                            }
                        }
                        constexpr unsigned kWidth = 64;
                        const z3::expr lhs_bv = z3::int2bv(kWidth, lhs.expr);
                        const z3::expr rhs_bv = z3::int2bv(kWidth, rhs.expr);
                        z3::expr result_bv = lhs_bv & rhs_bv;
                        if (node.op == TokenKind::Pipe)
                        {
                            result_bv = lhs_bv | rhs_bv;
                        }
                        else if (node.op == TokenKind::Caret)
                        {
                            result_bv = lhs_bv ^ rhs_bv;
                        }
                        else if (node.op == TokenKind::ShiftLeft)
                        {
                            result_bv = z3::shl(lhs_bv, rhs_bv);
                        }
                        else if (node.op == TokenKind::ShiftRight)
                        {
                            result_bv = z3::ashr(lhs_bv, rhs_bv);
                        }
                        return ExprValue{z3::bv2int(result_bv, true), TypeKind::Int,
                                         lhs.is_literal && rhs.is_literal};
                    }

                    case TokenKind::EqualEqual:
                    case TokenKind::BangEqual:
                        if (lhs.kind != rhs.kind)
                        {
                            return error_at(e.span, "equality expects matching expression types");
                        }
                        return ExprValue{node.op == TokenKind::EqualEqual ? (lhs.expr == rhs.expr)
                                                                          : (lhs.expr != rhs.expr),
                                         TypeKind::Bool, false};

                    case TokenKind::Less:
                    case TokenKind::LessEqual:
                    case TokenKind::Greater:
                    case TokenKind::GreaterEqual:
                    {
                        if (lhs.kind != TypeKind::Int || rhs.kind != TypeKind::Int)
                        {
                            return error_at(e.span, "comparison expects Int expressions");
                        }
                        z3::expr cmp = lhs.expr < rhs.expr;
                        if (node.op == TokenKind::LessEqual)
                        {
                            cmp = lhs.expr <= rhs.expr;
                        }
                        if (node.op == TokenKind::Greater)
                        {
                            cmp = lhs.expr > rhs.expr;
                        }
                        if (node.op == TokenKind::GreaterEqual)
                        {
                            cmp = lhs.expr >= rhs.expr;
                        }
                        return ExprValue{cmp, TypeKind::Bool, false};
                    }

                    case TokenKind::AndAnd:
                    case TokenKind::OrOr:
                        if (lhs.kind != TypeKind::Bool || rhs.kind != TypeKind::Bool)
                        {
                            return error_at(e.span, "boolean operators expect Bool expressions");
                        }
                        return ExprValue{node.op == TokenKind::AndAnd ? (lhs.expr && rhs.expr)
                                                                      : (lhs.expr || rhs.expr),
                                         TypeKind::Bool, false};

                    default:
                        break;
                    }

                    return error_at(e.span, "unsupported binary operator in expression");
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysExpr>)
                {
                    // Second-line enforcement: the address must be a constant literal.
                    // The front-end guarantees this, but the verifier does not trust the AST.
                    if (!is_phys_address_literal(node.lexeme))
                    {
                        return error_at(e.span, "physical address must be a constant literal");
                    }
                    const auto elem_kind =
                        curlee::types::phys_element_kind_from_name(node.element_kind);
                    if (!elem_kind.has_value())
                    {
                        return error_at(e.span, "unsupported Phys element kind '" +
                                                    std::string(node.element_kind) + "'");
                    }
                    // Lower to a constant of the opaque sort. The constant name embeds the
                    // element kind and the address lexeme so distinct addresses stay distinct.
                    const std::string const_name =
                        "phys_" + std::string(node.element_kind) + "_" + std::string(node.lexeme);
                    const z3::sort& sort = phys_sort(node.element_kind);
                    return ExprValue{solver_.context().constant(const_name.c_str(), sort),
                                     TypeKind::Phys, true};
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysReadExpr>)
                {
                    // read() lowers to the uninterpreted function phys_read : Phys<T> -> T.
                    // No axioms constrain it, so the returned value is opaque to the solver.
                    if (node.base == nullptr) // GCOVR_EXCL_LINE
                    {
                        return error_at(e.span, "missing Phys base in read()"); // GCOVR_EXCL_LINE
                    }
                    auto base_res = lower_expr(*node.base);
                    if (std::holds_alternative<Diagnostic>(base_res))
                    {
                        return std::get<Diagnostic>(base_res);
                    }
                    auto base = std::get<ExprValue>(base_res);
                    if (base.kind != TypeKind::Phys)
                    {
                        return error_at(e.span, "read() can only be called on a Phys<T> value");
                    }
                    const std::string_view elem = base_phys_element_kind(*node.base);
                    if (elem.empty())
                    {
                        return error_at(e.span, "cannot determine Phys element kind");
                    }
                    const z3::expr read_val = phys_read_fn(elem)(base.expr);
                    const auto range_kind = range_fact_kind_for_tag(elem);
                    if (range_kind.has_value())
                    {
                        push_range_fact(read_val, *range_kind);
                    }
                    return ExprValue{read_val, TypeKind::Int, false};
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysWriteExpr>)
                {
                    // write(v) lowers to the uninterpreted function phys_write : Phys<T> x T ->
                    // Unit. No axioms relate it to read(), so writes are opaque too.
                    if (node.base == nullptr || node.value == nullptr) // GCOVR_EXCL_LINE
                    {
                        return error_at(e.span,
                                        "missing Phys base or value in write()"); // GCOVR_EXCL_LINE
                    }
                    auto base_res = lower_expr(*node.base);
                    if (std::holds_alternative<Diagnostic>(base_res))
                    {
                        return std::get<Diagnostic>(base_res);
                    }
                    auto base = std::get<ExprValue>(base_res);
                    if (base.kind != TypeKind::Phys)
                    {
                        return error_at(e.span, "write() can only be called on a Phys<T> value");
                    }
                    auto value_res = lower_expr(*node.value);
                    if (std::holds_alternative<Diagnostic>(value_res))
                    {
                        return std::get<Diagnostic>(value_res);
                    }
                    auto value = std::get<ExprValue>(value_res);
                    const std::string_view elem = base_phys_element_kind(*node.base);
                    if (elem.empty())
                    {
                        return error_at(e.span, "cannot determine Phys element kind");
                    }
                    // Unit result: represent with a dummy Bool true (Unit is not a Z3 sort).
                    (void)phys_write_fn(elem)(base.expr, value.expr);
                    return ExprValue{solver_.context().bool_val(true), TypeKind::Unit, false};
                }
                else if constexpr (std::is_same_v<Node, PortIOExpr>)
                {
                    const std::string_view width = port_width_for_op(node.op);
                    if (width.empty())
                    {
                        return error_at(e.span,
                                        "unknown port I/O builtin '" + std::string(node.op) + "'");
                    }

                    // The port is an extra argument to the uninterpreted
                    // read/write functions (issue #276). Constant literal ports
                    // keep today's behavior: they lower to their integer value
                    // (hex/underscore forms are converted to a decimal numeral
                    // because Z3's rational parser does not accept them).
                    // Runtime ports (a let-bound base plus a constant offset,
                    // the virtio_net.c pattern) lower to an opaque term; reads
                    // stay opaque because no axioms constrain port_in_<b|w|l>.
                    if (node.port == nullptr) // GCOVR_EXCL_LINE
                    {
                        return error_at(e.span, "missing port I/O address"); // GCOVR_EXCL_LINE
                    }
                    z3::expr port_term = solver_.context().int_val(0);
                    if (const auto* lit = std::get_if<curlee::parser::IntExpr>(&node.port->node);
                        lit != nullptr && is_phys_address_literal(lit->lexeme))
                    {
                        const auto port_value = parse_port_literal(lit->lexeme);
                        if (!port_value.has_value())
                        {
                            return error_at(e.span, "port I/O address must be a constant literal");
                        }
                        // int_val(uint64_t) is exact for the full 64-bit range;
                        // narrowing through a signed int would truncate literals
                        // at or above 2^31 (same defect class as the general
                        // IntExpr lowering fix, issue #276 review finding).
                        port_term = solver_.context().int_val(*port_value);
                    }
                    else
                    {
                        auto port_res = lower_expr(*node.port);
                        if (std::holds_alternative<Diagnostic>(port_res))
                        {
                            return std::get<Diagnostic>(std::move(port_res));
                        }
                        auto port_val = std::get<ExprValue>(std::move(port_res));
                        if (port_val.kind != TypeKind::Int)
                        {
                            return error_at(e.span, "port I/O address must be an Int expression");
                        }
                        port_term = port_val.expr;
                    }

                    if (node.op.rfind("port_out", 0) == 0)
                    {
                        // Writes lower to the uninterpreted function
                        // port_out_<b|w|l> : Int x Int -> Unit. No axioms relate
                        // writes to reads, so writes are opaque too.
                        if (node.value == nullptr) // GCOVR_EXCL_LINE
                        {
                            return error_at(e.span, "missing port I/O write value"); // GCOVR_EXCL_LINE
                        }
                        auto value_res = lower_expr(*node.value);
                        if (std::holds_alternative<Diagnostic>(value_res))
                        {
                            return std::get<Diagnostic>(value_res);
                        }
                        auto value = std::get<ExprValue>(value_res);
                        if (value.kind != TypeKind::Int && !is_phys_element_kind(value.kind))
                        {
                            return error_at(e.span,
                                            "port I/O write value must be an integer expression");
                        }
                        // Unit result: represent with a dummy Bool true (Unit is not a Z3 sort).
                        (void)port_out_fn(width)(port_term, value.expr);
                        return ExprValue{solver_.context().bool_val(true), TypeKind::Unit, false};
                    }

                    // Reads lower to the uninterpreted function port_in_<b|w|l> : Int -> Int.
                    // No axioms constrain them, so the returned value is opaque to the solver.
                    const z3::expr port_read_val = port_in_fn(width)(port_term);
                    const auto port_range_kind = range_fact_kind_for_tag(width);
                    if (port_range_kind.has_value())
                    {
                        push_range_fact(port_read_val, *port_range_kind);
                    }
                    return ExprValue{port_read_val, TypeKind::Int, false};
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>)
                {
                    // A runtime-address read lowers to the uninterpreted
                    // function phys_read_at_<kind> : Int -> Int (issue #279).
                    // The address is a general Int/U64 expression (a runtime
                    // value — the boot-stub-captured multiboot2 info base plus
                    // a mutable byte cursor), lowered like any other Int
                    // expression; no axioms constrain the function, so the
                    // returned value is opaque to the solver exactly like a
                    // Phys<T>.read() or port_in* read.
                    const std::string_view elem = runtime_phys_read_element_kind(node.op);
                    if (elem.empty())
                    {
                        return error_at(e.span, "unknown runtime phys read builtin '" +
                                                    std::string(node.op) + "'");
                    }
                    if (node.addr == nullptr) // GCOVR_EXCL_LINE
                    {
                        return error_at(e.span, "missing runtime phys read address"); // GCOVR_EXCL_LINE
                    }
                    auto addr_res = lower_expr(*node.addr);
                    if (std::holds_alternative<Diagnostic>(addr_res))
                    {
                        return std::get<Diagnostic>(std::move(addr_res));
                    }
                    auto addr = std::get<ExprValue>(std::move(addr_res));
                    if (addr.kind != TypeKind::Int && !is_phys_element_kind(addr.kind))
                    {
                        return error_at(e.span,
                                        "runtime phys read address must be an integer expression");
                    }
                    const z3::expr at_read_val =
                        phys_read_at_fn(elem)(addr.expr);
                    const auto at_range_kind = range_fact_kind_for_tag(elem);
                    if (at_range_kind.has_value())
                    {
                        push_range_fact(at_read_val, *at_range_kind);
                    }
                    return ExprValue{at_read_val, TypeKind::Int, false};
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>)
                {
                    // A runtime-address write lowers to the uninterpreted
                    // function phys_write_at_<kind> : Int x Int -> Unit (issue
                    // #285). The address is a general Int/U64 expression and
                    // the value is the unsigned width named by the builtin (an
                    // Int value is adapted by the type checker), both lowered
                    // like any other expression. A write is a side effect with
                    // no verifier axioms — nothing to prove, same as
                    // Phys<T>.write() and port_out_* — so the application is
                    // discarded and the expression is Unit.
                    const std::string_view elem = runtime_phys_write_element_kind(node.op);
                    if (elem.empty())
                    {
                        return error_at(e.span, "unknown runtime phys write builtin '" +
                                                    std::string(node.op) + "'");
                    }
                    if (node.addr == nullptr || node.value == nullptr) // GCOVR_EXCL_LINE
                    {
                        return error_at(e.span,
                                        "missing runtime phys write address or value"); // GCOVR_EXCL_LINE
                    }
                    auto addr_res = lower_expr(*node.addr);
                    if (std::holds_alternative<Diagnostic>(addr_res))
                    {
                        return std::get<Diagnostic>(std::move(addr_res));
                    }
                    auto addr = std::get<ExprValue>(std::move(addr_res));
                    if (addr.kind != TypeKind::Int && !is_phys_element_kind(addr.kind))
                    {
                        return error_at(e.span,
                                        "runtime phys write address must be an integer expression");
                    }
                    auto value_res = lower_expr(*node.value);
                    if (std::holds_alternative<Diagnostic>(value_res))
                    {
                        return std::get<Diagnostic>(std::move(value_res));
                    }
                    auto value = std::get<ExprValue>(std::move(value_res));
                    if (value.kind != TypeKind::Int && !is_phys_element_kind(value.kind))
                    {
                        return error_at(e.span,
                                        "runtime phys write value must be an integer expression");
                    }
                    // Unit result: represent with a dummy Bool true (Unit is not a Z3 sort).
                    (void)phys_write_at_fn(elem)(addr.expr, value.expr);
                    return ExprValue{solver_.context().bool_val(true), TypeKind::Unit, false};
                }
                else if constexpr (std::is_same_v<Node, AddrOfExpr>)
                {
                    // `addr_of(arr)` lowers to a per-array opaque Int constant
                    // (issue #286): the address of Curlee-owned array storage
                    // is stable within a function (the same array binding
                    // always has the same address), so the constant is created
                    // once per BINDING and reused — `let a = addr_of(q)` then
                    // `a == addr_of(q)` is provable. The constant is keyed by
                    // the binding's unique id (review round 1): two different
                    // arrays that shadow the same name map to DISTINCT
                    // constants, so the solver never conflates their
                    // addresses (it previously proved `addr_of(static q) ==
                    // addr_of(local q)`, false in real execution). The VALUE
                    // stays uninterpreted (trusted/opaque like the other
                    // unsafe primitives): the verifier never assumes the
                    // address is anything in particular, and contracts can
                    // compare but not derive it. Unlike an MMIO read, addr_of
                    // is NOT an opaque read: two addr_of(q) calls on the same
                    // binding cannot differ, so bindings from it are normal
                    // Int bindings with equality facts, not opaque-marked.
                    if (node.target == nullptr) // GCOVR_EXCL_LINE
                    {
                        return error_at(e.span, "missing addr_of target"); // GCOVR_EXCL_LINE
                    }
                    const auto* target_name = std::get_if<NameExpr>(&node.target->node);
                    if (target_name == nullptr)
                    {
                        return error_at(e.span,
                                        "addr_of requires a fixed-size array binding");
                    }
                    const auto meta_it = array_meta_.find(target_name->name);
                    if (meta_it == array_meta_.end())
                    {
                        return error_at(e.span,
                                        "addr_of requires a fixed-size array binding");
                    }
                    return ExprValue{addr_of_const(target_name->name, meta_it->second.binding_id),
                                     TypeKind::Int, false};
                }
                else if constexpr (std::is_same_v<Node, CallExpr>)
                {
                    // `f64(i)` / `f32(i)` are the explicit Int -> float
                    // conversions (issue #305 §5.2), and `f64(x)`/`f32(x)`
                    // between float formats. They are the only calls that lower
                    // to a float carrier.
                    if (node.callee != nullptr && node.args.size() == 1)
                    {
                        const auto* conv_name = std::get_if<NameExpr>(&node.callee->node);
                        if (conv_name != nullptr &&
                            (conv_name->name == "f64" || conv_name->name == "f32"))
                        {
                            return lower_float_conversion(e, *conv_name, node.args[0]);
                        }
                    }
                    // A call to a float-signature callee cannot be modelled: its
                    // clauses are hard-errored in collect_signatures, so it can
                    // never carry a live contract. Getting here for one means the
                    // result IS needed (a direct, un-needed float-signature call
                    // is accepted unconstrained by the let/assignment handlers
                    // before lowering, FU-2), so report the precise reason rather
                    // than the generic "calls are not supported" message.
                    if (node.callee != nullptr)
                    {
                        if (const auto* name = std::get_if<NameExpr>(&node.callee->node))
                        {
                            const auto it = functions_.find(name->name);
                            if (it != functions_.end() && it->second.float_signature)
                            {
                                return error_at(
                                    e.span,
                                    "verification cannot model the result of '" +
                                        std::string(name->name) +
                                        "' because its signature involves floating-point values");
                            }
                        }
                    }
                    return error_at(e.span, "calls are not supported in verification expressions");
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                {
                    return lower_expr(*node.inner);
                }
                else if constexpr (std::is_same_v<Node, IndexExpr>)
                {
                    // `arr[i]` lowers to select(arr, i). The base must be a
                    // plain array binding (the type checker rejects anything
                    // else); the index is an Int expression whose bounds
                    // obligation is discharged here (suppressed only inside
                    // the static fuel cost model).
                    if (node.base == nullptr || node.index == nullptr)
                    {
                        return error_at(e.span, "invalid array index expression");
                    }
                    const auto* base_name = std::get_if<NameExpr>(&node.base->node);
                    if (base_name == nullptr)
                    {
                        return error_at(e.span, "only array bindings can be indexed in "
                                                "verification expressions");
                    }
                    const auto meta_it = array_meta_.find(base_name->name);
                    if (meta_it == array_meta_.end())
                    {
                        return error_at(e.span,
                                        "unknown array '" + std::string(base_name->name) + "'");
                    }
                    auto arr = lookup_array(base_name->name);
                    if (!arr.has_value())
                    {
                        return error_at(e.span, "unknown array '" +
                                                    std::string(base_name->name) + "'");
                    }
                    auto idx_res = lower_expr(*node.index);
                    if (std::holds_alternative<Diagnostic>(idx_res))
                    {
                        return std::get<Diagnostic>(std::move(idx_res));
                    }
                    auto idx = std::get<ExprValue>(std::move(idx_res));
                    if (idx.kind != TypeKind::Int)
                    {
                        return error_at(e.span, "array index must be an Int expression");
                    }
                    if (bounds_check_enabled_)
                    {
                        check_array_index_bounds(e.span, base_name->name, idx.expr,
                                                 meta_it->second.len);
                    }
                    // Unsigned element arrays lower to Int values (the same
                    // widening the scalar U* lets use), so the element kind
                    // surfaces as Int or Bool in the solver fragment.
                    const TypeKind elem_kind = meta_it->second.elem_kind;
                    const TypeKind lowered_kind =
                        is_widening_unsigned(elem_kind) ? TypeKind::Int : elem_kind;
                    const z3::expr elem_val = z3::select(*arr, idx.expr);
                    // Every U8/U16/U32 element read carries its width's range
                    // fact (`q[t[i]]` on a `t: [U8; N]` needs no explicit
                    // contract to prove `t[i] < 256`). A `const` array's own
                    // compile-time-known content is stronger still: at a
                    // constant index, the read's EXACT value is known (not
                    // just its range); at a variable index, its min/max
                    // (shared with an ingested array's own bound) is the
                    // best available fact. Only one of these three replaces
                    // the width-only fact; they are not stacked.
                    std::int64_t const_idx = 0;
                    if (meta_it->second.const_values.has_value() &&
                        idx.expr.is_numeral_i64(const_idx) && const_idx >= 0 &&
                        static_cast<std::size_t>(const_idx) <
                            meta_it->second.const_values->size())
                    {
                        const auto& vals = *meta_it->second.const_values;
                        const auto idx_z = static_cast<std::size_t>(const_idx);
                        auto& ctx = solver_.context();
                        facts_.push_back(elem_val == ctx.int_val(vals[idx_z]));
                    }
                    else if (meta_it->second.ingest_bounds.has_value())
                    {
                        const auto bounds = *meta_it->second.ingest_bounds;
                        push_bounds_fact(elem_val, bounds.first, bounds.second);
                    }
                    else if (has_range_fact(elem_kind))
                    {
                        push_range_fact(elem_val, elem_kind);
                    }
                    return ExprValue{elem_val, lowered_kind, false,
                                     std::nullopt, std::nullopt};
                }
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                {
                    // `[v; N]` is only valid as a `let` initializer; the
                    // array-let handler (check_array_let) models it. Anywhere
                    // else the type checker has already rejected it; this is
                    // defense in depth.
                    return error_at(e.span, "array literals are only supported as 'let' "
                                            "initializers in verification expressions");
                }
                else if constexpr (std::is_same_v<Node, MemberExpr>)
                {
                    if (node.base == nullptr)
                    {
                        return error_at(e.span, "invalid member access");
                    }
                    // `a[i].x`: a struct array element's field. The access is
                    // recorded at the `a[i]` span, the one codegen looks up
                    // to place a runtime bounds guard.
                    const auto* idx = std::get_if<IndexExpr>(&node.base->node);
                    if (idx != nullptr && idx->base != nullptr &&
                        idx->index != nullptr)
                    {
                        const auto* arr_name =
                            std::get_if<NameExpr>(&idx->base->node);
                        if (arr_name != nullptr)
                        {
                            return lower_struct_array_field_read(
                                node.base->span, arr_name->name, *idx->index,
                                node.member);
                        }
                    }
                    // `p.x`: a plain struct-typed name's field.
                    const auto* base_name =
                        std::get_if<NameExpr>(&node.base->node);
                    if (base_name == nullptr)
                    {
                        return error_at(e.span,
                                        "struct field access requires a "
                                        "plain name base in verification "
                                        "expressions");
                    }
                    return lower_struct_field_read(e.span, base_name->name,
                                                   node.member);
                }

                return error_at(e.span, "unsupported expression in verification");
            },
            e.node);
    }

    void add_goal_note(Diagnostic& d, const curlee::parser::Pred& pred)
    {
        Related note;
        note.message = "goal: " + pred_to_string(pred);
        note.span = std::nullopt;
        d.notes.push_back(std::move(note));
    }

    void add_hint_note(Diagnostic& d)
    {
        Related note;
        note.message = "hint: add or strengthen preconditions/refinements to satisfy this contract";
        note.span = std::nullopt;
        d.notes.push_back(std::move(note));
    }

    void add_model_note(Diagnostic& d, const std::vector<z3::expr>& vars)
    {
        auto model = solver_.model_for(vars);
        if (!model.has_value() || model->entries.empty())
        {
            return;
        }
        Related note;
        note.message = "model:\n" + Solver::format_model(*model);
        note.span = std::nullopt;
        d.notes.push_back(std::move(note));
    }

    // Per-access array index bounds obligation (issue #278): every element
    // read/write must be provably in `0..len-1` under the current facts. The
    // solver is checked for a model of `!(0 <= idx && idx < len)`; a model
    // (or an Unknown answer) fails the obligation with the index model.
    // Constant indices out of range are rejected earlier by the type checker;
    // this gate covers symbolic (loop-carried) indices and is the verifier's
    // defense-in-depth for constants too.
    void check_array_index_bounds(Span span, std::string_view array_name, const z3::expr& idx,
                                  std::uint64_t len)
    {
        solver_.push();
        for (const auto& fact : facts_)
        {
            solver_.add(fact);
        }
        const z3::expr len_term = solver_.context().int_val(std::to_string(len).c_str());
        const z3::expr obligation = (idx >= 0) && (idx < len_term);
        solver_.add(!obligation);
        const auto res = solver_.check();

        if (res == CheckResult::Sat)
        {
            Diagnostic d = error_at(span, "array index out of bounds for '" +
                                              std::string(array_name) + "' (array length " +
                                              std::to_string(len) + ")");
            add_model_note(d, {idx});
            add_hint_note(d);
            diags_.push_back(std::move(d));
        }
        else if (res == CheckResult::Unknown)
        {
            Diagnostic d = error_at(span, "array index out of bounds for '" +
                                              std::string(array_name) +
                                              "' (solver returned unknown; cannot prove index in "
                                              "0.." +
                                              std::to_string(len - 1) + ")");
            add_hint_note(d);
            diags_.push_back(std::move(d));
        }

        record_access_soundness(span, idx, len, res);
        solver_.pop();
    }

    // Records whether THIS access's bounds proof (just computed above) is
    // sound for every loop iteration, independent of the diagnostic path
    // above: `res` can be Unsat (no counterexample against the CURRENT
    // facts) while still being unsound, because inside a single-pass loop
    // those facts only describe the loop-entry state. A constant index that
    // is in range is always sound, wherever it appears.
    void record_access_soundness(Span span, const z3::expr& idx,
                                 std::uint64_t len, CheckResult res)
    {
        std::int64_t const_idx = 0;
        if (idx.is_numeral_i64(const_idx) && const_idx >= 0 &&
            static_cast<std::uint64_t>(const_idx) < len)
        {
            return;
        }
        if (single_pass_depth_ > 0 || res != CheckResult::Unsat)
        {
            unproven_array_accesses_.push_back(span);
        }
    }

    // Assumes `0 <= value <= max` for a U8/U16/U32-width value into the
    // running fact base: every value of that width fits by construction,
    // whatever produced it (an array element, a parameter, or an opaque
    // hardware read) — the SAME range check_narrowing_store proves for a
    // STORE, assumed here instead for a READ (there is nothing to prove: a
    // value already typed at this width cannot hold anything else at
    // runtime, so assuming its range is sound, not merely convenient).
    // Facts are scoped like any other (see push_scope/pop_scope): a fact
    // pushed here is visible for the rest of the current scope and any
    // nested one, and is discarded when that scope's block exits. Callers
    // only call this for `has_range_fact(kind)` kinds; U64 has no such fact.
    void push_range_fact(const z3::expr& value, TypeKind kind)
    {
        const z3::expr max_term = solver_.context().int_val(
            std::string(unsigned_max_value_decimal(kind)).c_str());
        facts_.push_back(value >= 0 && value <= max_term);
    }

    // Same shape as push_range_fact, for an explicit [min, max] instead of
    // a width's own [0, 2^k - 1] — an ingested array's compile-time-derived
    // bound, which is often tighter than its declared element kind's width.
    void push_bounds_fact(const z3::expr& value, std::int64_t min_v,
                          std::int64_t max_v)
    {
        auto& ctx = solver_.context();
        facts_.push_back(value >= ctx.int_val(min_v) &&
                         value <= ctx.int_val(max_v));
    }

    // Per-store narrowing-range obligation: every value stored into an
    // unsigned array element must be provably in `0..max` for that
    // element's width. Before this, the verifier accepted ANY Int value
    // here — a `[U8; N]` element write silently truncates at runtime with
    // no proof or diagnostic. Mirrors check_array_index_bounds's shape
    // exactly (push facts, negate, check) and its single-pass soundness
    // tracking (record_narrowing_soundness), per the array-bounds
    // obligation's own soundness model.
    //
    // U64 checks `val >= 0` only, no upper bound: the verifier's `Int` is
    // Z3's UNBOUNDED integer sort, with no relation to the real 64-bit
    // machine range the VM and codegen use at runtime (see
    // docs/loop-contracts.md), so an upper bound of `2^64 - 1` is never
    // provable for an otherwise-unconstrained value: Z3 can always pick
    // something even larger (e.g. `2^64`) as a "counterexample" that no
    // real Int could ever hold. Every value a real Int can hold already
    // fits U64's range on the non-negative side, so this loses no real
    // proof.
    void check_narrowing_store(Span span, std::string_view array_name,
                               const z3::expr& val, TypeKind elem_kind)
    {
        solver_.push();
        for (const auto& fact : facts_)
        {
            solver_.add(fact);
        }
        z3::expr obligation = val >= 0;
        if (elem_kind != TypeKind::U64)
        {
            const z3::expr max_term = solver_.context().int_val(
                std::string(unsigned_max_value_decimal(elem_kind)).c_str());
            obligation = obligation && (val <= max_term);
        }
        solver_.add(!obligation);
        const auto res = solver_.check();

        if (res == CheckResult::Sat || res == CheckResult::Unknown)
        {
            add_narrowing_diagnostic(span, array_name, val, elem_kind, res);
        }

        record_narrowing_soundness(span, val, elem_kind, res);
        solver_.pop();
    }

    // The Sat/Unknown diagnostic branch of check_narrowing_store, split out
    // to keep that function within the project's function-size limit.
    void add_narrowing_diagnostic(Span span, std::string_view array_name,
                                  const z3::expr& val, TypeKind elem_kind,
                                  CheckResult res)
    {
        const std::string kind_name(curlee::types::to_string(elem_kind));
        const std::string range_note =
            elem_kind == TypeKind::U64
                ? std::string("must be non-negative")
                : "max " + std::string(unsigned_max_value_decimal(elem_kind));
        if (res == CheckResult::Sat)
        {
            Diagnostic d = error_at(
                span, "narrowing store out of range for '" +
                          std::string(array_name) + "' (" + kind_name + ", " +
                          range_note + ")");
            add_model_note(d, {val});
            add_hint_note(d);
            diags_.push_back(std::move(d));
            return;
        }
        Diagnostic d = error_at(
            span, "narrowing store out of range for '" +
                      std::string(array_name) +
                      "' (solver returned unknown; cannot prove the "
                      "value fits " +
                      kind_name + ")");
        add_hint_note(d);
        diags_.push_back(std::move(d));
    }

    // Same rationale as record_access_soundness, for the narrowing-range
    // obligation instead of the array-bounds one.
    void record_narrowing_soundness(Span span, const z3::expr& val,
                                    TypeKind elem_kind, CheckResult res)
    {
        std::int64_t const_val = 0;
        if (val.is_numeral_i64(const_val) && const_val >= 0 &&
            fits_unsigned_kind(const_val, elem_kind))
        {
            return;
        }
        if (single_pass_depth_ > 0 || res != CheckResult::Unsat)
        {
            unproven_narrowing_stores_.push_back({span, elem_kind});
        }
    }

    void check_obligation(const curlee::parser::Pred& pred, const LoweringContext& ctx,
                          const z3::expr& obligation, Span span,
                          const std::vector<z3::expr>& extra_facts, std::string_view message)
    {
        solver_.push();
        for (const auto& fact : facts_)
        {
            solver_.add(fact);
        }
        for (const auto& fact : extra_facts)
        {
            solver_.add(fact);
        }
        solver_.add(!obligation);
        const auto res = solver_.check();

        if (res == CheckResult::Sat)
        {
            Diagnostic d = error_at(span, std::string(message));
            add_goal_note(d, pred);
            add_model_note(d, model_vars_for_pred(pred, ctx));
            add_hint_note(d);
            diags_.push_back(std::move(d));
        }
        else if (res == CheckResult::Unknown)
        {
            Diagnostic d = error_at(span, std::string(message) + " (solver returned unknown)");
            add_goal_note(d, pred);
            add_hint_note(d);
            diags_.push_back(std::move(d));
        }

        solver_.pop();
    }

    // Re-lower a callee's contract-block snapshots into a call-site lowering
    // context (`ctx`, which already maps the callee's params to the caller's
    // argument expressions). Each snapshot name is bound to a fresh constant
    // equal to its pre-state value; `insert_or_assign` guarantees the callee's
    // snapshot WINS over any caller binding with the same name, so inherited
    // requires/ensures resolve the snapshot to the callee's pre-state, never a
    // colliding caller value (soundness).
    void lower_callee_snapshots(const FunctionSig& sig, LoweringContext& ctx)
    {
        for (const auto* g : sig.ghost_lets)
        {
            if (g == nullptr)
            {
                continue;
            }
            // lower_expr reads the member lower_ctx_; temporarily substitute
            // ctx's bindings so the snapshot's source expression (which may
            // reference the callee's params) resolves to the caller's argument
            // expressions.
            auto saved_int = std::move(lower_ctx_.int_vars);
            auto saved_bool = std::move(lower_ctx_.bool_vars);
            lower_ctx_.int_vars = ctx.int_vars;
            lower_ctx_.bool_vars = ctx.bool_vars;
            auto snap = lower_expr(g->value);
            lower_ctx_.int_vars = std::move(saved_int);
            lower_ctx_.bool_vars = std::move(saved_bool);

            if (std::holds_alternative<ExprValue>(snap))
            {
                auto value = std::get<ExprValue>(std::move(snap));
                // The constant name must be unique PER CALL SITE (and distinct
                // from the callee's own snapshot constant and any caller
                // binding with the same name), otherwise two distinct snapshots
                // would alias to the same Z3 constant and conflate values —
                // producing a false proof. The caller-binding map key collision
                // is handled by insert_or_assign; the constant-name collision
                // is handled by this unique suffix.
                const std::string snap_name = "ghost_" + std::string(g->name) + "_callsite_" +
                                              std::to_string(snapshot_counter_++);
                if (value.kind == TypeKind::Int)
                {
                    auto c = solver_.context().int_const(snap_name.c_str());
                    ctx.int_vars.insert_or_assign(g->name, c);
                    facts_.push_back(c == value.expr);
                }
                else if (value.kind == TypeKind::Bool)
                {
                    auto c = solver_.context().bool_const(snap_name.c_str());
                    ctx.bool_vars.insert_or_assign(g->name, c);
                    facts_.push_back(c == value.expr);
                }
            }
        }
    }

    // True when the type checker recorded a floating-point type for `e`. The
    // verifier has no float carrier until F3, so such an expression must never
    // be lowered as an Int — but obligations may still live inside it.
    bool expr_is_float(const Expr& e) const
    {
        const auto t = type_info_.type_of(e.id);
        return t.has_value() && curlee::types::is_float_kind(t->kind);
    }

    // True when `e` is (possibly parenthesized) exactly a call that
    // check_expr_for_calls / check_call has already handled, so the `let` and
    // assignment handlers must NOT lower it: lowering a call root can only report
    // the spurious "calls are not supported" message, and any requires clause or
    // argument obligation has already been checked (and reported) by check_call.
    // That is:
    //  - a modelled Int/Bool callee (its requires/ensures already ran), and
    //  - a callee the fragment cannot model that has NO modelled (Int/Bool)
    //    parameter, so nothing the fragment can reason about depends on its
    //    result — the binding is soundly unconstrained and goals over it simply
    //    fail to prove. A float-bearing signature can never carry a live clause
    //    (collect_signatures hard-errors every clause of a float-bearing
    //    signature), so accepting it loses no contract either.
    // A float-signature callee that ALSO has an Int/Bool parameter is excluded:
    // its unmodelled result is partly a function of a modelled value, so it is
    // genuinely needed and falls through to lowering, which reports the precise
    // "cannot model the result" message (FU-2).
    bool is_handled_direct_call(const Expr& e) const
    {
        const Expr* cur = &e;
        while (const auto* group = std::get_if<curlee::parser::GroupExpr>(&cur->node))
        {
            if (group->inner == nullptr)
            {
                return false;
            }
            cur = group->inner.get();
        }
        const auto* call = std::get_if<CallExpr>(&cur->node);
        if (call == nullptr || call->callee == nullptr)
        {
            return false;
        }
        const auto* name = std::get_if<NameExpr>(&call->callee->node);
        if (name == nullptr)
        {
            return true;
        }
        const auto it = functions_.find(name->name);
        if (it == functions_.end() || !it->second.float_signature)
        {
            return true;
        }
        for (const auto kind : it->second.params)
        {
            if (kind == TypeKind::Int || kind == TypeKind::Bool)
            {
                return false;
            }
        }
        return true;
    }

    // Walk an expression purely for the verifier obligations that live inside
    // it, without requiring the expression itself to lower to an Int/Bool value
    // (its kind may be unmodelled, e.g. Phys or a struct). Obligations are
    // attached to `IndexExpr` nodes (array-index bounds); calls are handled
    // separately by check_call / check_expr_for_calls. This is what lets a call
    // argument — including one passed to a callee the verifier does not model,
    // such as a float-signature or non-Int/Bool-parameter callee — still have
    // its bounds obligations discharged (blocker 2). It never lowers an
    // unmodelled (or float) expression as Int.
    //
    // Every node that OWNS sub-expressions is visited — the aggregate literal
    // forms (array repeat, struct literal) included, so an obligation inside an
    // element/field value is never silently skipped (F3 cleanup of FU-4, whose
    // comment previously claimed a completeness the walker did not have). A
    // `CallExpr` is the one boundary: check_call walks its arguments itself.
    void walk_expr_for_obligations(const Expr& e)
    {
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, IndexExpr>)
                {
                    // lower_expr walks the index and discharges the bounds
                    // obligation for this access.
                    auto lowered = lower_expr(e);
                    if (std::holds_alternative<Diagnostic>(lowered))
                    {
                        diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
                {
                    walk_expr_for_obligations(*node.lhs);
                    walk_expr_for_obligations(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                {
                    walk_expr_for_obligations(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                {
                    walk_expr_for_obligations(*node.inner);
                }
                else if constexpr (std::is_same_v<Node, MemberExpr>)
                {
                    if (node.base == nullptr)
                    {
                        return;
                    }
                    // `a[i].x` on an array of structs: the base IndexExpr's
                    // bounds obligation still needs discharging, but NOT via
                    // the generic IndexExpr branch above, which assumes a
                    // scalar array's single whole-array Z3 term — a struct
                    // array has none (see array_field_vars). lower_expr's
                    // own MemberExpr case, called on the WHOLE expression
                    // here (not just the base), composes the bounds check
                    // with the field lookup correctly for a struct array.
                    const auto* idx = std::get_if<IndexExpr>(&node.base->node);
                    if (idx != nullptr && idx->base != nullptr)
                    {
                        const auto* arr_name =
                            std::get_if<NameExpr>(&idx->base->node);
                        const auto meta_it =
                            arr_name != nullptr
                                ? array_meta_.find(arr_name->name)
                                : array_meta_.end();
                        if (meta_it != array_meta_.end() &&
                            meta_it->second.elem_kind == TypeKind::Struct)
                        {
                            auto lowered = lower_expr(e);
                            if (std::holds_alternative<Diagnostic>(lowered))
                            {
                                diags_.push_back(
                                    std::get<Diagnostic>(std::move(lowered)));
                            }
                            return;
                        }
                    }
                    walk_expr_for_obligations(*node.base);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::ArrayLiteralExpr>)
                {
                    if (node.value != nullptr)
                    {
                        walk_expr_for_obligations(*node.value);
                    }
                    for (const auto& el : node.list_elements)
                    {
                        walk_expr_for_obligations(el);
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::StructLiteralExpr>)
                {
                    for (const auto& field : node.fields)
                    {
                        if (field.value != nullptr)
                        {
                            walk_expr_for_obligations(*field.value);
                        }
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysReadExpr>)
                {
                    if (node.base != nullptr)
                    {
                        walk_expr_for_obligations(*node.base);
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysWriteExpr>)
                {
                    if (node.base != nullptr)
                    {
                        walk_expr_for_obligations(*node.base);
                    }
                    if (node.value != nullptr)
                    {
                        walk_expr_for_obligations(*node.value);
                    }
                }
                else if constexpr (std::is_same_v<Node, PortIOExpr>)
                {
                    if (node.port != nullptr)
                    {
                        walk_expr_for_obligations(*node.port);
                    }
                    if (node.value != nullptr)
                    {
                        walk_expr_for_obligations(*node.value);
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::RuntimePhysReadExpr>)
                {
                    if (node.addr != nullptr)
                    {
                        walk_expr_for_obligations(*node.addr);
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::RuntimePhysWriteExpr>)
                {
                    if (node.addr != nullptr)
                    {
                        walk_expr_for_obligations(*node.addr);
                    }
                    if (node.value != nullptr)
                    {
                        walk_expr_for_obligations(*node.value);
                    }
                }
                // CallExpr and every leaf are boundaries: calls are handled by
                // check_call and leaves carry no obligation.
                (void)node;
            },
            e.node);
    }

    void walk_call_args_for_obligations(const CallExpr& call)
    {
        for (const auto& arg : call.args)
        {
            walk_expr_for_obligations(arg);
        }
    }

    using StructFieldMap =
        std::unordered_map<std::string_view, StructFieldValue>;

    // Parameter kinds check_call models at a call site: scalars, plus
    // struct values (their Int/Bool fields are bound from the argument),
    // enum values (opaque to contracts, so nothing to bind), and
    // by-reference arrays (a contract cannot mention array elements, so
    // there is nothing to bind either; what the callee may do to a `&mut`
    // array is forget_mut_ref_array_facts' job).
    [[nodiscard]] static bool call_modelled_param_kind(TypeKind k)
    {
        return k == TypeKind::Int || k == TypeKind::Bool ||
               k == TypeKind::Struct || k == TypeKind::Enum ||
               k == TypeKind::Array;
    }

    // A struct argument's scalar fields, for binding the callee's struct
    // parameter: the argument's own traced field values when
    // struct_value_fields can see through it, else one fresh
    // unconstrained symbol per field — so a callee `requires` on an
    // untraceable argument is reported unproven rather than silently
    // assumed, and an inherited `ensures` states nothing false about it.
    StructFieldMap struct_arg_fields(const Expr& arg,
                                     std::string_view struct_name)
    {
        if (auto traced = struct_value_fields(arg, struct_name))
        {
            return std::move(*traced);
        }
        const auto decl_it = struct_decls_.find(struct_name);
        if (decl_it == struct_decls_.end())
        {
            return {};
        }
        return fresh_struct_field_symbols("call_arg", *decl_it->second);
    }

    // A struct/enum argument has no single Z3 value: it is walked for its
    // own obligations, a placeholder keeps `arg_exprs` aligned with the
    // parameters, and a struct's fields land in `fields`.
    void lower_aggregate_call_arg(const Expr& arg, TypeKind param_kind,
                                  const Function::Param& param,
                                  std::vector<z3::expr>& arg_exprs,
                                  std::optional<StructFieldMap>& fields)
    {
        walk_expr_for_obligations(arg);
        arg_exprs.push_back(solver_.context().int_val(0));
        if (param_kind == TypeKind::Struct)
        {
            fields = struct_arg_fields(arg, param.type.name);
        }
    }

    // Lowers one call argument, pushing its Z3 value onto `arg_exprs`.
    // False (after a diagnostic) when a scalar argument cannot be lowered.
    bool lower_call_arg(const Expr& arg, TypeKind param_kind,
                        const Function::Param& param,
                        std::vector<z3::expr>& arg_exprs,
                        std::optional<StructFieldMap>& fields)
    {
        if (param_kind == TypeKind::Struct || param_kind == TypeKind::Enum)
        {
            lower_aggregate_call_arg(arg, param_kind, param, arg_exprs,
                                     fields);
            return true;
        }
        if (param_kind == TypeKind::Array)
        {
            // A `&a` / `&mut a` argument has no scalar value; the
            // placeholder keeps `arg_exprs` aligned with the parameters.
            arg_exprs.push_back(solver_.context().bool_val(true));
            return true;
        }
        auto lowered = lower_expr(arg);
        if (std::holds_alternative<Diagnostic>(lowered))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return false;
        }
        arg_exprs.push_back(std::get<ExprValue>(lowered).expr);
        return true;
    }

    // Whether the function being checked can involve `name` in a fact (see
    // StaticEffects::mentions). What a call does to any other static is not
    // tracked, because nothing the function proves depends on it.
    bool static_is_tracked(std::string_view name) const
    {
        return !current_function_.has_value() ||
               current_function_->decl == nullptr ||
               static_effects_.mentions_static(current_function_->decl->name,
                                               name);
    }

    // Rebinds the module-level static `name` to an unknown value, as a call
    // that may write it leaves it. Does nothing when the name currently
    // denotes something else: a local or parameter that shadows the static.
    void havoc_static(std::string_view name)
    {
        const auto global = globals_.find(name);
        if (global == globals_.end() || !static_is_tracked(name))
        {
            return;
        }
        if (global->second.kind == TypeKind::Array)
        {
            havoc_static_array(name);
        }
        else if (opaque_global_vars_.contains(name))
        {
            declare_var(name, global->second.kind);
        }
    }

    // The array case of havoc_static: a struct array's fields, or the array
    // term, unless a local hides the static.
    void havoc_static_array(std::string_view name)
    {
        const auto meta = array_meta_.find(name);
        if (meta == array_meta_.end() || !meta->second.global)
        {
            return;
        }
        if (meta->second.elem_kind == TypeKind::Struct)
        {
            havoc_struct_array(name);
            return;
        }
        lower_ctx_.array_vars.insert_or_assign(name, fresh_array_symbol(name));
    }

    // A call to `callee` may write any static in its effect set. A callee
    // that is not a plain function name (a module-qualified call) is
    // assumed to write every static.
    void havoc_written_statics(const CallExpr& call)
    {
        const auto* name =
            std::get_if<curlee::parser::NameExpr>(&call.callee->node);
        if (name != nullptr)
        {
            for (const auto written : static_effects_.writes_of(name->name))
            {
                havoc_static(written);
            }
            return;
        }
        for (const auto& entry : globals_)
        {
            havoc_static(entry.first);
        }
    }

    // What a branch, block, match arm or loop leaves unknown once it ends:
    // struct state (see havoc_struct_state), and any static the construct
    // may have written through a call while a local of the same name hid
    // it — the join skips shadowed names, so the static's pre-construct
    // symbol would otherwise survive.
    void havoc_construct_state(
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    {
        havoc_struct_state(assigned_names, shadowed_names);
        for (const auto& name : assigned_names)
        {
            if (shadowed_names.count(name) != 0)
            {
                havoc_static(name);
            }
        }
    }

    // Returns (via out param) the fresh call-result symbol when the callee has
    // a scalar result, so a `let y = f(x);` binding can alias the result and
    // inherit the callee's ensures facts.
    // A function whose `modifies` clause lists some statics may write no
    // others, directly or through a call.
    void report_frame_violations()
    {
        for (const auto& v : static_effects_.frame_violations)
        {
            diags_.push_back(frame_violation_diagnostic(v));
        }
    }

    static Diagnostic frame_violation_diagnostic(const FrameViolation& v)
    {
        const std::string fn(v.function);
        const std::string name(v.static_name);
        const std::string message =
            v.callee.empty()
                ? "'" + fn + "' writes '" + name +
                      "', which its 'modifies' clause does not list"
                : "'" + fn + "' calls '" + std::string(v.callee) +
                      "', which may write '" + name +
                      "', and its 'modifies' clause does not list it";
        Diagnostic d = error_at(v.span, message);
        d.notes.push_back(Related{.message = "add '" + name +
                                             "' to the 'modifies' clause, or "
                                             "stop writing it",
                                  .span = std::nullopt});
        return d;
    }

    // ---- Static array invariants -------------------------------------
    //
    // `static a: [T; N] = init invariant P;` says P holds for the initial
    // value, after every function that writes `a` returns, and therefore
    // whenever a function that names `a` starts or a call returns. The
    // verifier proves the first two and assumes the third:
    //   - the initializer establishes it
    //   (check_static_invariant_initializers);
    //   - a function that may write `a` proves it at every return and where
    //     its body ends (check_exit_invariants);
    //   - a function assumes it on entry when it touches `a`
    //     (assume_entry_invariants), so its caller proves it before the call
    //     (prove_invariants_before_call);
    //   - after a call that may write `a` it is assumed again, for the
    //     array the call left behind (apply_call_effects).
    // A loop that writes `a` re-establishes it every iteration (see
    // check_stmt_node(WhileStmt)).

    // Registers the statics that declare an invariant and reports the ones
    // it cannot support.
    void collect_invariant_statics(const curlee::parser::Program& program)
    {
        invariant_statics_.clear();
        invariant_metas_.clear();
        for (const auto& g : program.statics)
        {
            if (!g.invariants.empty())
            {
                register_invariant_static(g);
            }
        }
    }

    void register_invariant_static(const curlee::parser::StaticVarDecl& g)
    {
        const auto meta = globals_.find(g.name);
        if (meta == globals_.end() || meta->second.kind != TypeKind::Array ||
            meta->second.elem_kind == TypeKind::Struct)
        {
            diags_.push_back(
                error_at(g.invariants.front().span,
                         "an invariant is supported on arrays of Int or "
                         "unsigned elements only"));
            return;
        }
        invariant_statics_.emplace(g.name, &g);
        invariant_metas_.emplace(
            g.name, ArrayMeta{.elem_kind = *meta->second.elem_kind,
                              .len = meta->second.array_len,
                              .ingest_bounds = meta->second.ingest_bounds,
                              .const_values = meta->second.const_values,
                              .global = true});
    }

    // A function whose signature the verifier does not support (a `String`
    // parameter, say) is not checked at all, so it cannot be shown to keep
    // an invariant. It is an error for one to write a static that has one.
    void reject_unchecked_writers(const curlee::parser::Program& program)
    {
        for (const auto& f : program.functions)
        {
            if (f.is_extern || functions_.contains(f.name))
            {
                continue;
            }
            const auto& written = static_effects_.writes_of(f.name);
            for (const auto& name : sorted_names(invariant_statics_, written))
            {
                diags_.push_back(error_at(
                    f.span, "cannot check that '" + std::string(f.name) +
                                "' keeps the invariant of '" +
                                std::string(name) +
                                "': the verifier does not support its "
                                "parameter or return types"));
            }
        }
    }

    // The keys of `statics` that are in `names`, in order.
    template <class Map>
    static std::vector<std::string_view> sorted_names(const Map& statics,
                                                      const StaticNames& names)
    {
        std::vector<std::string_view> out;
        for (const auto& entry : statics)
        {
            if (names.contains(entry.first))
            {
                out.push_back(entry.first);
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    // A lowering context in which the only array is `name`, bound to
    // `array`: everything a static's invariant may mention.
    LoweringContext invariant_context(std::string_view name,
                                      const z3::expr& array)
    {
        LoweringContext ctx(solver_.context());
        ctx.ghost_fns = &ghost_fns_;
        ctx.array_vars.insert_or_assign(name, array);
        ctx.array_meta = &invariant_metas_;
        return ctx;
    }

    // Adds the invariant of `name` for the array term `array` to the facts.
    void assume_static_invariant(std::string_view name, const z3::expr& array)
    {
        const auto ctx = invariant_context(name, array);
        for (const auto& inv : invariant_statics_.at(name)->invariants)
        {
            auto lowered = lower_clause(inv, ctx, ReadUse::Trust);
            if (std::holds_alternative<Diagnostic>(lowered))
            {
                diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                continue;
            }
            facts_.push_back(std::get<z3::expr>(lowered));
        }
    }

    // Proves the invariant of `name` for the array term `array` under the
    // facts in force, reporting a failure at `span`.
    void prove_static_invariant(std::string_view name, const z3::expr& array,
                                Span span, const std::string& message)
    {
        const auto ctx = invariant_context(name, array);
        for (const auto& inv : invariant_statics_.at(name)->invariants)
        {
            auto lowered = lower_clause(inv, ctx, ReadUse::Check);
            if (std::holds_alternative<Diagnostic>(lowered))
            {
                diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                continue;
            }
            const auto before = diags_.size();
            check_obligation(inv, ctx, std::get<z3::expr>(lowered), span, {},
                             message);
            if (diags_.size() > before)
            {
                diags_.back().notes.push_back(Related{
                    .message = "the invariant of '" + std::string(name) +
                               "' is declared here",
                    .span = inv.span});
            }
        }
    }

    // True while `name` denotes a static that declares an invariant (a local
    // or parameter of the same name hides it).
    bool invariant_applies(std::string_view name) const
    {
        const auto meta = array_meta_.find(name);
        return invariant_statics_.contains(name) &&
               meta != array_meta_.end() && meta->second.global;
    }

    // The names in `names` whose invariant applies, in a fixed order so the
    // diagnostics do not depend on hashing.
    std::vector<std::string_view>
    invariant_names_in(const StaticNames& names) const
    {
        std::vector<std::string_view> out;
        for (const auto& entry : invariant_statics_)
        {
            if (names.contains(entry.first) && invariant_applies(entry.first))
            {
                out.push_back(entry.first);
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    // The statics with an invariant that a call to `call`'s callee touches
    // (or, with `written_only`, may write): every one for a callee that is
    // not a plain function name.
    std::vector<std::string_view>
    invariant_names_of_call(const CallExpr& call, bool written_only) const
    {
        const StaticNames* set = callee_static_set(call, written_only);
        std::vector<std::string_view> out;
        for (const auto& entry : invariant_statics_)
        {
            if ((set == nullptr || set->contains(entry.first)) &&
                invariant_applies(entry.first))
            {
                out.push_back(entry.first);
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }

    // The statics `call`'s callee writes (or touches); null when the callee
    // is not a plain function name and so may do anything.
    const StaticNames* callee_static_set(const CallExpr& call,
                                         bool written_only) const
    {
        const auto* name =
            std::get_if<curlee::parser::NameExpr>(&call.callee->node);
        if (name == nullptr)
        {
            return nullptr;
        }
        return written_only ? &static_effects_.writes_of(name->name)
                            : &static_effects_.touches_of(name->name);
    }

    // What `arg` names when it is a `&mut` argument.
    static const curlee::parser::RefArgExpr* mut_ref_argument(const Expr& arg)
    {
        const auto* ref = std::get_if<curlee::parser::RefArgExpr>(&arg.node);
        return ref != nullptr && ref->is_mut ? ref : nullptr;
    }

    // A callee that receives a static with an invariant by `&mut` can
    // write it without the verifier seeing the invariant kept.
    void reject_mut_invariant_arguments(const CallExpr& call)
    {
        for (const auto& arg : call.args)
        {
            const auto* ref = mut_ref_argument(arg);
            if (ref != nullptr && invariant_applies(ref->name))
            {
                diags_.push_back(error_at(
                    arg.span,
                    "cannot pass '" + std::string(ref->name) +
                        "' by &mut: it declares an invariant and the callee "
                        "could break it; write it through a function that "
                        "names it, or pass it by &"));
            }
        }
    }

    // A static passed by reference is one array under two names in the
    // callee, but the verifier reasons about the two as unrelated. That is
    // sound only if the callee neither touches the static by name (for a
    // `&mut` argument) nor writes it (for a `&` argument), directly, in its
    // contract or through the functions it calls.
    void reject_aliased_static_arguments(const CallExpr& call)
    {
        const auto* touched = callee_static_set(call, false);
        const auto* written = callee_static_set(call, true);
        for (const auto& arg : call.args)
        {
            const auto* ref =
                std::get_if<curlee::parser::RefArgExpr>(&arg.node);
            if (ref == nullptr || !names_static_array(ref->name))
            {
                continue;
            }
            const StaticNames* clash = ref->is_mut ? touched : written;
            if (clash == nullptr || clash->contains(ref->name))
            {
                diags_.push_back(aliasing_diagnostic(arg.span, *ref));
            }
        }
    }

    // True while `name` denotes a static array (a local of the same name
    // hides it).
    bool names_static_array(std::string_view name) const
    {
        const auto meta = array_meta_.find(name);
        return meta != array_meta_.end() && meta->second.global;
    }

    static Diagnostic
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

    // Before a call: every invariant the callee will assume holds now.
    void prove_invariants_before_call(const CallExpr& call)
    {
        reject_aliased_static_arguments(call);
        reject_mut_invariant_arguments(call);
        for (const auto name : invariant_names_of_call(call, false))
        {
            const auto* callee =
                std::get_if<curlee::parser::NameExpr>(&call.callee->node);
            const std::string callee_name =
                callee != nullptr ? std::string(callee->name) : "this call";
            prove_static_invariant(
                name, lower_ctx_.array_vars.at(name), call.callee->span,
                "static invariant of '" + std::string(name) +
                    "' may not hold at this call: '" + callee_name +
                    "' relies on it");
        }
    }

    // After a call: the arrays it may have written satisfy their invariant.
    void assume_invariants_after_call(const CallExpr& call)
    {
        for (const auto name : invariant_names_of_call(call, true))
        {
            assume_static_invariant(name, lower_ctx_.array_vars.at(name));
        }
    }

    // On entry: the invariant of every static the function touches holds.
    void assume_entry_invariants(const Function& f)
    {
        for (const auto name :
             invariant_names_in(static_effects_.touches_of(f.name)))
        {
            assume_static_invariant(name, lower_ctx_.array_vars.at(name));
        }
    }

    // At an exit: the invariant of every static the function may write
    // holds, in the state the function leaves.
    void check_exit_invariants(Span span)
    {
        if (!current_function_.has_value() ||
            current_function_->decl == nullptr)
        {
            return;
        }
        const std::string fn(current_function_->decl->name);
        for (const auto name : invariant_names_in(
                 static_effects_.writes_of(current_function_->decl->name)))
        {
            prove_static_invariant(
                name, lower_ctx_.array_vars.at(name), span,
                "static invariant of '" + std::string(name) +
                    "' may not hold when '" + fn + "' returns");
        }
    }

    // The value a static array is initialised with, as an array term, when
    // its invariant can be checked against it.
    std::optional<z3::expr>
    initial_array_term(const curlee::parser::StaticVarDecl& g)
    {
        const auto& lit = std::get<ArrayLiteralExpr>(g.value.node);
        return lit.is_ingest ? ingested_array_term(g.name)
                             : literal_array_term(lit);
    }

    // An ingested array is opaque except for the range of its values.
    z3::expr ingested_array_term(std::string_view name)
    {
        auto& ctx = solver_.context();
        const z3::sort ints = ctx.int_sort();
        const z3::expr term = ctx.constant(
            (std::string(name) + "@init").c_str(), ctx.array_sort(ints, ints));
        const auto& meta = invariant_metas_.at(name);
        if (meta.ingest_bounds.has_value())
        {
            const z3::expr j = ctx.int_const("init_index");
            const z3::expr in =
                j >= 0 && j < ctx.int_val(std::to_string(meta.len).c_str());
            const z3::expr value = z3::select(term, j);
            facts_.push_back(bind_quantified(
                z3::implies(
                    in, value >= ctx.int_val(meta.ingest_bounds->first) &&
                            value <= ctx.int_val(meta.ingest_bounds->second)),
                {j}));
        }
        return term;
    }

    // `[v; N]` is the constant array of `v`; `[e0, ..., eN]` is `e0..eN`
    // stored one by one.
    std::optional<z3::expr> literal_array_term(const ArrayLiteralExpr& lit)
    {
        if (lit.is_list)
        {
            return list_array_term(lit);
        }
        const auto value = lower_initial_element(*lit.value);
        return value ? std::optional(z3::const_array(
                           solver_.context().int_sort(), *value))
                     : std::nullopt;
    }

    std::optional<z3::expr> list_array_term(const ArrayLiteralExpr& lit)
    {
        auto& ctx = solver_.context();
        z3::expr term = z3::const_array(ctx.int_sort(), ctx.int_val(0));
        for (std::size_t k = 0; k < lit.list_elements.size(); ++k)
        {
            const auto value = lower_initial_element(lit.list_elements[k]);
            if (!value.has_value())
            {
                return std::nullopt;
            }
            term = z3::store(term, ctx.int_val(static_cast<int>(k)), *value);
        }
        return term;
    }

    std::optional<z3::expr> lower_initial_element(const Expr& e)
    {
        auto lowered = lower_expr(e);
        if (std::holds_alternative<ExprValue>(lowered) &&
            std::get<ExprValue>(lowered).kind == TypeKind::Int)
        {
            return std::get<ExprValue>(lowered).expr;
        }
        return std::nullopt;
    }

    // The initial contents of every static with an invariant satisfy it. An
    // `extern static` is filled in by the host before Curlee runs, so its
    // invariant is a trusted annotation and is not checked here.
    void check_static_invariant_initializers()
    {
        for (const auto& [name, decl] : invariant_statics_)
        {
            if (!decl->is_extern)
            {
                check_initial_value(name, *decl);
            }
        }
        facts_.clear();
    }

    void check_initial_value(std::string_view name,
                             const curlee::parser::StaticVarDecl& decl)
    {
        facts_.clear();
        const auto initial = initial_array_term(decl);
        if (!initial.has_value())
        {
            diags_.push_back(
                error_at(decl.span, "cannot check the invariant of '" +
                                        std::string(name) +
                                        "' against this initializer"));
            return;
        }
        prove_static_invariant(name, *initial, decl.invariants.front().span,
                               "static invariant of '" + std::string(name) +
                                   "' does not hold for its initial value");
    }

    // Makes the arrays a callee's contract may read visible in `ctx`, as
    // they are in the caller right now: the statics it can see, and each
    // `&`/`&mut` parameter bound to the array the call passes for it. A
    // static that a caller's local shadows is left out, and so is an array
    // of structs (a contract cannot read its elements).
    void bind_contract_arrays(
        const CallExpr& call, const FunctionSig& sig, LoweringContext& ctx,
        std::unordered_map<std::string_view, ArrayMeta>& metas)
    {
        const auto bind = [&](std::string_view as, std::string_view in_caller)
        {
            const auto meta = array_meta_.find(in_caller);
            const auto term = lower_ctx_.array_vars.find(in_caller);
            if (meta == array_meta_.end() ||
                term == lower_ctx_.array_vars.end() ||
                meta->second.elem_kind == TypeKind::Struct)
            {
                return;
            }
            ctx.array_vars.insert_or_assign(as, term->second);
            metas.insert_or_assign(as, meta->second);
        };
        for (const auto name :
             static_effects_.contract_statics_of(sig.decl->name))
        {
            const auto meta = array_meta_.find(name);
            if (meta != array_meta_.end() && meta->second.global)
            {
                bind(name, name);
            }
        }
        const std::size_t n =
            std::min(call.args.size(), sig.param_array_info.size());
        for (std::size_t i = 0; i < n; ++i)
        {
            const auto* ref =
                std::get_if<curlee::parser::RefArgExpr>(&call.args[i].node);
            if (sig.param_array_info[i].has_value() && ref != nullptr)
            {
                bind(sig.decl->params[i].name, ref->name);
            }
        }
        ctx.array_meta = &metas;
    }

    // Ref-array aliasing soundness (this ticket): across a call, the caller
    // forgets what it knew about the elements of every array passed as
    // `&mut` — rebinding it to a fresh, unconstrained array-sort term via
    // declare_array_var (same shape, no ingest/const facts), exactly as
    // if it had just been freshly declared. A `&`-passed (read-only)
    // array's facts are left alone: the callee cannot have modified it,
    // so there is nothing to forget. This is required regardless of
    // whether the call gets full requires/ensures inheritance below,
    // since it is a soundness property of the CALLER's own remaining
    // facts, not a contract-inheritance nicety.
    void forget_mut_ref_array_facts(const CallExpr& call,
                                    const FunctionSig& sig)
    {
        const std::size_t n =
            std::min(call.args.size(), sig.param_array_info.size());
        for (std::size_t i = 0; i < n; ++i)
        {
            const auto& info = sig.param_array_info[i];
            if (!info.has_value() || !info->is_mut)
            {
                continue;
            }
            const auto* ref_arg =
                std::get_if<curlee::parser::RefArgExpr>(&call.args[i].node);
            if (ref_arg == nullptr)
            {
                continue;
            }
            const auto meta_it = array_meta_.find(ref_arg->name);
            if (meta_it == array_meta_.end())
            {
                continue;
            }
            if (meta_it->second.elem_kind == TypeKind::Struct)
            {
                havoc_struct_array(ref_arg->name);
                continue;
            }
            declare_array_var(ref_arg->name, meta_it->second.elem_kind,
                              meta_it->second.len, std::nullopt, std::nullopt,
                              meta_it->second.global);
        }
    }

    void check_call(const CallExpr& call, std::optional<z3::expr>* out_result = nullptr)
    {
        // Whichever path below is taken, the arrays passed by `&mut` and the
        // statics the callee may write are unknown once the call returns.
        // The path that inherits the callee's `ensures` applies this earlier,
        // so they describe the state after the call.
        const FunctionSig* callee_sig = nullptr;
        bool effects_applied = false;
        const auto apply_call_effects = [&]
        {
            if (effects_applied)
            {
                return;
            }
            effects_applied = true;
            if (callee_sig != nullptr)
            {
                forget_mut_ref_array_facts(call, *callee_sig);
            }
            havoc_written_statics(call);
            assume_invariants_after_call(call);
        };
        const ScopeExit forget_written_state{apply_call_effects};

        // The callee starts by assuming the invariants of what it touches.
        prove_invariants_before_call(call);

        const auto* callee_name = std::get_if<NameExpr>(&call.callee->node);
        if (callee_name == nullptr)
        {
            walk_call_args_for_obligations(call);
            return;
        }

        auto sig_it = functions_.find(callee_name->name);
        if (sig_it == functions_.end())
        {
            walk_call_args_for_obligations(call);
            return;
        }
        const FunctionSig& sig = sig_it->second;
        if (sig.decl == nullptr)
        {
            walk_call_args_for_obligations(call);
            return;
        }

        callee_sig = &sig;

        // FU-2: record that the enclosing initializer/RHS touches an unmodelled
        // float-signature call, whatever early-exit path this call takes (a
        // float-signature callee may exit via the non-Int/Bool-parameter branch
        // before the dedicated float-signature branch below).
        if (sig.float_signature)
        {
            float_signature_call_seen_ = true;
        }

        // An opaque read value (MMIO or port I/O) must never flow into a contract silently.
        // Check argument provenance before the MVP gate so that a call like consume(reg.read())
        // with a requires-guarded unsigned parameter is a hard error, not a silent skip.
        bool arg_is_opaque = false;
        bool arg_is_port_opaque = false;
        bool arg_is_global = false;
        for (const auto& arg : call.args)
        {
            if (expr_is_opaque_read(arg))
            {
                arg_is_opaque = true;
            }
            if (expr_is_port_opaque_read(arg))
            {
                arg_is_port_opaque = true;
            }
            if (expr_is_global_read(arg))
            {
                arg_is_global = true;
            }
        }

        // MVP: only reason about calls whose parameters are all modelled
        // kinds (see call_modelled_param_kind).
        for (const auto k : sig.params)
        {
            if (!call_modelled_param_kind(k))
            {
                // The callee has non-scalar parameters (e.g. unsigned element kinds). If an
                // argument derives from an opaque read, any contract on that parameter
                // cannot be proven - fail loudly instead of silently skipping.
                if (arg_is_opaque)
                {
                    // arg_is_opaque is only set when an argument was scanned, so args is
                    // guaranteed non-empty here (the ternary fallback was dead code).
                    reject_opaque_read_contract(
                        call.args[0].span,
                        opaque_contract_message("call contract", arg_is_port_opaque, arg_is_global,
                                                /*noun=*/"argument"),
                        arg_is_port_opaque, arg_is_global);
                }
                // Blocker 2: the callee's parameters are not Int/Bool, but an
                // obligation inside an argument must still be discharged.
                walk_call_args_for_obligations(call);
                // F3: a float-bearing callee's own `requires` clauses are still
                // proved here (assuming them would be the silent-contract-drop
                // failure mode).
                if (sig.float_signature)
                {
                    check_float_call_requires(call, sig);
                }
                return;
            }
        }

        if (call.args.size() != sig.params.size())
        {
            walk_call_args_for_obligations(call);
            return;
        }

        // A float-bearing callee has no obligation left to transfer at the call
        // site: its own clauses were hard-errored in collect_signatures, so
        // re-lowering them here would only duplicate that error. The skip is
        // placed AFTER the arguments have been walked for obligations, so an
        // obligation inside an argument is never silently dropped (blocker 2).
        //
        // The callee's BODY obligations are still checked when its own function
        // is visited.
        if (sig.float_signature)
        {
            walk_call_args_for_obligations(call);
            check_float_call_requires(call, sig);
            return;
        }

        // Lower the arguments so parameter symbols can be bound for the
        // call-site requires/ensures obligations. A struct argument's
        // fields are traced into `struct_args` (see lower_call_arg).
        std::vector<z3::expr> arg_exprs;
        std::vector<std::optional<StructFieldMap>> struct_args(
            call.args.size());
        arg_exprs.reserve(call.args.size());
        for (std::size_t i = 0; i < call.args.size(); ++i)
        {
            if (!lower_call_arg(call.args[i], sig.params[i],
                                sig.decl->params[i], arg_exprs, struct_args[i]))
            {
                return;
            }
        }

        const std::string callee_name_str(callee_name->name);

        std::vector<z3::expr> call_facts;
        LoweringContext call_ctx(solver_.context());
        call_ctx.ghost_fns = &ghost_fns_;

        for (std::size_t i = 0; i < sig.decl->params.size(); ++i)
        {
            const auto& param = sig.decl->params[i];
            const auto param_name = std::string(param.name);
            const auto sym_name = callee_name_str + "::" + param_name;

            if (sig.params[i] == TypeKind::Int)
            {
                auto sym = solver_.context().int_const(sym_name.c_str());
                call_ctx.int_vars.emplace(param.name, sym);
                call_facts.push_back(sym == arg_exprs[i]);
            }
            if (sig.params[i] == TypeKind::Bool)
            {
                auto sym = solver_.context().bool_const(sym_name.c_str());
                call_ctx.bool_vars.emplace(param.name, sym);
                call_facts.push_back(sym == arg_exprs[i]);
            }
            if (struct_args[i].has_value())
            {
                call_ctx.struct_field_vars.emplace(param.name, *struct_args[i]);
            }
        }

        // The callee's `requires` may read the statics and the array
        // arguments as they are before the call.
        std::unordered_map<std::string_view, ArrayMeta> call_arrays;
        bind_contract_arrays(call, sig, call_ctx, call_arrays);

        // The callee's contract-block snapshots must be visible to the
        // call-site `requires` lowering (the resolver permits `requires` to
        // reference snapshot names), so re-lower them into call_ctx before the
        // requires obligations are checked.
        lower_callee_snapshots(sig, call_ctx);

        for (const auto& req : sig.decl->requires_clauses)
        {
            // A requires clause mentioning an opaque read value can never be proven;
            // reject unconditionally before lowering.
            if (pred_mentions_opaque_read(req))
            {
                const bool is_port = pred_mentions_port_opaque_read(req);
                const bool is_global = pred_mentions_global(req);
                reject_opaque_read_contract(
                    req.span, opaque_contract_message("requires", is_port, is_global), is_port,
                    is_global);
                continue;
            }
            auto lowered = lower_clause(req, call_ctx, ReadUse::Trust);
            if (std::holds_alternative<Diagnostic>(lowered))
            {
                diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                continue;
            }

            check_obligation(req, call_ctx, std::get<z3::expr>(lowered), req.span, call_facts,
                             "requires clause not satisfied");
        }

        // Post-state inheritance: once the call's requires are satisfied, the
        // callee's `ensures` clauses become facts in the caller's scope. The
        // callee's `result` symbol is bound to the fresh call-result symbol.
        // This is what makes contracts compose at call sites (issue #260, M1
        // part C).
        //
        // IMPORTANT: the ensures facts must reference the CALLER's argument
        // expressions directly (not the fresh callee-param symbols from
        // call_ctx), otherwise the pushed facts would mention unconstrained
        // symbols and the caller could not discharge its own obligations. So a
        // separate post_ctx maps each callee param name to the corresponding
        // caller argument expression, plus the caller's visible snapshots.
        //
        // An opaque MMIO read value can never satisfy an ensures clause; reject
        // before lowering (mirrors the requires path above).
        //
        // A struct- or enum-returning callee's `ensures` is proved against
        // its OWN body (check_struct_return), but not inherited here: doing
        // so would need the caller to see the SAME struct-field/whole-value
        // model check_struct_return builds from the callee's return
        // expression, which the caller does not have (it only has the
        // callee's NAME and arguments, not its return statement's shape).
        // Skipping inheritance is sound — the caller simply gets no fact
        // about the call's result — never silently wrong.
        if (!sig.decl->ensures.empty() && sig.result != TypeKind::Struct &&
            sig.result != TypeKind::Enum)
        {
            // The callee's `ensures` describes the state after the call: the
            // arrays it may have written are unknown, `old(...)` is what
            // they held before.
            apply_call_effects();
            std::unordered_map<std::string_view, ArrayMeta> post_arrays;
            LoweringContext post_ctx(solver_.context());
            post_ctx.ghost_fns = &ghost_fns_;
            bind_contract_arrays(call, sig, post_ctx, post_arrays);
            post_ctx.old_array_vars = call_ctx.array_vars;
            for (std::size_t i = 0; i < sig.decl->params.size() && i < arg_exprs.size(); ++i)
            {
                const auto& param = sig.decl->params[i];
                if (sig.params[i] == TypeKind::Int)
                {
                    post_ctx.int_vars.emplace(param.name, arg_exprs[i]);
                }
                else if (sig.params[i] == TypeKind::Bool)
                {
                    post_ctx.bool_vars.emplace(param.name, arg_exprs[i]);
                }
                else if (struct_args[i].has_value())
                {
                    post_ctx.struct_field_vars.emplace(param.name,
                                                       *struct_args[i]);
                }
            }
            // Ghost snapshots visible in the caller scope must also resolve in
            // the post context so ensures can reference them.
            post_ctx.int_vars.insert(lower_ctx_.int_vars.begin(), lower_ctx_.int_vars.end());
            post_ctx.bool_vars.insert(lower_ctx_.bool_vars.begin(), lower_ctx_.bool_vars.end());

            // The callee's contract-block snapshots are re-lowered into the
            // post context so inherited ensures referencing them resolve to the
            // callee's pre-state (bound from the caller's argument), never a
            // caller binding with the same name (see lower_callee_snapshots).
            lower_callee_snapshots(sig, post_ctx);
            post_ctx.old_int_vars = post_ctx.int_vars;
            post_ctx.old_bool_vars = post_ctx.bool_vars;

            // Bind the callee's `result` symbol to a fresh call-result constant.
            // The name is fresh per call so multiple calls in one scope do not
            // alias each other's results.
            const std::string call_result_name =
                callee_name_str + "::result_" + std::to_string(call_result_counter_++);
            if (sig.result == TypeKind::Int)
            {
                auto result = solver_.context().int_const(call_result_name.c_str());
                post_ctx.result_int = result;
                if (out_result != nullptr)
                {
                    *out_result = result;
                }
            }
            else if (sig.result == TypeKind::Bool)
            {
                auto result = solver_.context().bool_const(call_result_name.c_str());
                post_ctx.result_bool = result;
                if (out_result != nullptr)
                {
                    *out_result = result;
                }
            }

            for (const auto& ens : sig.decl->ensures)
            {
                if (pred_mentions_opaque_read(ens))
                {
                    const bool is_port = pred_mentions_port_opaque_read(ens);
                    const bool is_global = pred_mentions_global(ens);
                    reject_opaque_read_contract(
                        ens.span, opaque_contract_message("ensures", is_port, is_global), is_port,
                        is_global);
                    continue;
                }
                auto lowered_ens = lower_clause(ens, post_ctx, ReadUse::Trust);
                if (std::holds_alternative<Diagnostic>(lowered_ens))
                {
                    diags_.push_back(std::get<Diagnostic>(std::move(lowered_ens)));
                    continue;
                }
                // Push the ensures clause as a fact in the caller's scope so later
                // obligations (refinements, requires of subsequent calls, ensures
                // of the enclosing function) can use it.
                facts_.push_back(std::get<z3::expr>(lowered_ens));
            }
        }
    }

    static bool is_python_ffi_call(const CallExpr& call)
    {
        if (call.callee == nullptr)
        {
            return false;
        }

        const auto* member = std::get_if<MemberExpr>(&call.callee->node);
        if (member == nullptr || member->base == nullptr)
        {
            return false;
        }

        const auto* base_name = std::get_if<NameExpr>(&member->base->node);
        if (base_name == nullptr)
        {
            return false;
        }

        return base_name->name == "python_ffi" && member->member == "call";
    }

    // Check a call-heavy expression for requires/ensures obligations. When the
    // expression is (or wraps) a plain function call, the outermost call's
    // fresh result symbol is written to `out_result` (when non-null) so the
    // caller can bind a let to it and inherit the callee's ensures facts.
    void check_expr_for_calls(const Expr& e, std::optional<z3::expr>* out_result = nullptr)
    {
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, CallExpr>)
                {
                    std::optional<z3::expr> call_result;
                    if (!is_python_ffi_call(node))
                    {
                        check_call(node, &call_result);
                    }
                    for (const auto& arg : node.args)
                    {
                        check_expr_for_calls(arg, nullptr);
                    }
                    // The outermost call's result wins; nested call results are
                    // discarded (they cannot be bound to this expression).
                    if (out_result != nullptr && call_result.has_value())
                    {
                        *out_result = call_result;
                    }
                }
                else if constexpr (std::is_same_v<Node, MemberExpr>)
                {
                    if (node.base)
                    {
                        check_expr_for_calls(*node.base, nullptr);
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                {
                    check_expr_for_calls(*node.rhs, nullptr);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
                {
                    check_expr_for_calls(*node.lhs, nullptr);
                    check_expr_for_calls(*node.rhs, nullptr);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                {
                    check_expr_for_calls(*node.inner, out_result);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysReadExpr>)
                {
                    if (node.base)
                    {
                        check_expr_for_calls(*node.base, nullptr);
                    }
                }
                else if constexpr (std::is_same_v<Node, IndexExpr>)
                {
                    // The base is a plain array binding (no calls); the index
                    // may contain calls.
                    if (node.index)
                    {
                        check_expr_for_calls(*node.index, nullptr);
                    }
                }
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                {
                    if (node.value)
                    {
                        check_expr_for_calls(*node.value, nullptr);
                    }
                    for (const auto& el : node.list_elements)
                    {
                        check_expr_for_calls(el, nullptr);
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::PhysWriteExpr>)
                {
                    if (node.base)
                    {
                        check_expr_for_calls(*node.base, nullptr);
                    }
                    if (node.value)
                    {
                        check_expr_for_calls(*node.value, nullptr);
                    }
                }
                else if constexpr (std::is_same_v<Node, PortIOExpr>)
                {
                    // Port I/O is not a function call; scan the port expression
                    // (issue #276: it is a general Int expression) and the out*
                    // value for calls.
                    if (node.port)
                    {
                        check_expr_for_calls(*node.port, nullptr);
                    }
                    if (node.value)
                    {
                        check_expr_for_calls(*node.value, nullptr);
                    }
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>)
                {
                    // A runtime phys read is not a function call; scan the
                    // address expression (issue #279: it is a general Int/U64
                    // expression) for calls.
                    if (node.addr)
                    {
                        check_expr_for_calls(*node.addr, nullptr);
                    }
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>)
                {
                    // A runtime phys write is not a function call; scan the
                    // address and value expressions (issue #285) for calls.
                    if (node.addr)
                    {
                        check_expr_for_calls(*node.addr, nullptr);
                    }
                    if (node.value)
                    {
                        check_expr_for_calls(*node.value, nullptr);
                    }
                }
                else if constexpr (std::is_same_v<Node, AddrOfExpr>)
                {
                    // `addr_of(arr)` is not a function call; the target is a
                    // plain array binding name (no calls inside) — the type
                    // checker enforces this, so there is nothing to scan.
                    (void)node;
                }
                else
                {
                    (void)node;
                }
            },
            e.node);
    }

    void check_return(const ReturnStmt& s, Span span, TypeKind expected_return)
    {
        if (!current_function_.has_value())
        {
            return;
        }

        // Every function exit path drains any float obligations lowering
        // buffered but that no clause or float return consumed, so a division's
        // §4.3 step-3 floor (or an Int -> float §5.2 exactness limit) can never
        // escape undischarged just because the function returns Int, returns
        // nothing, or carries no `ensures` clause (issue #305 phase F3 review).
        if (!s.value.has_value())
        {
            drain_pending_float_obligations(span);
            check_unit_exit(current_function_->decl);
            return;
        }

        const auto* func = current_function_->decl;
        if (func == nullptr || func->ensures.empty())
        {
            // A return expression still carries local safety obligations even
            // when there is no postcondition to discharge.  In particular,
            // IndexExpr lowering is what proves 0 <= index < array length.
            // Returning early here used to let a bare `return q[i];` bypass
            // that proof entirely (issue #313).
            walk_expr_for_obligations(*s.value);
            drain_pending_float_obligations(span);
            return;
        }

        // A struct-typed return is intercepted before the generic Int/Bool/
        // float paths below: `lower_expr` has no StructLiteralExpr/MemberExpr
        // case (a struct is not a single scalar Z3 term), so falling through
        // to it would hard-error on every struct-returning function that
        // has an `ensures` clause.
        if (expected_return == TypeKind::Struct)
        {
            check_struct_return(s, span, func);
            return;
        }

        auto lowered = lower_expr(*s.value);
        if (std::holds_alternative<Diagnostic>(lowered))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return;
        }

        auto value = std::get<ExprValue>(lowered);
        // An opaque MMIO read lowers to an Int-typed Z3 term; accept it for unsigned element
        // kind returns (U8/U16/U32/U64) so the ensures check can run below.
        const bool opaque_unsigned_return = is_phys_element_kind(expected_return) &&
                                            value.kind == TypeKind::Int &&
                                            expr_is_opaque_read(*s.value);
        if (value.kind != expected_return && !opaque_unsigned_return)
        {
            drain_pending_float_obligations(span);
            return;
        }

        // A function returning an opaque read value (MMIO or port I/O) has an
        // unprovable `result`: any ensures clause mentioning it must be rejected
        // with the opaque note, never silently satisfied.
        const bool result_is_opaque = expr_is_opaque_read(*s.value);
        if (result_is_opaque)
        {
            const bool result_is_port = expr_is_port_opaque_read(*s.value);
            const bool result_is_global = expr_is_global_read(*s.value);
            for (const auto& ens : func->ensures)
            {
                if (pred_mentions_result(ens))
                {
                    reject_opaque_read_contract(
                        ens.span,
                        opaque_contract_message("ensures", result_is_port, result_is_global,
                                                /*noun=*/"result"),
                        result_is_port, result_is_global);
                }
            }
            drain_pending_float_obligations(span);
            return;
        }

        // A floating-point result (issue #305 F3): the `ensures` clauses are
        // discharged against the returned value's `(r, e)` carrier, with the
        // §4.3 step-4 magnitude obligation raised for the returned term itself
        // (returning a float IS a use, regardless of what the clauses say).
        if (curlee::types::is_float_kind(expected_return))
        {
            if (!value.fterm.has_value())
            {
                diags_.push_back(error_at(
                    s.value->span,
                    "verification cannot model this floating-point return value, so the "
                    "'ensures' clauses cannot be discharged"));
                drain_pending_float_obligations(span);
                return;
            }
            std::vector<FloatObligation> returned_floor_obligations;
            returned_floor_obligations.swap(pending_float_obligations_);
            check_float_magnitudes(s.value->span, {*value.fterm}, returned_floor_obligations);
            LoweringContext ensure_ctx = lower_ctx_;
            ensure_ctx.result_float = value.fterm;
            for (const auto& ens : func->ensures)
            {
                check_float_clause(ens, ensure_ctx, {}, "ensures clause not satisfied");
            }
            return;
        }

        const std::string result_symbol = "result";
        std::vector<z3::expr> ensure_facts;
        LoweringContext ensure_ctx = lower_ctx_;

        if (expected_return == TypeKind::Int)
        {
            auto result = solver_.context().int_const(result_symbol.c_str());
            ensure_ctx.result_int = result;
            ensure_facts.push_back(result == value.expr);
        }
        if (expected_return == TypeKind::Bool)
        {
            auto result = solver_.context().bool_const(result_symbol.c_str());
            ensure_ctx.result_bool = result;
            ensure_facts.push_back(result == value.expr);
        }

        check_ensures_clauses(func->ensures, ensure_ctx, ensure_facts);
        drain_pending_float_obligations(span);
    }

    // A function that returns Unit has no `result`, but its `ensures`
    // clauses still describe the state it leaves behind (the statics it
    // wrote), so they are proved at every `return;` and where the body
    // ends.
    void check_unit_exit(const Function* func)
    {
        if (func == nullptr || func->ensures.empty() ||
            !current_function_.has_value() ||
            current_function_->result != TypeKind::Unit)
        {
            return;
        }
        check_ensures_clauses(func->ensures, lower_ctx_, {});
    }

    // Lowers and discharges each of `ensures` against `ensure_ctx`
    // (result_int/result_bool/result_struct_fields, whichever the return
    // type set up), pushing its own diagnostic rather than the caller's
    // if a clause fails to lower. Shared by the scalar Int/Bool return
    // path above and check_struct_return below, so the two cannot drift
    // apart.
    void check_ensures_clauses(const std::vector<curlee::parser::Pred>& ensures,
                               const LoweringContext& ensure_ctx,
                               const std::vector<z3::expr>& ensure_facts)
    {
        for (const auto& ens : ensures)
        {
            auto lowered_pred =
                lower_clause(ens, ensure_ctx, ReadUse::Check,
                             /*int_valued=*/false, ensure_facts);
            if (std::holds_alternative<Diagnostic>(lowered_pred))
            {
                diags_.push_back(std::get<Diagnostic>(std::move(lowered_pred)));
                continue;
            }
            check_obligation(ens, ensure_ctx, std::get<z3::expr>(lowered_pred),
                             ens.span, ensure_facts,
                             "ensures clause not satisfied");
        }
    }

    // Overload for callers that do not have the statement span at hand (the
    // internal test target): the span only anchors the drained float-obligation
    // diagnostics.
    void check_return(const ReturnStmt& s, TypeKind expected_return)
    {
        check_return(s, curlee::source::Span{}, expected_return);
    }

    // A struct-typed `return`: discharges the return expression's own local
    // obligations (bounds, calls), then checks `func`'s `ensures` clauses
    // against whatever fields of the returned value struct_value_fields can
    // see through — a struct literal's own field expressions, or a plain
    // name already tracked in struct_field_vars. Anything else leaves
    // `result`'s fields empty, so `result.x` fails closed via PredMember's
    // own diagnostic rather than silently proving something.
    void check_struct_return(const ReturnStmt& s, Span span,
                             const Function* func)
    {
        walk_expr_for_obligations(*s.value);

        LoweringContext ensure_ctx = lower_ctx_;
        const std::string_view struct_name = func->return_type->name;
        auto fields = struct_value_fields(*s.value, struct_name);
        if (fields.has_value())
        {
            ensure_ctx.result_struct_fields = std::move(*fields);
        }

        check_ensures_clauses(func->ensures, ensure_ctx, {});
        drain_pending_float_obligations(span);
    }

    // Sees through a struct-typed expression's shape to its scalar fields,
    // when the shape is one this MVP can model directly: a struct literal
    // (each field's own initializer is lowered fresh), or a plain name
    // already bound in struct_field_vars (a parameter, or a `let` from one
    // of these two shapes — see check_stmt_node(LetStmt)). Anything else (a
    // call's return value, a struct read out of an array, ...) is
    // std::nullopt, and the caller leaves `result`'s fields empty rather
    // than guessing at them.
    std::optional<std::unordered_map<std::string_view, StructFieldValue>>
    struct_value_fields(const Expr& e, std::string_view struct_name)
    {
        if (const auto* lit = std::get_if<StructLiteralExpr>(&e.node))
        {
            return lower_struct_literal_fields(*lit, struct_name);
        }
        if (const auto* name = std::get_if<NameExpr>(&e.node))
        {
            if (auto it = lower_ctx_.struct_field_vars.find(name->name);
                it != lower_ctx_.struct_field_vars.end())
            {
                return it->second;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] static const curlee::parser::StructDeclField*
    find_struct_decl_field(const StructDecl& decl, std::string_view field_name)
    {
        for (const auto& f : decl.fields)
        {
            if (f.name == field_name)
            {
                return &f;
            }
        }
        return nullptr;
    }

    // Lowers one field of a struct LITERAL to its own fresh value (each
    // field's initializer is an arbitrary expression, unlike a
    // parameter's unconstrained symbol) — the mechanism `return P{ x: a +
    // 1, ... };` needs for `ensures result.x == a + 1;` to be provable at
    // all. nullopt when the field should be skipped: no declared field
    // of that name, a field type this MVP does not track (see
    // scalar_struct_field_kind), or an initializer that does not lower
    // to a plain Int/Bool value.
    std::optional<StructFieldValue> lower_struct_literal_field(
        const StructDecl& decl,
        const curlee::parser::StructLiteralExprField& field)
    {
        const auto* decl_field = find_struct_decl_field(decl, field.name);
        const auto kind = decl_field
                              ? scalar_struct_field_kind(decl_field->type)
                              : std::nullopt;
        if (field.value == nullptr || !kind.has_value())
        {
            return std::nullopt;
        }
        auto lowered = lower_expr(*field.value);
        if (!std::holds_alternative<ExprValue>(lowered))
        {
            return std::nullopt;
        }
        return StructFieldValue{std::get<ExprValue>(lowered).expr, *kind};
    }

    std::optional<std::unordered_map<std::string_view, StructFieldValue>>
    lower_struct_literal_fields(const StructLiteralExpr& lit,
                                std::string_view struct_name)
    {
        const auto decl_it = struct_decls_.find(struct_name);
        if (decl_it == struct_decls_.end())
        {
            return std::nullopt;
        }
        std::unordered_map<std::string_view, StructFieldValue> fields;
        for (const auto& field : lit.fields)
        {
            auto value = lower_struct_literal_field(*decl_it->second, field);
            if (value.has_value())
            {
                fields.emplace(field.name, std::move(*value));
            }
        }
        return fields;
    }

    void check_stmt(const Stmt& s, TypeKind expected_return)
    {
        std::visit([&](const auto& node) { check_stmt_node(node, s.span, expected_return); },
                   s.node);
    }

    // Walks a straight-line sequence of statements, stopping as soon as
    // control diverges (an unconditional break/continue): a statement
    // written after one in the SAME block never runs, so it must not be
    // checked as if it does (see control_diverged_'s doc comment).
    // Returns true if control diverged partway through, so a caller
    // that is itself walking a block also stops instead of continuing
    // past a diverging nested statement (e.g. an if/block/unsafe wrapping
    // the break/continue).
    [[nodiscard]] bool check_stmts(
        const std::vector<curlee::parser::Stmt>& stmts,
        TypeKind expected_return)
    {
        for (const auto& stmt : stmts)
        {
            check_stmt(stmt, expected_return);
            if (control_diverged_)
            {
                return true;
            }
        }
        return false;
    }

    // Lower a ghost snapshot `ghost let x = e;` into a fresh solver constant
    // bound to the name `x`, declared in `ctx` with an equality fact appended
    // to `facts`. Used for both body statements and contract-block snapshot
    // clauses. Returns the lowered snapshot expression, or std::nullopt if the
    // snapshot is non-scalar (cannot be modeled in the solver fragment).
    std::optional<z3::expr> lower_ghost_let(const GhostLetStmt& s, LoweringContext& ctx)
    {
        auto lowered = lower_expr(s.value);
        if (std::holds_alternative<Diagnostic>(lowered))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return std::nullopt;
        }
        auto value = std::get<ExprValue>(std::move(lowered));

        // A floating-point snapshot is still a hard error (issue #305 F1's set,
        // unchanged by F3): a snapshot freezes a PRE-state value, and a float
        // freeze would need its own `(r, e)` pair with the error term frozen
        // too. Rejecting is honest; silently dropping the snapshot would lose
        // the pre-state contract it exists for.
        if (value.fterm.has_value())
        {
            diags_.push_back(error_at(s.value.span,
                                      "ghost snapshots of floating-point values are not "
                                      "supported in verification"));
            return std::nullopt;
        }

        // Fresh symbol per snapshot SITE, keyed by the source span so the same
        // `ghost let` re-lowered in a different context (e.g. the fuel bound's
        // restricted ctx) yields the SAME solver symbol: two `ghost let x = ...`
        // in different scopes must not share a constant, while the fuel bound
        // and the body's facts must agree on the snapshot's identity. Span
        // start is unique per binding site and stable across re-lowerings.
        const std::string snap_key =
            "ghost_" + std::string(s.name) + "@" + std::to_string(s.value.span.start);
        if (value.kind == TypeKind::Int)
        {
            auto snap = solver_.context().int_const(snap_key.c_str());
            ctx.int_vars.insert_or_assign(s.name, snap);
            facts_.push_back(snap == value.expr);
            return snap;
        }
        if (value.kind == TypeKind::Bool)
        {
            auto snap = solver_.context().bool_const(snap_key.c_str());
            ctx.bool_vars.insert_or_assign(s.name, snap);
            facts_.push_back(snap == value.expr);
            return snap;
        }
        // Non-scalar snapshots (structs/enums/Phys) cannot be modeled in the
        // solver fragment; they are allowed as long as no contract references
        // them. Do not declare a solver variable.
        return std::nullopt;
    }

    void check_stmt_node(const GhostLetStmt& s, Span, TypeKind)
    {
        // Ghost code is verification-only: this statement never appears in
        // emitted bodies (the emitter/codegen reject it as an internal error),
        // so no runtime semantics are needed here.
        (void)lower_ghost_let(s, lower_ctx_);
        check_expr_for_calls(s.value);
    }

    // Lower a fixed-size array `let` into an array-sort solver binding
    // (issue #278). The initializer `[v; N]` is modeled by per-slot facts
    // `select(a, k) == v` when the repeat value is a compile-time literal and
    // N is small (quantifier-free and exact for constant-index accesses);
    // otherwise the initial content stays opaque (the ring-buffer patterns
    // write slots before reading them, so bounds + read-over-write coherence
    // via select/store is all the solver needs).
    void check_array_let(const LetStmt& s)
    {
        const auto elem = curlee::types::core_type_from_name(s.type.name);
        const bool is_struct_array =
            !elem.has_value() && struct_decls_.contains(s.type.name);
        if (!is_struct_array &&
            (!elem.has_value() || !is_array_element_kind(elem->kind)))
        {
            // Defense in depth: the type checker rejects unsupported element
            // types first; just scan the initializer for call obligations.
            check_expr_for_calls(s.value);
            return;
        }
        const auto len = parse_array_length_lexeme(*s.type.array_len);
        if (!len.has_value() || *len == 0)
        {
            diags_.push_back(error_at(s.type.span, "array length must be a positive integer "
                                                   "literal"));
            check_expr_for_calls(s.value);
            return;
        }

        if (is_struct_array)
        {
            // No per-slot initialization facts (a scalar Int array gets
            // them below): a struct array's initial contents are unknown
            // until written. A table fully overwritten by a `for` loop
            // before it is ever read needs nothing more — its values come
            // from the writes' `store`s, not from the repeat literal.
            declare_struct_array_var(s.name, s.type.name, *len);
            check_expr_for_calls(s.value);
            return;
        }

        declare_array_var(s.name, elem->kind, *len);
        check_expr_for_calls(s.value);

        const auto* arr = std::get_if<ArrayLiteralExpr>(&s.value.node);
        if (arr == nullptr || *len > 64)
        {
            return;
        }
        auto arr_term = lookup_array(s.name);
        if (!arr_term.has_value())
        {
            return;
        }
        if (arr->is_list)
        {
            add_array_let_list_facts(*arr_term, *arr, *len);
        }
        else if (arr->value != nullptr)
        {
            add_array_let_repeat_facts(*arr_term, *arr->value, *len);
        }
    }

    // Per-slot initialization facts for a `[v; N]` repeat literal, when
    // `v` is a literal Int: `select(a, k) == v` for every slot (exact and
    // quantifier-free, since N is small — bounded by the `*len > 64`
    // check above).
    void add_array_let_repeat_facts(const z3::expr& arr_term,
                                    const Expr& value_expr, std::uint64_t len)
    {
        auto lowered_value = lower_expr(value_expr);
        if (!std::holds_alternative<ExprValue>(lowered_value))
        {
            return;
        }
        auto value = std::get<ExprValue>(std::move(lowered_value));
        if (!value.is_literal || value.kind != TypeKind::Int)
        {
            return;
        }
        auto& ctx = solver_.context();
        for (std::uint64_t k = 0; k < len; ++k)
        {
            const z3::expr idx = ctx.int_val(std::to_string(k).c_str());
            facts_.push_back(z3::select(arr_term, idx) == value.expr);
        }
    }

    // List-literal counterpart of add_array_let_repeat_facts: one fact per
    // element that lowers to a literal Int (a `let` element may be any
    // expression, so a non-literal one simply gets no fact — this is a
    // best-effort per-slot proof, not an all-or-nothing one).
    void add_array_let_list_facts(const z3::expr& arr_term,
                                  const ArrayLiteralExpr& arr,
                                  std::uint64_t len)
    {
        auto& ctx = solver_.context();
        for (std::uint64_t k = 0; k < len && k < arr.list_elements.size(); ++k)
        {
            auto lowered = lower_expr(arr.list_elements[k]);
            if (!std::holds_alternative<ExprValue>(lowered))
            {
                continue;
            }
            auto value = std::get<ExprValue>(std::move(lowered));
            if (!value.is_literal || value.kind != TypeKind::Int)
            {
                continue;
            }
            const z3::expr idx = ctx.int_val(std::to_string(k).c_str());
            facts_.push_back(z3::select(arr_term, idx) == value.expr);
        }
    }

    // A local array named like a static hides it for the rest of the scope,
    // but the function's contract and the static's invariant still mean the
    // static. The verifier cannot follow the static while it is hidden, so
    // the hiding is refused where the contract or invariant would read it.
    void reject_hiding_contract_static(const LetStmt& s, Span at)
    {
        if (!names_static_array(s.name) || !current_function_.has_value() ||
            current_function_->decl == nullptr)
        {
            return;
        }
        const std::string_view fn = current_function_->decl->name;
        const bool named =
            static_effects_.contract_statics_of(fn).contains(s.name);
        const bool invariant_at_exit =
            invariant_statics_.contains(s.name) &&
            static_effects_.writes_of(fn).contains(s.name);
        if (named || invariant_at_exit)
        {
            const std::string name(s.name);
            diags_.push_back(error_at(
                at, "local '" + name + "' hides the static '" + name +
                        "', which this function's contract or the static's "
                        "invariant refers to; rename the local"));
        }
    }

    void check_stmt_node(const LetStmt& s, Span at, TypeKind)
    {
        if (s.type.is_array())
        {
            reject_hiding_contract_static(s, at);
        }
        // Verification scope only reasons about Int/Bool values.
        // Non-scalar bindings (e.g. structs/enums) are allowed as long as we don't
        // attach refinements to them, since we can't lower them into the solver.

        // A local `let` that shadows a module-level static (issue #287) is an
        // ordinary local binding: drop the global's opaque marking so
        // contracts on the local resolve like any other local. If the local's
        // own initializer derives from an opaque read, the let paths below
        // re-mark it.
        opaque_global_vars_.erase(s.name);
        opaque_read_vars_.erase(s.name);

        // Fixed-size arrays (issue #278): model as Z3 arrays with select/store.
        if (s.type.is_array())
        {
            check_array_let(s);
            return;
        }

        // A Phys<T> binding names an opaque pointer value. Record its element kind so that
        // read()/write() can be lowered as uninterpreted functions.
        if (s.type.name == "Phys")
        {
            if (s.type.type_arg.has_value())
            {
                phys_vars_.insert_or_assign(s.name, *s.type.type_arg);
            }
            // Re-validate the address is a constant literal inside the verifier (defense in
            // depth: the front-end enforces this, but the verifier must not trust the AST).
            if (const auto* phys = std::get_if<curlee::parser::PhysExpr>(&s.value.node))
            {
                if (!is_phys_address_literal(phys->lexeme))
                {
                    diags_.push_back(
                        error_at(s.value.span, "physical address must be a constant literal"));
                }
            }
            check_expr_for_calls(s.value);
            return;
        }

        const auto core_t = curlee::types::core_type_from_name(s.type.name);
        if (!core_t.has_value())
        {
            if (s.refinement.has_value())
            {
                diags_.push_back(
                    error_at(s.refinement->span,
                             "verification does not support refinements on non-scalar type '" +
                                 std::string(s.type.name) + "'"));
            }
            check_expr_for_calls(s.value);

            // A struct-typed `let` tracks its scalar fields exactly like a
            // struct parameter (bind_struct_fields), when the initializer's
            // shape is one struct_value_fields can see through — a struct
            // literal, or a plain name already tracked. Anything else
            // (a call's return value, ...) leaves the name untracked: `p.x`
            // then fails closed via PredMember's own diagnostic, same as an
            // ordinary non-scalar binding does today.
            if (struct_decls_.contains(s.type.name))
            {
                if (auto fields = struct_value_fields(s.value, s.type.name);
                    fields.has_value())
                {
                    lower_ctx_.struct_field_vars.insert_or_assign(
                        s.name, std::move(*fields));
                }
                else
                {
                    lower_ctx_.struct_field_vars.erase(s.name);
                }
            }
            return;
        }

        // Floating-point bindings (issue #305 F3): the initializer lowers to the
        // `(r, e)` carrier and the binding is registered in `float_terms`, which
        // is what lets a later contract, refinement or condition mention it. A
        // binding whose value the carrier cannot model (a float-signature call
        // result) lands in the `float_vars` fail-closed set instead — never
        // silently reduced to an Int-sort term (the I6 sort-tag slip-through).
        if (curlee::types::is_float_kind(core_t->kind))
        {
            // Blocker 1: the initializer must still have its call-site requires
            // and array-bounds obligations discharged (check_expr_for_calls walks
            // the calls and their arguments), which is independent of whether the
            // float value itself is modellable.
            check_expr_for_calls(s.value);
            bool modelled = false;
            // KNOWN LIMITATION (issue #305 F3 review, low severity; recorded, not
            // fixed): a BARE `let t: F64 = f64(n);` whose root is a direct
            // `f32()`/`f64()` conversion matches `is_handled_direct_call` (the
            // builtin conversion is not in `functions_`), so `lower_expr` is
            // skipped and the §5.2 Int -> float exactness obligation is never
            // buffered — rc 0, whereas `f64(n) + 0.0`, `t = f64(n);` and
            // `return f64(n);` all raise it. This is soundness-neutral today: an
            // unused binding owes nothing, and every *use* of `t` (ordering,
            // comparison, return, refinement, float callee argument) hits the
            // `float_vars` fail-closed guard or a conversion/return obligation
            // (verified: each shape errors), so it cannot be turned into a false
            // proof. Fixing it means lowering the direct conversion call here,
            // which changes the accepted set for lossy-but-discarded conversions;
            // that scope change is deliberately left to a follow-up.
            if (!is_handled_direct_call(s.value))
            {
                auto lowered = lower_expr(s.value);
                if (std::holds_alternative<Diagnostic>(lowered))
                {
                    diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                }
                else
                {
                    auto value = std::get<ExprValue>(std::move(lowered));
                    if (value.fterm.has_value())
                    {
                        lower_ctx_.float_terms.insert_or_assign(s.name, *value.fterm);
                        modelled = true;
                    }
                }
            }
            if (!modelled)
            {
                lower_ctx_.float_vars.insert(s.name);
            }
            if (s.refinement.has_value())
            {
                add_float_refinement_fact(*s.refinement);
            }
            return;
        }

        // Unsigned element kinds (U8/U16/U32/U64) are freestanding-only and treated as
        // uninterpreted by verification, mirroring Phys<T> itself.
        if (core_t->kind != TypeKind::Int && core_t->kind != TypeKind::Bool &&
            !is_phys_element_kind(core_t->kind))
        {
            diags_.push_back(
                error_at(s.type.span, "verification does not support type '" +
                                          std::string(curlee::types::to_string(*core_t)) + "'"));
            check_expr_for_calls(s.value);
            return;
        }

        if (is_phys_element_kind(core_t->kind))
        {
            // Opaque provenance is transitive: a binding whose initializer derives from a
            // Phys read() or port_in* read (directly or via an alias chain) is itself
            // opaque and must not be contractable.
            if (std::holds_alternative<curlee::parser::PhysReadExpr>(s.value.node) ||
                expr_is_opaque_read(s.value))
            {
                opaque_read_vars_.insert(s.name);
            }
            if (expr_is_port_opaque_read(s.value))
            {
                opaque_port_read_vars_.insert(s.name);
            }
            // A refinement on an opaque read value cannot be proven; surface it as a hard
            // diagnostic with the opaque-value note rather than silently passing.
            if (s.refinement.has_value() && pred_mentions_opaque_read(*s.refinement))
            {
                const bool is_port = pred_mentions_port_opaque_read(*s.refinement);
                const bool is_global = pred_mentions_global(*s.refinement);
                reject_opaque_read_contract(
                    s.refinement->span,
                    opaque_contract_message("refinement", is_port, is_global), is_port,
                    is_global);
            }

            // U8/U16/U32/U64 values lower to their Int value in the solver
            // (issues #274/#277): declare an Int-sort symbol and bind it to the
            // initializer, so the read can be bit-tested, compared, and
            // arithmetically widened while its VALUE stays uninterpreted, and a
            // U64 binding (constructed from an Int or literal) is a normal
            // Int-valued binding.
            if (is_widening_unsigned(core_t->kind))
            {
                declare_var(s.name, TypeKind::Int);

                // Unsigned lets never receive a call result (check_call only models
                // Int/Bool callee results, and an unsigned-typed callee would be a
                // front-end type mismatch); the branch is kept for symmetry with the
                // Int let path below.
                std::optional<z3::expr> call_result;
                check_expr_for_calls(s.value, &call_result);
                if (call_result.has_value()) // GCOVR_EXCL_LINE
                {
                    auto sym = fresh_symbol(s.name, TypeKind::Int);
                    lower_ctx_.int_vars.insert_or_assign(s.name, sym);
                    facts_.push_back(sym == *call_result);
                }
                else
                {
                    auto lowered = lower_expr(s.value);
                    if (std::holds_alternative<ExprValue>(lowered))
                    {
                        auto value = std::get<ExprValue>(std::move(lowered));
                        // The opaque read lowers to an Int-sort term; bind the let
                        // to it so later expressions can use the read's *type* (the
                        // value itself stays opaque — contracts still cannot mention
                        // it).
                        if (value.kind == TypeKind::Int) // GCOVR_EXCL_LINE
                        {
                            if (auto it = lower_ctx_.int_vars.find(s.name);
                                it != lower_ctx_.int_vars.end())
                            {
                                facts_.push_back(it->second == value.expr);
                            }
                        }
                    }
                }
            }
            else
            {
                check_expr_for_calls(s.value);
            }
            return;
        }

        declare_var(s.name, core_t->kind);

        if (s.refinement.has_value())
        {
            add_fact(*s.refinement);
        }

        // For call-valued lets, `check_expr_for_calls` performs the requires
        // check, pushes the callee's ensures facts, AND returns the fresh call
        // result so the let can alias it (post-state inheritance, issue #260).
        std::optional<z3::expr> call_result;
        float_signature_call_seen_ = false;
        check_expr_for_calls(s.value, &call_result);
        const bool initializer_has_float_call = float_signature_call_seen_;

        if (call_result.has_value() && core_t->kind != TypeKind::Unit)
        {
            // Bind the let to the call result so `let y = f(x);` makes `y`
            // alias the call result and the inherited ensures facts apply to it.
            // Fresh symbol per binding (the call result is itself fresh), so a
            // later reassignment of `y` cannot alias the inherited facts.
            if (core_t->kind == TypeKind::Int)
            {
                auto sym = fresh_symbol(s.name, TypeKind::Int);
                lower_ctx_.int_vars.insert_or_assign(s.name, sym);
                facts_.push_back(sym == *call_result);
            }
            else if (core_t->kind == TypeKind::Bool)
            {
                auto sym = fresh_symbol(s.name, TypeKind::Bool);
                lower_ctx_.bool_vars.insert_or_assign(s.name, sym);
                facts_.push_back(sym == *call_result);
            }
        }

        // Non-call initializers: record an equality fact so later predicates can
        // reason about the binding's value (e.g. `let x = 5;` makes `x == 5` a
        // fact, and ghost snapshots of x freeze 5).
        if (!call_result.has_value())
        {
            // FU-2 (over-broad defect): a direct call whose result lies entirely
            // outside the modelled fragment, and on which nothing the fragment can
            // reason depends, is accepted with the binding left unconstrained —
            // sound, since goals over an unconstrained Int simply fail to prove.
            // Rejecting it merely because the syntactic root is such a call was
            // the over-broad guard.
            if (is_handled_direct_call(s.value))
            {
                return;
            }
            auto lowered = lower_expr(s.value);
            if (std::holds_alternative<ExprValue>(lowered))
            {
                auto value = std::get<ExprValue>(std::move(lowered));
                if (value.kind == core_t->kind)
                {
                    if (auto it = lower_ctx_.int_vars.find(s.name); it != lower_ctx_.int_vars.end())
                    {
                        facts_.push_back(it->second == value.expr);
                    }
                    else if (auto itb = lower_ctx_.bool_vars.find(s.name);
                             itb != lower_ctx_.bool_vars.end())
                    {
                        facts_.push_back(itb->second == value.expr);
                    }
                }
            }
            else if (initializer_has_float_call)
            {
                // FU-2 (under-broad defect): when the unmodellable initializer
                // is caused by a float-signature call the lowering diagnostic
                // must fail closed, never be dropped; a nested call reports the
                // precise "cannot model the result" message from lower_expr.
                // Other unmodellable shapes (struct member reads, a compound
                // expression around a *modelled* Int call) keep the historical
                // unconstrained-binding behaviour — rejecting them would reject
                // legal programs.
                diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            }
        }
    }

    void check_stmt_node(const ReturnStmt& s, Span span, TypeKind expected_return)
    {
        if (s.value.has_value())
        {
            check_expr_for_calls(*s.value);
        }
        check_return(s, span, expected_return);
        check_exit_invariants(span);
    }

    void check_stmt_node(const ExprStmt& s, Span, TypeKind) { check_expr_for_calls(s.expr); }

    void check_stmt_node(const AssignStmt& s, Span span, TypeKind)
    {
        // `x = expr;` reassigns an existing local binding. The type checker
        // gates targets to assignable local `let` bindings (parameters and
        // ghost snapshots are read-only), so here we only need to model the
        // mutation soundly: lower the RHS (discharging any call requires/
        // ensures obligations), then rebind `x` to a fresh symbol constrained
        // to the RHS value. The OLD symbol remains in the solver's history, so
        // facts referencing it (e.g. a loop `decreases` variant lowered before
        // the assignment) stay valid and the post-mutation invariant/variant
        // re-check is non-vacuous.
        std::optional<z3::expr> rhs_call_result;
        float_signature_call_seen_ = false;
        check_expr_for_calls(s.value, &rhs_call_result);
        const bool rhs_has_float_call = float_signature_call_seen_;

        // Non-scalar bindings (structs/Phys/Unit) are not modeled in the
        // solver fragment; nothing to do beyond the call scan above.
        if (auto it = lower_ctx_.int_vars.find(s.name); it != lower_ctx_.int_vars.end())
        {
            if (rhs_call_result.has_value())
            {
                assign_var(s.name, TypeKind::Int, *rhs_call_result);
            }
            else if (!is_handled_direct_call(s.value))
            {
                // FU-2: the same rule as the `let` initializer — a direct
                // un-needed unmodelled call leaves the binding unconstrained,
                // while any other RHS that cannot be lowered must fail closed.
                auto lowered = lower_expr(s.value);
                if (std::holds_alternative<ExprValue>(lowered))
                {
                    assign_var(s.name, TypeKind::Int,
                               std::get<ExprValue>(std::move(lowered)).expr);
                }
                else if (rhs_has_float_call)
                {
                    diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                }
            }
            return;
        }
        if (auto itb = lower_ctx_.bool_vars.find(s.name); itb != lower_ctx_.bool_vars.end())
        {
            if (rhs_call_result.has_value())
            {
                assign_var(s.name, TypeKind::Bool, *rhs_call_result);
            }
            else if (!is_handled_direct_call(s.value))
            {
                // FU-2: as above, for Bool bindings.
                auto lowered = lower_expr(s.value);
                if (std::holds_alternative<ExprValue>(lowered))
                {
                    assign_var(s.name, TypeKind::Bool,
                               std::get<ExprValue>(std::move(lowered)).expr);
                }
                else if (rhs_has_float_call)
                {
                    diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                }
            }
            return;
        }
        // Floating-point assignment targets (issue #305 F3): rebind the carrier
        // to the RHS value, mirroring the Int/Bool assignment path. The
        // initializer's call-site requires and array-bounds obligations are
        // discharged by the argument walk inside check_expr_for_calls.
        if (lower_ctx_.float_vars.contains(s.name) ||
            lower_ctx_.float_terms.contains(s.name))
        {
            auto lowered = lower_expr(s.value);
            if (std::holds_alternative<Diagnostic>(lowered))
            {
                diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
                return;
            }
            auto value = std::get<ExprValue>(std::move(lowered));
            if (value.fterm.has_value())
            {
                lower_ctx_.float_terms.insert_or_assign(s.name, *value.fterm);
                lower_ctx_.float_vars.erase(s.name);
            }
            else
            {
                lower_ctx_.float_terms.erase(s.name);
                lower_ctx_.float_vars.insert(s.name);
            }
            return;
        }
        retrack_struct_assignment(s);
        (void)span;
    }

    // `p = <struct value>;` on a tracked struct binding: its fields are
    // re-derived from the new value when struct_value_fields can see
    // through it (a literal, or another tracked name), and dropped
    // otherwise — never left pointing at the pre-assignment fields.
    void retrack_struct_assignment(const AssignStmt& s)
    {
        if (!lower_ctx_.struct_field_vars.contains(s.name))
        {
            return;
        }
        const auto* lit = std::get_if<StructLiteralExpr>(&s.value.node);
        auto fields = struct_value_fields(
            s.value, lit != nullptr ? lit->type_name : std::string_view{});
        if (fields.has_value())
        {
            lower_ctx_.struct_field_vars.insert_or_assign(
                s.name, std::move(*fields));
            return;
        }
        lower_ctx_.struct_field_vars.erase(s.name);
    }

    void check_stmt_node(const IndexAssignStmt& s, Span span, TypeKind)
    {
        // `arr[i] = v;` mutates one element of an array binding. The type
        // checker gates the target to an assignable array `let` binding, so
        // here we model the mutation soundly with Z3's array theory: discharge
        // the index bounds obligation, then rebind the array to
        // `store(arr, i, v)`. The old array term stays in the solver's history
        // (facts referencing it stay valid), and select/store axioms give the
        // continuation exact read-over-write coherence.
        std::optional<z3::expr> call_result;
        check_expr_for_calls(s.value, &call_result);

        const auto meta_it = array_meta_.find(s.name);
        if (meta_it == array_meta_.end())
        {
            // Not an array binding (defense in depth: the type checker
            // rejected non-array targets already); nothing to model.
            (void)span;
            return;
        }

        // Defense in depth: the type checker already rejects a store into
        // an ingested or `const` array (`immutable_globals_`); a bound
        // array only carries `ingest_bounds`/`const_values` when it came
        // from one (declare_array_var via collect_globals), so a store
        // reaching here regardless would otherwise both violate the
        // array's advertised immutability AND invalidate the min/max or
        // exact-value fact every read of it assumes.
        if (meta_it->second.ingest_bounds.has_value() ||
            meta_it->second.const_values.has_value())
        {
            diags_.push_back(error_at(
                span, "cannot assign to '" + std::string(s.name) +
                          "': this array is immutable (ingested or "
                          "'const')"));
            return;
        }
        if (meta_it->second.elem_kind == TypeKind::Struct)
        {
            assign_struct_array_field(s, span);
            return;
        }

        auto arr = lookup_array(s.name);
        if (!arr.has_value())
        {
            (void)span;
            return;
        }

        auto idx_res = lower_expr(s.index);
        if (std::holds_alternative<Diagnostic>(idx_res))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(idx_res)));
            return;
        }
        auto idx = std::get<ExprValue>(std::move(idx_res));
        if (idx.kind != TypeKind::Int)
        {
            return;
        }
        check_array_index_bounds(span, s.name, idx.expr, meta_it->second.len);

        auto val_res = lower_expr(s.value);
        if (std::holds_alternative<Diagnostic>(val_res))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(val_res)));
            return;
        }
        auto val = std::get<ExprValue>(std::move(val_res));
        if (val.kind != TypeKind::Int && val.kind != TypeKind::Bool)
        {
            (void)span;
            return;
        }
        // A value stored into an unsigned element must fit that element's
        // width — `t[i] = v;` on `t: [U8; N]` otherwise truncates at
        // runtime with no proof (the type checker widens ANY Int here, not
        // just an in-range literal).
        const TypeKind elem_kind = meta_it->second.elem_kind;
        if (val.kind == TypeKind::Int && is_widening_unsigned(elem_kind))
        {
            check_narrowing_store(span, s.name, val.expr, elem_kind);
        }

        const z3::expr updated = z3::store(*arr, idx.expr, val.expr);
        lower_ctx_.array_vars.insert_or_assign(s.name, updated);
    }

    // Lowers `value_expr`, pushing any diagnostic. Returns nullopt with NO
    // diagnostic when the value's kind doesn't match `expected_kind` — a
    // struct field this MVP does not model (e.g. U8), which the type
    // checker already accepted at the field's own declared type, so there
    // is nothing sound to store here (fails closed silently, the same way
    // an unmodeled field's later READ fails closed with its own
    // diagnostic instead).
    std::optional<ExprValue> lower_matching_value(const Expr& value_expr,
                                                  TypeKind expected_kind)
    {
        auto val_res = lower_expr(value_expr);
        if (std::holds_alternative<Diagnostic>(val_res))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(val_res)));
            return std::nullopt;
        }
        auto val = std::get<ExprValue>(std::move(val_res));
        if (val.kind != expected_kind)
        {
            return std::nullopt;
        }
        return val;
    }

    // The field array, lowered index and lowered value `arr[i].field =
    // expr;` needs to store, or nullopt once any diagnostic (pushed by
    // the callees below) has already been reported. `s.field` empty
    // (whole-element assignment) is unreachable in a valid program — the
    // type checker already rejects it — so resolve_struct_array_field_
    // access's own "unknown field" diagnostic for it is defense in
    // depth, not a real user-facing path.
    struct StructFieldAssignInputs
    {
        z3::expr array_term;
        z3::expr index;
        z3::expr value;
    };

    std::optional<StructFieldAssignInputs> lower_struct_field_assign_inputs(
        Span span, const IndexAssignStmt& s)
    {
        auto resolved = resolve_struct_array_field_access(span, s.name,
                                                           s.index, s.field);
        if (std::holds_alternative<Diagnostic>(resolved))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(resolved)));
            return std::nullopt;
        }
        const auto [ref, idx] =
            std::get<std::pair<StructArrayFieldRef, z3::expr>>(resolved);
        auto val = lower_matching_value(s.value, ref.field_kind);
        if (!val.has_value())
        {
            return std::nullopt;
        }
        return StructFieldAssignInputs{ref.array_term, idx, val->expr};
    }

    // `arr[i].field = expr;` on an array of structs: bounds-checks the
    // index (lower_struct_field_assign_inputs), then rebinds ONLY that
    // field's own Z3 array to `store(field_array, i, value)` — the other
    // fields' arrays are untouched, mirroring the exact read-over-write
    // coherence the scalar path above gets from Z3's array theory, per
    // field instead of once.
    void assign_struct_array_field(const IndexAssignStmt& s, Span span)
    {
        auto inputs = lower_struct_field_assign_inputs(span, s);
        if (!inputs.has_value())
        {
            return;
        }
        lower_ctx_.array_field_vars.at(s.name).insert_or_assign(
            s.field,
            z3::store(inputs->array_term, inputs->index, inputs->value));
    }

    // A plain `{ ... }` or `unsafe { ... }` block. Its statements always
    // run, so what it leaves behind is a join of exactly one path: every
    // name it assigns keeps its post-block value. pop_scope() alone would
    // restore ALL bindings to their pre-block symbols and drop the facts
    // learned inside — right for the block's own `let`s, wrong for an
    // assignment to a name declared outside it (the `for` desugaring
    // wraps its whole loop in such a block).
    void check_scoped_block(const curlee::parser::Block& block,
                            TypeKind expected_return)
    {
        std::unordered_set<std::string_view> assigned_names;
        std::unordered_set<std::string_view> shadowed_names;
        collect_assigned_names(block, assigned_names);
        collect_declared_names(block, shadowed_names);
        const auto pre_int = lower_ctx_.int_vars;
        const auto pre_bool = lower_ctx_.bool_vars;
        const auto pre_float = snapshot_float_states(assigned_names);

        push_scope();
        const std::size_t facts_start = facts_.size();
        const bool diverged = check_stmts(block.stmts, expected_return);
        const auto post_int = lower_ctx_.int_vars;
        const auto post_bool = lower_ctx_.bool_vars;
        const auto post_array = lower_ctx_.array_vars;
        const auto post_float = snapshot_float_states(assigned_names);
        const std::vector<z3::expr> learned(
            facts_.begin() + static_cast<std::ptrdiff_t>(facts_start),
            facts_.end());
        pop_scope();

        if (diverged)
        {
            return; // control never reaches the code after the block
        }
        facts_.insert(facts_.end(), learned.begin(), learned.end());
        join_branch_states(pre_int, pre_bool, {post_int}, {post_bool},
                           {post_array}, pre_float, {post_float},
                           std::vector<std::vector<z3::expr>>(1),
                           assigned_names, shadowed_names);
        havoc_construct_state(assigned_names, shadowed_names);
    }

    void check_stmt_node(const BlockStmt& s, Span, TypeKind expected_return)
    {
        check_scoped_block(*s.block, expected_return);
    }

    void check_stmt_node(const UnsafeStmt& s, Span, TypeKind expected_return)
    {
        check_scoped_block(*s.body, expected_return);
    }

    void check_stmt_node(const IfStmt& s, Span, TypeKind expected_return)
    {
        check_expr_for_calls(s.cond);

        // The condition's *sound* taken/not-taken facts (§4.3 step 6). A float
        // condition installs the margin-carrying pair — the exact relation is
        // never asserted in either branch (B2); everything else keeps the exact
        // pre-F3 lowering byte for byte.
        std::optional<z3::expr> cond_fact;
        std::optional<z3::expr> cond_deny;
        if (expr_has_float_comparison(s.cond))
        {
            std::optional<BranchFacts> facts;
            if (lower_condition_facts(s.cond, facts) && facts.has_value())
            {
                cond_fact = facts->assume;
                cond_deny = facts->deny;
            }
        }
        else
        {
            auto lowered = lower_expr(s.cond);
            if (std::holds_alternative<ExprValue>(lowered))
            {
                auto value = std::get<ExprValue>(std::move(lowered));
                if (value.kind == TypeKind::Bool)
                {
                    cond_fact = std::move(value.expr);
                }
            }
        }

        // Pre-branch bindings: names the branches reassign are JOINED into the
        // continuation below, so snapshot the entry bindings to fall back to
        // the pre-branch value for a branch that leaves a name untouched (and
        // for the if's not-taken path).
        const auto pre_int = lower_ctx_.int_vars;
        const auto pre_bool = lower_ctx_.bool_vars;

        // Names reassigned in either branch (transitively through nested
        // blocks/ifs/whiles/matches/unsafe) and names SHADOWED by a `let` in a
        // branch. A shadowed name's assignments target the branch-local
        // shadow, so it must NOT be joined: the outer binding is restored by
        // pop_scope and stays unchanged.
        std::unordered_set<std::string_view> assigned_names;
        std::unordered_set<std::string_view> shadowed_names;
        collect_assigned_names(*s.then_block, assigned_names);
        collect_declared_names(*s.then_block, shadowed_names);
        if (s.else_block != nullptr)
        {
            collect_assigned_names(*s.else_block, assigned_names);
            collect_declared_names(*s.else_block, shadowed_names);
        }

        // Pre-branch carrier state of the assigned names (issue #305 F3
        // blocker): the fallback for a branch (or the not-taken path) that
        // leaves a float binding untouched.
        const auto pre_float = snapshot_float_states(assigned_names);

        // Post-branch bindings and the facts each branch contributes to the
        // continuation (everything the branch learned EXCEPT its condition
        // assumption, which must not escape: the continuation cannot assume
        // the branch was taken).
        std::unordered_map<std::string_view, z3::expr> post_then_int;
        std::unordered_map<std::string_view, z3::expr> post_then_bool;
        std::unordered_map<std::string_view, z3::expr> post_else_int;
        std::unordered_map<std::string_view, z3::expr> post_else_bool;
        std::unordered_map<std::string_view, z3::expr> post_then_array;
        std::unordered_map<std::string_view, z3::expr> post_else_array;
        std::unordered_map<std::string_view, FloatState> post_then_float;
        std::unordered_map<std::string_view, FloatState> post_else_float;
        // Everything each path established, its own condition included:
        // the join asserts these only together with the path they belong
        // to (see join_branch_states).
        std::vector<z3::expr> then_facts;
        std::vector<z3::expr> else_facts;

        // Whether each branch diverges (an unconditional break/continue,
        // possibly nested inside further if/block/unsafe wrappers) — a
        // diverging branch's post-state must not be joined into the
        // continuation, since control never reaches "after the if" along
        // that path. control_diverged_ is reset before each branch so one
        // branch's divergence cannot leak into the other's check.
        bool then_diverged = false;
        {
            push_scope();
            const std::size_t branch_facts_start = facts_.size();
            if (cond_fact.has_value())
            {
                facts_.push_back(*cond_fact);
            }
            control_diverged_ = false;
            then_diverged = check_stmts(s.then_block->stmts, expected_return);
            control_diverged_ = false;
            post_then_int = lower_ctx_.int_vars;
            post_then_bool = lower_ctx_.bool_vars;
            post_then_array = lower_ctx_.array_vars;
            post_then_float = snapshot_float_states(assigned_names);
            then_facts.assign(
                facts_.begin() + static_cast<std::ptrdiff_t>(branch_facts_start),
                facts_.end());
            pop_scope();
        }

        bool else_diverged = false;
        if (s.else_block != nullptr)
        {
            push_scope();
            const std::size_t branch_facts_start = facts_.size();
            const std::optional<z3::expr> neg_cond =
                cond_deny.has_value() ? cond_deny
                                      : (cond_fact.has_value()
                                             ? std::optional<z3::expr>(!*cond_fact)
                                             : std::nullopt);
            if (neg_cond.has_value())
            {
                facts_.push_back(*neg_cond);
            }
            control_diverged_ = false;
            else_diverged = check_stmts(s.else_block->stmts, expected_return);
            control_diverged_ = false;
            post_else_int = lower_ctx_.int_vars;
            post_else_bool = lower_ctx_.bool_vars;
            post_else_array = lower_ctx_.array_vars;
            post_else_float = snapshot_float_states(assigned_names);
            else_facts.assign(
                facts_.begin() + static_cast<std::ptrdiff_t>(branch_facts_start),
                facts_.end());
            pop_scope();
        }
        else if (cond_fact.has_value())
        {
            // The not-taken path of an `if` with no else: only its
            // condition is known.
            else_facts.push_back(cond_deny.has_value() ? *cond_deny
                                                       : !*cond_fact);
        }

        // Join: rebind each assigned name to a fresh join symbol, and
        // assert each path's facts only together with that path (see
        // join_branch_states). The empty post_else maps model the if's
        // not-taken path (the value stays at pre), so `if (c) { x = 1; }`
        // joins to `(c && x' == x_then) || (!c && x' == x_pre)`. A
        // diverging branch contributes no candidate at all (its own
        // post-state is discarded, per the comment above), leaving just
        // the surviving branch(es) — see build_branch_candidates.
        const bool has_else = s.else_block != nullptr;
        const bool else_side_diverged = has_else && else_diverged;
        join_branch_states(
            pre_int, pre_bool,
            build_branch_candidates(
                then_diverged, post_then_int,
                else_side_diverged, post_else_int),
            build_branch_candidates(
                then_diverged, post_then_bool,
                else_side_diverged, post_else_bool),
            build_branch_candidates(
                then_diverged, post_then_array,
                else_side_diverged, post_else_array),
            pre_float,
            build_branch_candidates(
                then_diverged, post_then_float,
                else_side_diverged, post_else_float),
            build_branch_candidates(then_diverged, then_facts,
                                    else_side_diverged, else_facts),
            assigned_names, shadowed_names);
        havoc_construct_state(assigned_names, shadowed_names);

        // The if statement as a whole diverges only when EVERY path does:
        // the then-branch, and (if present) the else-branch too. With no
        // else, the not-taken path always continues normally.
        control_diverged_ = then_diverged && else_side_diverged;
    }

    // Builds the candidate-post-state vector join_branch_states expects,
    // omitting a branch's map when that branch diverged (see
    // check_stmt_node(IfStmt) above) instead of joining its now-stale
    // post-state as if control could still reach the continuation via it.
    template <typename MapT>
    [[nodiscard]] static std::vector<MapT> build_branch_candidates(
        bool then_diverged, const MapT& post_then, bool else_diverged,
        const MapT& post_else)
    {
        std::vector<MapT> candidates;
        if (!then_diverged)
        {
            candidates.push_back(post_then);
        }
        if (!else_diverged)
        {
            candidates.push_back(post_else);
        }
        return candidates;
    }

    // What an expression changes: the arrays it passes by `&mut`, and the
    // statics any function it calls may write. Like an element assignment,
    // both are changed by the statement that holds the call, so a branch or
    // loop body containing it carries the changed name out to the join.
    void
    collect_mut_ref_arrays(const curlee::parser::Expr& e,
                           std::unordered_set<std::string_view>& out) const
    {
        const auto note = [&](const curlee::parser::Expr& sub)
        {
            const auto* ref = std::get_if<curlee::parser::RefArgExpr>(&sub.node);
            if (ref != nullptr && ref->is_mut)
            {
                out.insert(ref->name);
            }
            if (const auto* call = std::get_if<CallExpr>(&sub.node))
            {
                collect_call_writes(*call, out);
            }
        };
        curlee::parser::for_each_subexpr(e, note);
    }

    // The statics a call may write (havoc_written_statics' set).
    void collect_call_writes(const CallExpr& call,
                             std::unordered_set<std::string_view>& out) const
    {
        const auto* name =
            std::get_if<curlee::parser::NameExpr>(&call.callee->node);
        if (name == nullptr)
        {
            for (const auto& entry : globals_)
            {
                out.insert(entry.first);
            }
            return;
        }
        for (const auto written : static_effects_.writes_of(name->name))
        {
            if (static_is_tracked(written))
            {
                out.insert(written);
            }
        }
    }

    // collect_mut_ref_arrays over a statement's own expressions (nested
    // blocks are collect_assigned_names' recursion, not this function's).
    void collect_stmt_mut_refs(const curlee::parser::Stmt& stmt,
                               std::unordered_set<std::string_view>& out) const
    {
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, LetStmt> ||
                              std::is_same_v<Node, GhostLetStmt> ||
                              std::is_same_v<Node, AssignStmt> ||
                              std::is_same_v<Node, MatchStmt>)
                {
                    collect_mut_ref_arrays(node.value, out);
                }
                else if constexpr (std::is_same_v<Node, IndexAssignStmt>)
                {
                    collect_mut_ref_arrays(node.index, out);
                    collect_mut_ref_arrays(node.value, out);
                }
                else if constexpr (std::is_same_v<Node, ReturnStmt>)
                {
                    if (node.value.has_value())
                    {
                        collect_mut_ref_arrays(*node.value, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, ExprStmt>)
                {
                    collect_mut_ref_arrays(node.expr, out);
                }
                else if constexpr (std::is_same_v<Node, IfStmt> ||
                                   std::is_same_v<Node, WhileStmt>)
                {
                    collect_mut_ref_arrays(node.cond, out);
                }
            },
            stmt.node);
    }

    // Collect the set of names a loop body ASSIGNS (reassignment targets),
    // recursively through nested blocks, if/while/match bodies, and unsafe
    // blocks. These are exactly the loop-carried variables: names the body
    // mutates, whose pre-body value the preservation pass must abstract (the
    // standard induction hypothesis) rather than pin to the entry `let` facts.
    void
    collect_assigned_names(const curlee::parser::Block& block,
                           std::unordered_set<std::string_view>& out) const
    {
        for (const auto& stmt : block.stmts)
        {
            collect_stmt_mut_refs(stmt, out);
            std::visit(
                [&](const auto& node)
                {
                    using Node = std::decay_t<decltype(node)>;
                    if constexpr (std::is_same_v<Node, AssignStmt>)
                    {
                        out.insert(node.name);
                    }
                    else if constexpr (std::is_same_v<Node, IndexAssignStmt>)
                    {
                        // An element write mutates the array binding: the array
                        // is a loop/branch-carried variable like any scalar.
                        out.insert(node.name);
                    }
                    else if constexpr (std::is_same_v<Node, BlockStmt>)
                    {
                        if (node.block != nullptr)
                        {
                            collect_assigned_names(*node.block, out);
                        }
                    }
                    else if constexpr (std::is_same_v<Node, IfStmt>)
                    {
                        collect_assigned_names(*node.then_block, out);
                        if (node.else_block != nullptr)
                        {
                            collect_assigned_names(*node.else_block, out);
                        }
                    }
                    else if constexpr (std::is_same_v<Node, WhileStmt>)
                    {
                        collect_assigned_names(*node.body, out);
                    }
                    else if constexpr (std::is_same_v<Node, MatchStmt>)
                    {
                        for (const auto& arm : node.arms)
                        {
                            if (arm.body != nullptr)
                            {
                                collect_assigned_names(*arm.body, out);
                            }
                        }
                    }
                    else if constexpr (std::is_same_v<Node, UnsafeStmt>)
                    {
                        if (node.body != nullptr)
                        {
                            collect_assigned_names(*node.body, out);
                        }
                    }
                },
                stmt.node);
        }
    }

    // Collect the set of names DECLARED (via `let` or `ghost let`) inside a
    // block, transitively through nested blocks/if/while/match/unsafe bodies.
    // A declaration SHADOWS an outer binding of the same name, so an
    // assignment to that name inside the block targets the branch/loop-local
    // shadow, not the outer binding. The branch/loop joins below skip such
    // names: the outer binding is restored by pop_scope and must not be
    // conflated with the (scoped) shadow's value.
    static void collect_declared_names(const curlee::parser::Block& block,
                                       std::unordered_set<std::string_view>& out)
    {
        for (const auto& stmt : block.stmts)
        {
            std::visit(
                [&](const auto& node)
                {
                    using Node = std::decay_t<decltype(node)>;
                    if constexpr (std::is_same_v<Node, LetStmt>)
                    {
                        out.insert(node.name);
                    }
                    else if constexpr (std::is_same_v<Node, GhostLetStmt>)
                    {
                        out.insert(node.name);
                    }
                    else if constexpr (std::is_same_v<Node, BlockStmt>)
                    {
                        if (node.block != nullptr)
                        {
                            collect_declared_names(*node.block, out);
                        }
                    }
                    else if constexpr (std::is_same_v<Node, IfStmt>)
                    {
                        collect_declared_names(*node.then_block, out);
                        if (node.else_block != nullptr)
                        {
                            collect_declared_names(*node.else_block, out);
                        }
                    }
                    else if constexpr (std::is_same_v<Node, WhileStmt>)
                    {
                        collect_declared_names(*node.body, out);
                    }
                    else if constexpr (std::is_same_v<Node, MatchStmt>)
                    {
                        for (const auto& arm : node.arms)
                        {
                            if (arm.body != nullptr)
                            {
                                collect_declared_names(*arm.body, out);
                            }
                        }
                    }
                    else if constexpr (std::is_same_v<Node, UnsafeStmt>)
                    {
                        if (node.body != nullptr)
                        {
                            collect_declared_names(*node.body, out);
                        }
                    }
                },
                stmt.node);
        }
    }

    // What each path adds to a join: entry k of the vector is the list of
    // conjuncts `joined_name == value on path k` for every rebound name.
    using PathTerms = std::vector<std::vector<z3::expr>>;

    // Rebinds one Z3-term-valued name (an Int, a Bool or an array) to a
    // fresh join symbol built by `fresh`, and records on each path that the
    // symbol equals the name's value there (the pre-branch value `pre` for a
    // path that leaves it untouched). Returns the join symbol, or
    // std::nullopt (nothing rebound) when no path changes the name.
    std::optional<z3::expr> join_term_binding(
        std::string_view name, const z3::expr& pre,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& posts,
        const std::function<z3::expr()>& fresh, PathTerms& terms)
    {
        std::vector<z3::expr> values;
        bool any_new = false;
        for (const auto& post : posts)
        {
            const auto it = post.find(name);
            values.push_back(it != post.end() ? it->second : pre);
            any_new = any_new || !z3::eq(values.back(), pre);
        }
        if (!any_new)
        {
            return std::nullopt;
        }
        z3::expr joined = fresh();
        for (std::size_t k = 0; k < values.size(); ++k)
        {
            terms[k].push_back(joined == values[k]);
        }
        return joined;
    }

    // The float counterpart of join_term_binding (issue #305 F3): a name
    // that is unmodellable on ANY incoming path becomes fail-closed;
    // otherwise a fresh `(r, e)` carrier is tied to each path's carrier
    // (the pre-branch one for a path that leaves it untouched).
    void join_float_binding(
        std::string_view name, const FloatState& pre,
        const std::vector<std::unordered_map<std::string_view, FloatState>>& posts,
        PathTerms& terms)
    {
        bool any_new = false;
        bool any_unmodelled = false;
        std::vector<FloatState> values;
        for (const auto& post : posts)
        {
            const auto it = post.find(name);
            const FloatState& state = it != post.end() ? it->second : pre;
            values.push_back(state);
            if (!state.has_value())
            {
                any_unmodelled = true;
                any_new = any_new || pre.has_value();
            }
            else if (!pre.has_value() || !z3::eq(state->r, pre->r) ||
                     !z3::eq(state->e, pre->e))
            {
                any_new = true;
            }
        }
        if (!any_new)
        {
            return;
        }
        if (any_unmodelled)
        {
            lower_ctx_.float_terms.erase(name);
            lower_ctx_.float_vars.insert(name);
            return;
        }
        FloatTerm joined = fresh_float_term(name, pre->kind);
        for (std::size_t k = 0; k < values.size(); ++k)
        {
            terms[k].push_back(joined.r == values[k]->r &&
                               joined.e == values[k]->e);
        }
        lower_ctx_.float_vars.erase(name);
        lower_ctx_.float_terms.insert_or_assign(name, joined);
    }

    // Rebinds one assigned name across every path (see join_branch_states).
    void join_name(
        std::string_view name,
        const std::unordered_map<std::string_view, z3::expr>& pre_int,
        const std::unordered_map<std::string_view, z3::expr>& pre_bool,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_int,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_bool,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_array,
        const std::unordered_map<std::string_view, FloatState>& pre_float,
        const std::vector<std::unordered_map<std::string_view, FloatState>>& post_float,
        PathTerms& terms)
    {
        if (const auto pre = pre_int.find(name); pre != pre_int.end())
        {
            const auto fresh = [&] { return fresh_symbol(name, TypeKind::Int); };
            if (auto j = join_term_binding(name, pre->second, post_int, fresh, terms))
            {
                lower_ctx_.int_vars.insert_or_assign(name, *j);
            }
        }
        else if (const auto pre = pre_bool.find(name); pre != pre_bool.end())
        {
            const auto fresh = [&] { return fresh_symbol(name, TypeKind::Bool); };
            if (auto j = join_term_binding(name, pre->second, post_bool, fresh, terms))
            {
                lower_ctx_.bool_vars.insert_or_assign(name, *j);
            }
        }
        else if (const auto pre = lower_ctx_.array_vars.find(name);
                 pre != lower_ctx_.array_vars.end())
        {
            // Arrays assigned in branches: join to a fresh array symbol tied
            // to each path's end array (the pre-branch array for a path that
            // leaves it untouched).
            const z3::expr pre_arr = pre->second;
            const auto fresh = [&] { return fresh_array_symbol(name); };
            if (auto j = join_term_binding(name, pre_arr, post_array, fresh, terms))
            {
                lower_ctx_.array_vars.insert_or_assign(name, *j);
            }
        }
        else if (const auto pre = pre_float.find(name); pre != pre_float.end())
        {
            join_float_binding(name, pre->second, post_float, terms);
        }
    }

    // Join the post-states of a multi-way branch (if/else with an optional
    // not-taken path, match arms, a loop's exits) into the continuation.
    // Each name the paths reassign is rebound to a fresh symbol equal to its
    // end value on whichever path was taken, falling back to the PRE-branch
    // value for a path that leaves it untouched (an empty `post_int`/
    // `post_bool` entry models the if's not-taken path). Names shadowed by a
    // `let` inside a branch are skipped: their assignments target the
    // shadow, and the outer binding is restored by the scope pop.
    //
    // `path_facts[k]` is everything path k established: its own condition
    // and every fact learned along it. The continuation gets ONE fact, the
    // disjunction over paths of (path facts AND the name equalities above),
    // so a fact learned on one path is only ever used together with the
    // reason it holds. Asserting a path's facts outright would let a path
    // that cannot run (e.g. a loop guarded by `lo < hi` with `lo >= hi`)
    // make the whole continuation contradictory, or leak the path's own
    // condition into code the path does not lead to.
    //
    // Every vector has one entry per path that can reach the continuation
    // (a diverging branch contributes none).
    void join_branch_states(
        const std::unordered_map<std::string_view, z3::expr>& pre_int,
        const std::unordered_map<std::string_view, z3::expr>& pre_bool,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_int,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_bool,
        const std::vector<std::unordered_map<std::string_view, z3::expr>>& post_array,
        const std::unordered_map<std::string_view, FloatState>& pre_float,
        const std::vector<std::unordered_map<std::string_view, FloatState>>& post_float,
        const std::vector<std::vector<z3::expr>>& path_facts,
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    {
        if (path_facts.empty())
        {
            return;
        }
        PathTerms terms(path_facts.size());
        for (const auto& name : assigned_names)
        {
            if (shadowed_names.count(name) == 0)
            {
                join_name(name, pre_int, pre_bool, post_int, post_bool,
                          post_array, pre_float, post_float, terms);
            }
        }
        auto& ctx = solver_.context();
        z3::expr any_path = ctx.bool_val(false);
        for (std::size_t k = 0; k < path_facts.size(); ++k)
        {
            z3::expr path = ctx.bool_val(true);
            for (const auto& fact : path_facts[k])
            {
                path = path && fact;
            }
            for (const auto& term : terms[k])
            {
                path = path && term;
            }
            any_path = any_path || path;
        }
        facts_.push_back(any_path);
    }

    // Lower a loop contract clause into a Z3 term with the opaque-read
    // rejection applied first (an opaque read value can never satisfy a
    // contract). `int_clause` selects the Int-valued lowering used by
    // `decreases` variant expressions.
    std::optional<z3::expr> lower_loop_clause(const curlee::parser::Pred& pred,
                                              bool int_clause = false,
                                              ReadUse use = ReadUse::Trust)
    {
        if (pred_mentions_opaque_read(pred))
        {
            const bool is_port = pred_mentions_port_opaque_read(pred);
            const bool is_global = pred_mentions_global(pred);
            reject_opaque_read_contract(pred.span,
                                        opaque_contract_message("contract", is_port, is_global),
                                        is_port, is_global);
            return std::nullopt;
        }
        auto lowered = lower_clause(pred, lower_ctx_, use, int_clause);
        if (std::holds_alternative<Diagnostic>(lowered))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(lowered)));
            return std::nullopt;
        }
        return std::get<z3::expr>(std::move(lowered));
    }

    // Checks that the invariant still holds and (if present) `decreases`
    // strictly decreased, using CURRENT bindings. Factored out of the
    // preservation pass's "natural end of body" check so
    // check_stmt_node(ContinueStmt) can run the SAME two obligations at
    // ITS point in the body too — a `continue` re-enters the loop just
    // like reaching the end of body does, so it owes the same proof.
    void
    check_invariants_preserved(const std::vector<LoopInvariant>& invariants,
                               Span loop_span)
    {
        for (const auto& inv : invariants)
        {
            check_loop_invariant(inv, loop_span, /*at_entry=*/false);
        }
    }

    // Proves one loop invariant against the current bindings, at loop entry
    // or after an iteration. The invariant of a static is reported at the
    // loop, since it is not written there.
    void check_loop_invariant(const LoopInvariant& inv, Span loop_span,
                              bool at_entry)
    {
        auto lowered = lower_loop_clause(*inv.pred, false, ReadUse::Check);
        if (!lowered.has_value())
        {
            return;
        }
        const bool from_static = !inv.of_static.empty();
        std::string message =
            at_entry ? "loop invariant does not hold at loop entry"
                     : "loop invariant is not preserved by an iteration";
        if (from_static)
        {
            message = "static invariant of '" + std::string(inv.of_static) +
                      (at_entry ? "' may not hold when this loop is entered"
                                : "' may not be kept by an iteration of this "
                                  "loop");
        }
        const auto before = diags_.size();
        check_obligation(*inv.pred, lower_ctx_, *lowered,
                         from_static ? loop_span : inv.pred->span, {},
                         message);
        if (from_static && diags_.size() > before)
        {
            diags_.back().notes.push_back(Related{
                .message = "the invariant of '" + std::string(inv.of_static) +
                           "' is declared here",
                .span = inv.pred->span});
        }
    }

    // The invariants a loop keeps: its own, then those of the static arrays
    // its body may write (by name, so the diagnostics have a fixed order).
    // A static that a local of the same name hides inside the body is not
    // included.
    std::vector<LoopInvariant> loop_invariants(
        const WhileStmt& s,
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names) const
    {
        std::vector<LoopInvariant> out;
        for (const auto& inv : s.invariants)
        {
            out.push_back(LoopInvariant{&inv, {}});
        }
        StaticNames written;
        for (const auto& entry : invariant_statics_)
        {
            if (assigned_names.count(entry.first) != 0 &&
                shadowed_names.count(entry.first) == 0)
            {
                written.insert(entry.first);
            }
        }
        for (const auto name : invariant_names_in(written))
        {
            for (const auto& inv : invariant_statics_.at(name)->invariants)
            {
                out.push_back(LoopInvariant{&inv, name});
            }
        }
        return out;
    }

    void check_loop_continuation_obligations(
        const std::vector<LoopInvariant>& invariants,
        const std::optional<curlee::parser::Pred>& decreases,
        const std::optional<z3::expr>& variant_before, Span loop_span)
    {
        check_invariants_preserved(invariants, loop_span);
        if (decreases.has_value() && variant_before.has_value())
        {
            auto lowered_v = lower_loop_clause(*decreases, /*int_clause=*/true,
                                               ReadUse::Check);
            if (lowered_v.has_value())
            {
                check_obligation(
                    *decreases, lower_ctx_, *lowered_v < *variant_before,
                    decreases->span, {},
                    "decreases expression does not strictly decrease "
                    "each iteration");
            }
        }
    }

    // Builds the exit-state snapshot a `break` contributes: current
    // bindings for the loop-carried names, plus the facts pushed since
    // the loop's invariant was assumed (retained the same way IfStmt
    // retains a branch's facts about now-frozen symbols — see the
    // break-join comment on build_while_break_join).
    LoopExitState capture_loop_exit_state(const LoopFrame& frame)
    {
        LoopExitState exit;
        exit.int_vars = lower_ctx_.int_vars;
        exit.bool_vars = lower_ctx_.bool_vars;
        exit.array_vars = lower_ctx_.array_vars;
        exit.float_vars = snapshot_float_states(*frame.assigned_names);
        for (std::size_t i = frame.retained_facts_start; i < facts_.size(); ++i)
        {
            exit.retained_facts.push_back(facts_[i]);
        }
        return exit;
    }

    // A `break` leaves the loop in whatever state it is in, so the invariant
    // of each static the loop writes must hold there; it is then a fact of
    // the exit state this break contributes.
    void keep_static_invariants_at_break(const LoopFrame& frame, Span span)
    {
        for (const auto& inv : *frame.invariants)
        {
            if (inv.of_static.empty())
            {
                continue;
            }
            auto lowered = lower_loop_clause(*inv.pred, false, ReadUse::Check);
            if (!lowered.has_value())
            {
                continue;
            }
            check_obligation(*inv.pred, lower_ctx_, *lowered, span, {},
                             "static invariant of '" +
                                 std::string(inv.of_static) +
                                 "' may not hold at this break");
            facts_.push_back(*lowered);
        }
    }

    // `break`: for a contract loop, captures this path's bindings and
    // retained facts as one more candidate post-loop state (joined with
    // the normal-exit state and every other break, in
    // check_stmt_node(WhileStmt)). For a contract-less loop, nothing
    // beyond control_diverged_ is needed — see LoopFrame::has_contract.
    void check_stmt_node(const BreakStmt&, Span span, TypeKind)
    {
        if (loop_stack_.empty())
        {
            diags_.push_back(error_at(span, "'break' outside a loop"));
            return;
        }
        control_diverged_ = true;
        auto& frame = loop_stack_.back();
        if (!frame.has_contract)
        {
            return;
        }
        keep_static_invariants_at_break(frame, span);
        frame.break_exits.push_back(capture_loop_exit_state(frame));
    }

    // Runs continue_step's statements (if the loop has one — see
    // WhileStmt::continue_step) so a `continue`'s effect is reflected in
    // the bindings check_loop_continuation_obligations then checks.
    void run_continue_step(const LoopFrame& frame, TypeKind expected_return)
    {
        if (frame.continue_step == nullptr)
        {
            return;
        }
        for (const auto& stmt : frame.continue_step->stmts)
        {
            check_stmt(stmt, expected_return);
        }
    }

    // `continue`: for a contract loop, runs continue_step so its effect
    // is reflected in the bindings the continuation-obligations check
    // below uses, then checks that the invariant is preserved and
    // `decreases` strictly decreased AT THIS POINT — the same proof
    // owed at the natural end of body, since `continue` re-enters the
    // loop too. For a contract-less loop, only control_diverged_ is
    // needed (nothing is checked at the end of a single-pass body
    // either).
    void check_stmt_node(
        const ContinueStmt&, Span span, TypeKind expected_return)
    {
        if (loop_stack_.empty())
        {
            diags_.push_back(error_at(span, "'continue' outside a loop"));
            return;
        }
        control_diverged_ = true;
        auto& frame = loop_stack_.back();
        if (!frame.has_contract)
        {
            return;
        }
        frame.saw_continue = true;
        run_continue_step(frame, expected_return);
        check_loop_continuation_obligations(*frame.invariants,
                                            *frame.decreases,
                                            frame.variant_before, frame.span);
    }

    void check_stmt_node(const WhileStmt& s, Span loop_span,
                         TypeKind expected_return)
    {
        // Loop-carried names: names the body ASSIGNS (reassignment targets,
        // transitively through nested blocks/ifs/whiles/matches/unsafe) and
        // names SHADOWED by a `let` in the body. The post-loop continuation
        // carries the POST-body bindings of the former forward; the latter's
        // assignments target the loop-local shadow, so the outer binding is
        // restored by pop_scope and must not be conflated with the shadow.
        std::unordered_set<std::string_view> assigned_names;
        std::unordered_set<std::string_view> shadowed_names;
        collect_assigned_names(*s.body, assigned_names);
        collect_mut_ref_arrays(s.cond, assigned_names);
        collect_declared_names(*s.body, shadowed_names);
        if (s.continue_step != nullptr)
        {
            collect_assigned_names(*s.continue_step, assigned_names);
            collect_declared_names(*s.continue_step, shadowed_names);
        }

        // A loop that may write a static array with an invariant is checked
        // like a loop with a contract, keeping that invariant.
        const std::vector<LoopInvariant> invs =
            loop_invariants(s, assigned_names, shadowed_names);
        const bool has_contract = !invs.empty() || s.decreases.has_value();

        // A contract-less loop's condition is re-evaluated every iteration,
        // exactly like its body, so any array access reachable from it
        // needs the same single-pass tracking as the body below —
        // including one nested inside a CALL argument the condition makes
        // (check_expr_for_calls below walks into call arguments via
        // walk_call_args_for_obligations / walk_expr_for_obligations,
        // which discharges an IndexExpr's bounds obligation directly), not
        // just the plain lower_expr(cond) path further down. A contract
        // loop's condition stays outside this window: it gets a second,
        // sound re-check under the preservation pass's abstracted state
        // further down, which the entry-only lowering here does not
        // provide on its own.
        if (!has_contract)
        {
            ++single_pass_depth_;
        }

        check_expr_for_calls(s.cond);

        // Record the loop-entry lowering context so the static fuel cost model
        // can lower the `decreases` variant (D_0) against the PRE-loop
        // bindings. Assignments inside the body rebind loop-carried names to
        // fresh symbols; without this snapshot the fuel obligation would use a
        // post-mutation symbol for D_0 and spuriously fail a genuinely bounded
        // loop (docs/fuel-contracts.md's `(D_0 + 1) * (cost(c) + cost(B))`
        // formula). Keyed by this statement's address, which is stable and
        // shared with the cost model's AST walk.
        // emplace (not insert_or_assign): LoweringContext has a reference
        // member, so it is not copy-assignable; each WhileStmt is recorded
        // exactly once per function check.
        loop_entry_ctxs_.emplace(&s, lower_ctx_);

        std::optional<z3::expr> cond_fact;
        std::optional<z3::expr> cond_deny;
        if (expr_has_float_comparison(s.cond))
        {
            std::optional<BranchFacts> facts;
            if (lower_condition_facts(s.cond, facts) && facts.has_value())
            {
                cond_fact = facts->assume;
                cond_deny = facts->deny;
            }
        }
        else
        {
            auto lowered = lower_expr(s.cond);
            if (std::holds_alternative<ExprValue>(lowered))
            {
                auto value = std::get<ExprValue>(std::move(lowered));
                if (value.kind == TypeKind::Bool)
                {
                    cond_fact = std::move(value.expr);
                }
            }
        }

        // Loop without an explicit contract block: legacy single-pass mode.
        // The body is checked exactly once with the loop condition assumed as
        // a fact, then everything inside is discarded. The pre-loop bindings
        // remain EXCEPT for names the body assigns: their post-loop values are
        // unknown (there is no invariant to constrain them), so each is
        // rebound to a fresh unconstrained symbol. Otherwise
        // `let x = 0; while (c) { x = x + 1; }` would leave `x` pinned to its
        // entry `let` fact in the continuation and verify false postconditions
        // vacuously. This matches the historical behavior for loops that do
        // not assign (e.g. kernel infinite loops) and keeps them verifying
        // unchanged. The single-pass fallback is documented in
        // docs/loop-contracts.md.
        if (!has_contract)
        {
            push_scope();
            if (cond_fact.has_value())
            {
                facts_.push_back(*cond_fact);
            }
            // single_pass_depth_ was already incremented above (before the
            // condition was lowered) and stays incremented through the body:
            // every array access checked while it is above zero is recorded
            // as unproven (record_access_soundness). Nested loops (contract
            // or not) run inside this same window, so they inherit it too.
            // A break/continue here only needs control_diverged_ reset
            // once the body is done — see LoopFrame::has_contract's
            // comment for why single-pass mode needs nothing more.
            loop_stack_.push_back(LoopFrame{});
            control_diverged_ = false;
            check_stmts(s.body->stmts, expected_return);
            control_diverged_ = false;
            loop_stack_.pop_back();
            --single_pass_depth_;
            // Capture the POST-body carrier state of the loop-carried float
            // bindings (issue #305 F3 blocker) before the pop restores the
            // pre-loop bindings: a body that assigns an unmodellable float
            // value must leave the name fail-closed, not resurrect the entry
            // carrier.
            const auto post_body_float = snapshot_float_states(assigned_names);
            pop_scope();
            for (const auto& name : assigned_names)
            {
                if (shadowed_names.count(name) != 0)
                {
                    continue;
                }
                if (auto it = lower_ctx_.int_vars.find(name);
                    it != lower_ctx_.int_vars.end())
                {
                    it->second = fresh_symbol(name, TypeKind::Int);
                }
                else if (auto itb = lower_ctx_.bool_vars.find(name);
                         itb != lower_ctx_.bool_vars.end())
                {
                    itb->second = fresh_symbol(name, TypeKind::Bool);
                }
                else if (auto ita = lower_ctx_.array_vars.find(name);
                         ita != lower_ctx_.array_vars.end())
                {
                    ita->second = fresh_array_symbol(name);
                }
                else if (auto fit = post_body_float.find(name); fit != post_body_float.end())
                {
                    // Float loop-carried binding: a fresh `(r, e)` pair, exactly
                    // like the Int/Bool rebinding above. Without this the
                    // pre-loop carrier (e.g. `let t = 0.0`) leaked into the
                    // continuation and proved false postconditions — the F3
                    // loop-carried false proof.
                    if (fit->second.has_value())
                    {
                        lower_ctx_.float_vars.erase(name);
                        lower_ctx_.float_terms.insert_or_assign(
                            name, fresh_float_term(name, fit->second->kind));
                    }
                    else
                    {
                        lower_ctx_.float_terms.erase(name);
                        lower_ctx_.float_vars.insert(name);
                    }
                }
            }
            havoc_construct_state(assigned_names, shadowed_names);
            return;
        }

        // ----- Loop with a contract block: sound loop-invariant reasoning -----
        //
        // Issue #268 (assignment) makes loop-carried mutation expressible, so
        // the preservation pass is the real workhorse here. Per loop:
        //
        //  1. ENTRY: each invariant must hold at loop entry (proved from the
        //     pre-loop facts, not assumed).
        //  2. PRESERVATION: for ARBITRARY state satisfying invariant && cond,
        //     one body pass must re-establish each invariant. The body's
        //     ASSIGNMENTS (loop-carried mutation) are modeled via fresh
        //     symbols, and the loop-carried variables are ABSTRACTED before
        //     the body runs: each name the body assigns is rebound to a fresh
        //     unconstrained symbol, so the proof covers every reachable
        //     iteration, not just the first (the entry `let` facts would
        //     otherwise pin the pre-body value and limit the proof to the
        //     first-iteration path). The invariant/cond facts assumed for the
        //     body are lowered against these abstracted symbols.
        //  3. VARIANT: `decreases(D)` must be non-negative at entry (D >= 0,
        //     checked against the real entry state) and each iteration must
        //     strictly decrease it: D_after < D_before where D_before is the
        //     variant in the abstracted pre-iteration state.
        //  4. POST-STATE: after the loop, invariant && !cond become facts for
        //     the continuation (partial-correctness post-state; total
        //     correctness is established by the variant obligation).

        // Entry invariants: prove against pre-loop facts (checked, not assumed).
        for (const auto& inv : invs)
        {
            check_loop_invariant(inv, loop_span, /*at_entry=*/true);
        }

        // Variant well-foundedness at entry: D >= 0 (real entry state).
        if (s.decreases.has_value())
        {
            auto lowered_v = lower_loop_clause(
                *s.decreases, /*int_clause=*/true, ReadUse::Check);
            if (lowered_v.has_value())
            {
                const auto& d = *s.decreases;
                check_obligation(d, lower_ctx_, *lowered_v >= 0, d.span, {},
                                 "decreases expression must be non-negative at loop entry");
            }
        }

        // Preservation pass: abstract the loop-carried variables, assume
        // invariant && cond, run the body once, then obligation-check each
        // invariant and the variant decrease at the end. The push_scope
        // isolates the body's bindings and facts; the pop below restores the
        // pre-loop state (post-state facts are re-added after).
        //
        // `post_body_int`/`post_body_bool` capture the POST-body bindings of
        // the loop-carried names so the continuation can carry them forward
        // (the pop restores the pre-loop bindings).
        std::unordered_map<std::string_view, z3::expr> post_body_int;
        std::unordered_map<std::string_view, z3::expr> post_body_bool;
        std::unordered_map<std::string_view, z3::expr> post_body_array;
        std::unordered_map<std::string_view, FloatState> post_body_float;
        // Captured from loop_stack_ before pop_scope() so the post-loop
        // join below (after this block) can still see break_exits.
        LoopFrame frame;
        // Whether the body fell off its own end normally (false) or
        // diverged via break/continue (true) — needed after this block
        // to know whether post_body_* is a valid join candidate.
        bool body_diverged = false;
        {
            push_scope();
            frame.has_contract = true;
            frame.invariants = &invs;
            frame.span = loop_span;
            frame.decreases = &s.decreases;
            frame.continue_step = s.continue_step.get();
            frame.assigned_names = &assigned_names;
            frame.retained_facts_start = facts_.size();

            // Abstract the loop-carried variables: names the body ASSIGNS are
            // rebound to fresh symbols constrained only by the invariant/cond
            // facts assumed below. This makes the preservation proof quantify
            // over every reachable iteration state (the standard partial-
            // correctness induction), instead of the specific entry values the
            // `let` facts would pin. Names the body never assigns are
            // loop-invariant and keep their facts.
            for (const auto& name : assigned_names)
            {
                // insert_or_assign-style: z3::expr is not default-constructible,
                // so rebind through the found iterator rather than operator[].
                if (auto it = lower_ctx_.int_vars.find(name);
                    it != lower_ctx_.int_vars.end())
                {
                    it->second = fresh_symbol(name, TypeKind::Int);
                }
                else if (auto itb = lower_ctx_.bool_vars.find(name);
                         itb != lower_ctx_.bool_vars.end())
                {
                    itb->second = fresh_symbol(name, TypeKind::Bool);
                }
                else if (auto ita = lower_ctx_.array_vars.find(name);
                         ita != lower_ctx_.array_vars.end())
                {
                    // Array-sort bindings are abstracted like scalars so the
                    // preservation proof covers every reachable array state
                    // (issue #278): the invariant facts constrain the element
                    // content only through the index-bounds obligations, and
                    // select/store give exact read-over-write semantics.
                    ita->second = fresh_array_symbol(name);
                }
                else if (auto itf = lower_ctx_.float_terms.find(name);
                         itf != lower_ctx_.float_terms.end())
                {
                    // Float loop-carried binding (issue #305 F3 blocker):
                    // abstract to a fresh `(r, e)` pair per iteration, exactly
                    // like the Int/Bool/array abstraction above. The invariant
                    // facts assumed immediately below then re-establish the
                    // bound, so the preservation proof covers every reachable
                    // iteration instead of the entry `let` value. A name the
                    // carrier cannot model stays fail-closed in `float_vars`.
                    itf->second = fresh_float_term(name, itf->second.kind);
                }
            }
            havoc_construct_state(assigned_names, shadowed_names);

            // Assume the invariants (facts) for the body, lowered against the
            // abstracted loop-carried symbols.
            for (const auto& inv : invs)
            {
                auto lowered_inv = lower_loop_clause(*inv.pred);
                if (lowered_inv.has_value())
                {
                    facts_.push_back(*lowered_inv);
                }
            }
            // The loop condition must constrain the ABSTRACTED symbols too:
            // cond_fact was lowered at loop entry against the real bindings,
            // so re-assume it here (the post-state still uses the entry-level
            // cond_fact below, which is correct there). A float condition goes
            // through the margin-carrying branch facts, never the bare relation.
            assume_condition_fact(s.cond, /*negated=*/false);

            // D_before for the decrease obligation: the variant evaluated in
            // the abstracted PRE-iteration state.
            std::optional<z3::expr> variant_before;
            if (s.decreases.has_value())
            {
                auto lowered_v = lower_loop_clause(*s.decreases, /*int_clause=*/true);
                if (lowered_v.has_value())
                {
                    variant_before = *lowered_v;
                }
            }
            frame.variant_before = variant_before;
            loop_stack_.push_back(frame);

            control_diverged_ = false;
            body_diverged = check_stmts(s.body->stmts, expected_return);

            // A break/continue partway through already did whatever it
            // owed (continue: ran continue_step and checked these same
            // two obligations at its own point; break: captured an exit
            // candidate below via loop_stack_.back().break_exits — see
            // check_stmt_node(BreakStmt/ContinueStmt)). Only a body that
            // falls off the end normally still owes them here, plus
            // continue_step's own effect first — a `for`-desugared loop's
            // induction variable must advance on every path that reaches
            // the next condition check, not just the ones with an
            // explicit `continue`.
            if (!body_diverged)
            {
                if (s.continue_step != nullptr)
                {
                    check_stmts(s.continue_step->stmts, expected_return);
                }
                check_loop_continuation_obligations(invs, s.decreases,
                                                    variant_before, loop_span);
            }

            // Capture the POST-body bindings of the loop-carried names so the
            // continuation below can carry them forward (the pop restores the
            // pre-loop bindings). These symbols are unconstrained after the pop
            // (the body's assignment facts are scoped), so the invariant/!cond
            // facts re-added below are the only constraints on them — exactly
            // the partial-correctness post-state of the loop. Skipped when the
            // body diverged: there is no "normal completion" state to carry
            // forward for this candidate then (see the post-loop join below).
            if (!body_diverged)
            {
                for (const auto& name : assigned_names)
                {
                    if (auto it = lower_ctx_.int_vars.find(name);
                        it != lower_ctx_.int_vars.end())
                    {
                        post_body_int.insert_or_assign(name, it->second);
                    }
                    else if (auto itb = lower_ctx_.bool_vars.find(name);
                             itb != lower_ctx_.bool_vars.end())
                    {
                        post_body_bool.insert_or_assign(name, itb->second);
                    }
                    else if (auto ita = lower_ctx_.array_vars.find(name);
                             ita != lower_ctx_.array_vars.end())
                    {
                        post_body_array.insert_or_assign(name, ita->second);
                    }
                }
                // Same for the loop-carried float bindings (issue #305 F3
                // blocker): capture the post-body carrier (or its
                // fail-closed absence) before the pop restores the
                // pre-loop bindings.
                post_body_float = snapshot_float_states(assigned_names);
            }

            frame = std::move(loop_stack_.back());
            loop_stack_.pop_back();
            control_diverged_ = false;
            pop_scope();
        }

        // Post-state. The loop is left either through its condition going
        // false, in a state that satisfies the invariant, or through a
        // `break`. With no `break` and a body that reaches its own end,
        // the continuation is just the first of those: the invariant and
        // !cond as facts, with the loop-carried names rebound to their
        // POST-BODY symbols (the values after the final iteration).
        // pop_scope above restored the PRE-loop bindings, so the post-body
        // bindings are carried forward before the invariant/!cond facts
        // are lowered against them. Without this the continuation would
        // see the pre-loop value (e.g. `total` still pinned to its entry
        // `let` fact) and BOTH accept false postconditions about
        // loop-carried values and fail true ones — the finding that
        // reopened #268.
        if (frame.saw_continue)
        {
            // The array a `store` chain describes is the one at the end of
            // the body; an iteration that ended in `continue` may have left
            // it different, so nothing is known of it after the loop.
            for (auto& entry : post_body_array)
            {
                entry.second = fresh_array_symbol(entry.first);
            }
        }
        const LoopExitState post_body{post_body_int, post_body_bool,
                                      post_body_array, post_body_float, {}};
        if (frame.break_exits.empty() && !body_diverged)
        {
            carry_post_body_bindings(post_body, assigned_names,
                                     shadowed_names);
            for (const auto& inv : invs)
            {
                auto lowered_inv = lower_loop_clause(*inv.pred);
                if (lowered_inv.has_value())
                {
                    facts_.push_back(*lowered_inv);
                }
            }
            // The negated condition must constrain the POST-LOOP symbols too:
            // the entry-level cond_fact references the pre-loop bindings and
            // would leave the post-loop variant value unconstrained (e.g. `i`
            // staying below `n`, making `ensures result == n` unprovable).
            // For a float condition this is the §4.3 step-6 not-taken side,
            // never `!` of the bare relation.
            assume_condition_fact(s.cond, /*negated=*/true);
            havoc_construct_state(assigned_names, shadowed_names);
            return;
        }

        // Post-state with a `break`, or with a body whose every path
        // breaks or continues: the continuation is the disjunction of the
        // condition-false exit and each break's captured state, joined
        // with the same join_branch_states machinery an if/else uses. The
        // condition-false exit is a candidate even when the body never
        // reaches its own end: the loop may not run at all, or may leave
        // after a `continue`, and its state satisfies invariant && !cond
        // either way. Each candidate's facts hold only together with its
        // own bindings.
        build_while_break_join(
            s, frame,
            body_diverged ? fresh_cond_exit_state(assigned_names,
                                                  shadowed_names)
                          : post_body,
            assigned_names, shadowed_names);
        havoc_construct_state(assigned_names, shadowed_names);
    }

    // Rebinds each loop-carried name to its symbol in `state`, so
    // invariant/!cond lowered next describe that state. A name shadowed by
    // a `let` in the body is skipped: its assignments target the shadow,
    // and the outer binding is unchanged by the loop.
    void carry_post_body_bindings(
        const LoopExitState& state,
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    {
        for (const auto& name : assigned_names)
        {
            if (shadowed_names.count(name) != 0)
            {
                continue;
            }
            auto it = state.int_vars.find(name);
            auto itb = state.bool_vars.find(name);
            auto ita = state.array_vars.find(name);
            auto itf = state.float_vars.find(name);
            if (it != state.int_vars.end())
            {
                lower_ctx_.int_vars.insert_or_assign(name, it->second);
            }
            else if (itb != state.bool_vars.end())
            {
                lower_ctx_.bool_vars.insert_or_assign(name, itb->second);
            }
            else if (ita != state.array_vars.end())
            {
                lower_ctx_.array_vars.insert_or_assign(name, ita->second);
            }
            else if (itf != state.float_vars.end())
            {
                if (itf->second.has_value())
                {
                    lower_ctx_.float_vars.erase(name);
                    lower_ctx_.float_terms.insert_or_assign(name,
                                                            *itf->second);
                    // Re-establish the carrier invariant for the value
                    // carried out of the loop (the abstraction's `e >= 0`
                    // fact was scoped to the preservation pass and has
                    // been popped).
                    facts_.push_back(
                        itf->second->e >= solver_.context().real_val(0));
                }
                else
                {
                    lower_ctx_.float_terms.erase(name);
                    lower_ctx_.float_vars.insert(name);
                }
            }
        }
    }

    // The bindings of a loop left through its condition when the body
    // never reaches its own end, so there is no post-body symbol to
    // carry: each loop-carried name gets a fresh one, constrained only by
    // the invariant and !cond lowered against it (a float that could not
    // be modelled stays that way).
    LoopExitState fresh_cond_exit_state(
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    {
        LoopExitState exit;
        for (const auto& name : assigned_names)
        {
            if (shadowed_names.count(name) != 0)
            {
                continue;
            }
            if (lower_ctx_.int_vars.contains(name))
            {
                exit.int_vars.insert_or_assign(
                    name, fresh_symbol(name, TypeKind::Int));
            }
            else if (lower_ctx_.bool_vars.contains(name))
            {
                exit.bool_vars.insert_or_assign(
                    name, fresh_symbol(name, TypeKind::Bool));
            }
            else if (lower_ctx_.array_vars.contains(name))
            {
                exit.array_vars.insert_or_assign(name,
                                                 fresh_array_symbol(name));
            }
        }
        for (const auto& [name, state] : snapshot_float_states(assigned_names))
        {
            if (shadowed_names.count(name) != 0)
            {
                continue;
            }
            exit.float_vars.insert_or_assign(
                name, state.has_value()
                          ? FloatState(fresh_float_term(name, state->kind))
                          : std::nullopt);
        }
        return exit;
    }

    // The condition-false candidate for build_while_break_join: the
    // invariant and !cond lowered against `exit`'s bindings, which are
    // carried in only while they are lowered. They hold only on the path
    // that leaves the loop through its condition, so they travel with
    // that candidate instead of joining facts_.
    LoopExitState assert_normal_exit_candidate(
        const WhileStmt& s, const LoopFrame& frame, const LoopExitState& exit,
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    {
        push_scope();
        const auto facts_start = static_cast<std::ptrdiff_t>(facts_.size());
        carry_post_body_bindings(exit, assigned_names, shadowed_names);
        for (const auto& inv : *frame.invariants)
        {
            auto lowered_inv = lower_loop_clause(*inv.pred);
            if (lowered_inv.has_value())
            {
                facts_.push_back(*lowered_inv);
            }
        }
        assume_condition_fact(s.cond, /*negated=*/true);
        LoopExitState candidate = exit;
        candidate.retained_facts.assign(facts_.begin() + facts_start,
                                        facts_.end());
        pop_scope();
        return candidate;
    }

    // Each break's retained facts are re-asserted (mirrors if/else's
    // retained_facts pattern) so they survive the pop_scope() that
    // already discarded the live solver history they came from, then
    // its bindings become one more join candidate.
    void collect_break_exit_candidates(
        const LoopFrame& frame, std::vector<LoopExitState>& candidates)
    {
        for (const auto& exit : frame.break_exits)
        {
            candidates.push_back(exit);
        }
    }

    // The four per-type candidate vectors join_branch_states expects,
    // unzipped from a vector of LoopExitState (see
    // unzip_loop_exit_states).
    struct UnzippedCandidates
    {
        std::vector<std::unordered_map<std::string_view, z3::expr>>
            int_candidates;
        std::vector<std::unordered_map<std::string_view, z3::expr>>
            bool_candidates;
        std::vector<std::unordered_map<std::string_view, z3::expr>>
            array_candidates;
        std::vector<std::unordered_map<std::string_view, FloatState>>
            float_candidates;
        std::vector<std::vector<z3::expr>> path_facts;
    };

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
        }
        return out;
    }

    // Joins every collected candidate (the normal exit, if reachable,
    // plus one per break) the same way check_stmt_node(IfStmt) joins its
    // branches — see join_branch_states.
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

    // The `break`-aware half of check_stmt_node(WhileStmt)'s post-state:
    // see the comment at its one call site above. `cond_exit` holds the
    // bindings of the state in which the condition went false.
    void build_while_break_join(
        const WhileStmt& s, const LoopFrame& frame,
        const LoopExitState& cond_exit,
        const std::unordered_set<std::string_view>& assigned_names,
        const std::unordered_set<std::string_view>& shadowed_names)
    {
        std::vector<LoopExitState> candidates;
        candidates.push_back(assert_normal_exit_candidate(
            s, frame, cond_exit, assigned_names, shadowed_names));
        collect_break_exit_candidates(frame, candidates);
        join_while_break_candidates(candidates, assigned_names,
                                    shadowed_names);
    }

    void check_stmt_node(const MatchStmt& s, Span, TypeKind expected_return)
    {
        check_expr_for_calls(s.value);

        // Match arms are branches: names they reassign are JOINED into the
        // continuation (same as if/else). Snapshot the pre-match bindings and
        // collect the names reassigned / shadowed across any arm.
        const auto pre_int = lower_ctx_.int_vars;
        const auto pre_bool = lower_ctx_.bool_vars;
        std::unordered_set<std::string_view> assigned_names;
        std::unordered_set<std::string_view> shadowed_names;
        for (const auto& arm : s.arms)
        {
            if (arm.body != nullptr)
            {
                collect_assigned_names(*arm.body, assigned_names);
                collect_declared_names(*arm.body, shadowed_names);
            }
        }

        // Pre-match carrier state of the assigned names (issue #305 F3
        // blocker): the fallback for an arm that leaves a float binding
        // untouched.
        const auto pre_float = snapshot_float_states(assigned_names);

        // Per-arm post bindings and the facts each arm contributes to the
        // continuation (every fact the arm learned: match arms carry no
        // condition assumption to filter). arm_diverged records whether
        // each arm ends in an unconditional break/continue — a diverging
        // arm's post-state must not be joined (see filter_diverged_arms),
        // the same reason a diverging if/else branch's isn't.
        std::vector<std::unordered_map<std::string_view, z3::expr>> post_int(s.arms.size());
        std::vector<std::unordered_map<std::string_view, z3::expr>> post_bool(s.arms.size());
        std::vector<std::unordered_map<std::string_view, z3::expr>> post_array(s.arms.size());
        std::vector<std::unordered_map<std::string_view, FloatState>> post_float(s.arms.size());
        std::vector<bool> arm_diverged(s.arms.size(), false);
        std::vector<std::vector<z3::expr>> arm_facts(s.arms.size());

        for (std::size_t arm_idx = 0; arm_idx < s.arms.size(); ++arm_idx)
        {
            const auto& arm = s.arms[arm_idx];
            push_scope();
            const std::size_t arm_facts_start = facts_.size();
            control_diverged_ = false;
            if (arm.body != nullptr)
            {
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
        }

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

        // The match as a whole diverges only when every arm does — sound
        // because Curlee's match is exhaustive (type_check.cpp rejects a
        // missing arm), so there is no implicit "no arm matched" path
        // that could still reach the continuation normally.
        control_diverged_ = !arm_diverged.empty() &&
                             std::all_of(arm_diverged.begin(),
                                         arm_diverged.end(),
                                         [](bool d) { return d; });
    }

    // The N-ary counterpart of build_branch_candidates (see
    // check_stmt_node(IfStmt)): omits a diverged arm's post-state from
    // the candidate vector join_branch_states expects, for MatchStmt's
    // arbitrary-arity arms.
    template <typename MapT>
    [[nodiscard]] static std::vector<MapT> filter_diverged_arms(
        const std::vector<bool>& arm_diverged,
        const std::vector<MapT>& post_arm)
    {
        std::vector<MapT> candidates;
        for (std::size_t i = 0; i < post_arm.size(); ++i)
        {
            if (!arm_diverged[i])
            {
                candidates.push_back(post_arm[i]);
            }
        }
        return candidates;
    }

    static bool ends_with_return(const Block& body)
    {
        return !body.stmts.empty() &&
               std::holds_alternative<curlee::parser::ReturnStmt>(
                   body.stmts.back().node);
    }

    void check_function(const Function& f)
    {
        auto sig_it = functions_.find(f.name);
        if (sig_it == functions_.end())
        {
            return;
        }

        // Extern functions are a trusted boundary: the implementation is
        // provided at link time by the host stub/runtime, so their contracts
        // are ASSUMED, not verified. Emit a Note so the trust transfer is
        // explicit ("never silently drop a contract"), and do not attempt to
        // prove requires/ensures against a body that does not exist.
        if (f.is_extern)
        {
            Diagnostic d = note_at(f.span, "extern boundary: contract assumed, not verified");
            if (!f.requires_clauses.empty() || !f.ensures.empty())
            {
                d.notes.push_back(Related{.message =
                                              "extern declaration carries contracts that are "
                                              "assumed without proof",
                                          .span = f.span});
            }
            diags_.push_back(std::move(d));
            return;
        }

        current_function_ = sig_it->second;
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

        // Seed module-level mutable state (issue #287): every function sees a
        // FRESH opaque solver symbol per global, so reads are uninterpreted
        // (like a Phys/port read) and no fact links this function's view to any
        // other call's — the verifier cannot reason across separate entry
        // points, and the honest MVP story is "opaque once written". Writes
        // rebind the name to a fresh symbol constrained to the RHS (exactly the
        // local-assignment path), giving within-function read-over-write
        // coherence without claiming anything about other calls. The names are
        // marked opaque so a requires/ensures/refinement/invariant mentioning a
        // global fails with the module-state diagnostic instead of a solver
        // model.
        for (const auto& [name, meta] : globals_)
        {
            if (meta.kind == TypeKind::Array &&
                meta.elem_kind == TypeKind::Struct)
            {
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
        }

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
            // `let`/module `static` array. The array-bounds obligation
            // (keyed off array_meta_[name].len), the narrowing-store
            // obligation, and the width-based read facts all key off this
            // same per-name ArrayMeta, so none of them need special-casing
            // for a ref parameter beyond this binding — they apply
            // automatically.
            // A caller's ingested/const min/max or exact-value facts do
            // NOT carry in: this function is verified once, independent of
            // any specific call site (check_call below only ever forgets
            // facts on a `&mut` argument; it has no cheap way to hand this
            // callee's OWN single verification pass a particular caller's
            // array content).
            if (param_kind == TypeKind::Array)
            {
                const auto& info = sig_it->second.param_array_info[i];
                if (info->elem_kind == TypeKind::Struct)
                {
                    declare_struct_array_var(param.name, info->struct_name,
                                             info->len);
                    continue;
                }
                declare_array_var(param.name, info->elem_kind, info->len);
                continue;
            }

            // Phys<T> parameters are opaque pointers; record their element kind so that
            // read()/write() on the parameter can be lowered.
            if (param_kind == TypeKind::Phys && param.type.type_arg.has_value())
            {
                phys_vars_.insert_or_assign(param.name, *param.type.type_arg);
            }

            // Unsigned element-kind parameters are opaque: a refinement/requires on them
            // cannot be proven, so mark them opaque to route any such contract to the hard
            // opaque-read diagnostic.
            if (is_phys_element_kind(param_kind))
            {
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
            }

            // F32/F64 parameters bind to the `(r, e)` carrier (issue #305 F3):
            // `r` is a fresh Real constant — the parameter's exact value — and
            // `e = 0` (representation error only; the §4.3 step-4 magnitude
            // obligation is what still shows the value finite when it is used).
            // A `where` refinement on such a parameter is an exact real fact,
            // because `e = 0` has no runtime gap.
            if (curlee::types::is_float_kind(param_kind))
            {
                const std::string r_name = "fp_param_" + std::string(param.name);
                FloatTerm term{solver_.context().real_const(r_name.c_str()),
                               solver_.context().real_val(0), param_kind, /*exact=*/true, {}};
                lower_ctx_.float_terms.insert_or_assign(param.name, term);
                if (param.refinement.has_value())
                {
                    add_fact(*param.refinement);
                }
                continue;
            }

            declare_var(param.name, param_kind);

            // A U8/U16/U32 parameter's declared type already guarantees its
            // range at every call site (the type checker admits no other
            // value there), so the callee's own body can assume it: without
            // this, a genuinely U8-typed parameter stored into a U8 array
            // element failed T03's own narrowing-store obligation with an
            // out-of-width counterexample no real call could ever produce.
            if (has_range_fact(param_kind))
            {
                if (const auto it = lower_ctx_.int_vars.find(param.name);
                    it != lower_ctx_.int_vars.end())
                {
                    push_range_fact(it->second, param_kind);
                }
            }

            if (param.refinement.has_value())
            {
                add_fact(*param.refinement);
            }
        }

        assume_entry_invariants(f);

        // Contract-block ghost snapshots are lowered into the function's solver
        // context BEFORE requires/ensures are added, so the function's own
        // postcondition can reference them (the roadmap's pre-state snapshot
        // pattern). The snapshot bindings are also copied into call-site
        // post_ctx (via the callee's ghost_lets) so inherited ensures resolve
        // them at the call site.
        for (const auto& g : f.ghost_lets)
        {
            lower_ghost_let(g, lower_ctx_);
        }

        // What `old(...)` in an `ensures` clause refers to: every array and
        // scalar as it is when the function is entered.
        lower_ctx_.old_array_vars = lower_ctx_.array_vars;
        lower_ctx_.old_int_vars = lower_ctx_.int_vars;
        lower_ctx_.old_bool_vars = lower_ctx_.bool_vars;

        // Requires clauses are ASSUMED for the body (the caller proves them at
        // the call site, `check_float_call_requires`). A clause mentioning a
        // floating-point value lowers through the carrier; one that cannot be
        // lowered at all (an out-of-fragment construct) reports its own precise
        // diagnostic and is not silently dropped.
        for (const auto& req : f.requires_clauses)
        {
            add_fact(req, /*allow_reads=*/true);
        }

        for (const auto& stmt : f.body.stmts)
        {
            check_stmt(stmt, sig_it->second.result);
        }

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

        // Static fuel (WCET) obligation: if the function declares a `fuel`
        // bound, the symbolic cost of the body must not exceed it. The cost
        // model lowers the body into a Z3 Int cost expression (calls to
        // fuel-annotated callees propagate their declared costs via the
        // call-graph table); loops must carry a provable `decreases` variant
        // (fail closed otherwise). Runs while the parameter bindings are still
        // in scope so the bound and body expressions resolve.
        //
        // Extern functions are excluded: their `fuel` bound is a *trusted* cost
        // annotation for the opaque body (used at call sites), not a proof
        // obligation against a body that does not exist.
        if (f.fuel_bound.has_value() && !f.is_extern)
        {
            check_fuel_obligation(f, sig_it->second);
        }

        pop_scope();
        current_function_.reset();
    }

    // Check a function's static fuel (WCET) obligation: symbolic cost of the
    // body must be <= the declared `fuel` bound. Uses the standard solver
    // obligation path (facts + !obligation); SAT yields a WCET-violating input
    // assignment with a model note. Fail-closed diagnostics (loop without
    // `decreases`, callee without a declared bound) are reported by the cost
    // model and surfaced as errors.
    void check_fuel_obligation(const Function& f, const FunctionSig& sig)
    {
        const auto& bound_pred = *f.fuel_bound;

        // Build a RESTRICTED lowering context for the DECLARED FUEL BOUND only:
        // parameters + contract-block ghost snapshots are in scope; local `let`
        // bindings from the body are NOT. This prevents a fuel clause from
        // silently depending on a local binding whose value the solver can shift
        // to weaken the obligation.
        LoweringContext fuel_ctx(solver_.context());
        fuel_ctx.ghost_fns = &ghost_fns_;
        for (std::size_t i = 0; i < sig.params.size() && i < f.params.size(); ++i)
        {
            const auto& param = f.params[i];
            const auto kind = sig.params[i];
            // Reuse the FRESH symbols the body check bound for each parameter
            // (lower_ctx_ is still live: the fuel check runs inside the
            // function scope). Creating a plain-named constant here would give
            // the bound a solver symbol UNRELATED to the one the cost/facts
            // reference, making every input-dependent bound unconstrained and
            // the fuel obligation spuriously fail.
            if (kind == TypeKind::Int)
            {
                auto it = lower_ctx_.int_vars.find(param.name);
                if (it != lower_ctx_.int_vars.end())
                {
                    fuel_ctx.int_vars.emplace(param.name, it->second);
                }
                else // GCOVR_EXCL_LINE
                {
                    auto sym = solver_.context().int_const(std::string(param.name).c_str());
                    fuel_ctx.int_vars.emplace(param.name, sym);
                }
            }
            else if (kind == TypeKind::Bool)
            {
                auto it = lower_ctx_.bool_vars.find(param.name);
                if (it != lower_ctx_.bool_vars.end())
                {
                    fuel_ctx.bool_vars.emplace(param.name, it->second);
                }
                else // GCOVR_EXCL_LINE
                {
                    auto sym = solver_.context().bool_const(std::string(param.name).c_str());
                    fuel_ctx.bool_vars.emplace(param.name, sym);
                }
            }
            else if (curlee::types::is_float_kind(kind))
            {
                // A float parameter is not bound in the restricted fuel context
                // either; register it so a `fuel` bound referencing it reports
                // the explicit float diagnostic rather than an unknown name.
                fuel_ctx.float_vars.insert(param.name);
            }
        }
        for (const auto& g : f.ghost_lets)
        {
            auto saved_int = std::move(lower_ctx_.int_vars);
            auto saved_bool = std::move(lower_ctx_.bool_vars);
            lower_ctx_.int_vars = fuel_ctx.int_vars;
            lower_ctx_.bool_vars = fuel_ctx.bool_vars;
            lower_ghost_let(g, fuel_ctx);
            lower_ctx_.int_vars = std::move(saved_int);
            lower_ctx_.bool_vars = std::move(saved_bool);
        }

        // Lower the declared bound against the restricted scope.
        auto lowered_bound = lower_predicate_int_named(bound_pred, fuel_ctx, "fuel");
        if (std::holds_alternative<Diagnostic>(lowered_bound))
        {
            diags_.push_back(std::get<Diagnostic>(std::move(lowered_bound)));
            return;
        }

        // Compute the symbolic cost of the body against the FULL lowering
        // context: the cost walker needs the loop-entry bindings (local lets in
        // scope at each WhileStmt) to lower the `decreases` variant soundly. The
        // shadowing rejection in the cost model guards against a vacuous variant;
        // call arguments legitimately reference local lets. The recorded
        // loop-entry contexts let each `while`'s variant lower against its
        // PRE-loop bindings (assignment inside the body rebinds names to fresh
        // symbols; see loop_entry_ctxs_).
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
        {
            solver_.add(fact);
        }
        solver_.add(total_cost > std::get<z3::expr>(lowered_bound));
        const auto res = solver_.check();

        if (res == CheckResult::Sat)
        {
            Diagnostic d =
                error_at(f.span, "fuel bound may be exceeded: worst-case cost exceeds the "
                                 "declared fuel '" +
                                     pred_to_string(bound_pred) + "'");
            Related goal;
            goal.message = "goal: total_cost <= " + pred_to_string(bound_pred);
            goal.span = std::nullopt;
            d.notes.push_back(std::move(goal));

            // Model note over the input variables mentioned in the bound/body.
            std::vector<z3::expr> model_vars;
            std::unordered_set<std::string_view> names;
            collect_pred_names(bound_pred, names);
            for (const auto& name : names)
            {
                if (auto it = lower_ctx_.int_vars.find(name); it != lower_ctx_.int_vars.end())
                {
                    model_vars.push_back(it->second);
                }
                else if (auto it2 = lower_ctx_.bool_vars.find(name);
                         it2 != lower_ctx_.bool_vars.end())
                {
                    model_vars.push_back(it2->second);
                }
            }
            add_model_note(d, model_vars);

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
        }

        solver_.pop();
        (void)sig;
    }

    std::optional<FunctionSig> current_function_;

    // Fresh-name counter for call-result symbols created during post-state
    // inheritance. Kept per-Verifier so names never collide across calls.
    std::size_t call_result_counter_ = 0;

    // Fresh-name counter for call-site snapshot constants. Kept per-Verifier so
    // distinct call-site snapshot re-lowerings never alias the same Z3 constant.
    std::size_t snapshot_counter_ = 0;
};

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
    // Surface the (non-fatal) Note diagnostics to the caller so the CLI can
    // render them while still exiting 0.
    if (out_notes != nullptr)
    {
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
