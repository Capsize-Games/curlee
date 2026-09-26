// SPDX-License-Identifier: MIT
#include <cassert>
#include <charconv>
#include <cstdint>
#include <curlee/parser/ast.h>
#include <curlee/types/type_check.h>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace curlee::types
{
namespace
{

using curlee::diag::Diagnostic;
using curlee::diag::Severity;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::AssignStmt;
using curlee::parser::BinaryExpr;
using curlee::parser::BlockStmt;
using curlee::parser::BreakStmt;
using curlee::parser::CallExpr;
using curlee::parser::ContinueStmt;
using curlee::parser::Expr;
using curlee::parser::ExprStmt;
using curlee::parser::FloatExpr;
using curlee::parser::Function;
using curlee::parser::GroupExpr;
using curlee::parser::GhostLetStmt;
using curlee::parser::IfStmt;
using curlee::parser::IndexAssignStmt;
using curlee::parser::IndexExpr;
using curlee::parser::LetStmt;
using curlee::parser::MatchStmt;
using curlee::parser::AddrOfExpr;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::parser::ReturnStmt;
using curlee::parser::RuntimePhysReadExpr;
using curlee::parser::RuntimePhysWriteExpr;
using curlee::parser::ScopedNameExpr;
using curlee::parser::Stmt;
using curlee::parser::StructLiteralExpr;
using curlee::parser::PhysReadExpr;
using curlee::parser::PhysWriteExpr;
using curlee::parser::PortIOExpr;
using curlee::parser::RefArgExpr;
using curlee::parser::UnaryExpr;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;
using curlee::source::Span;

static std::string join_path(const std::vector<std::string_view>& parts)
{
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        out += std::string(parts[i]);
        if (i + 1 < parts.size())
        {
            out += '.';
        }
    }
    return out;
} // GCOVR_EXCL_LINE

// True for the unsigned fixed-width integer types that implicitly widen to Int
// in binary-operator contexts (issue #274): U8/U16/U32. U64 is excluded —
// widening a 64-bit unsigned value to Int is not value-preserving (out of
// scope for the MVP; see the issue).
static bool is_widening_unsigned(TypeKind kind)
{
    return kind == TypeKind::U8 || kind == TypeKind::U16 || kind == TypeKind::U32;
}

// True when a value of kind `from` may stand in for a `to`-typed position
// without an explicit conversion: `from` is U8/U16/U32 and `to` is Int. This
// is the SAME widening `is_widening_unsigned` already grants binary
// operators, extended to `let`, assignment, argument passing, return and
// array-index positions — every position a value can occupy without itself
// being an operator operand. U64 never widens (is_widening_unsigned already
// excludes it), so a `U64` value in any of these positions is still a hard
// type mismatch.
static bool widens_to_int(TypeKind from, TypeKind to)
{
    return to == TypeKind::Int && is_widening_unsigned(from);
}

// True if an expression is a plain Int literal, unwrapping grouping parens
// (`32` or `(32)`). Used by the bitwise literal-adaptation rule: an Int
// literal operand adapts to the unsigned width of the other operand, mirroring
// how `port_outb(0x3F8, 0x48)` accepts an Int literal today (issue #274).
static bool is_int_literal_expr(const Expr& e)
{
    if (std::get_if<curlee::parser::IntExpr>(&e.node) != nullptr)
    {
        return true;
    }
    if (const auto* group = std::get_if<curlee::parser::GroupExpr>(&e.node);
        group != nullptr && group->inner != nullptr)
    {
        return is_int_literal_expr(*group->inner);
    }
    return false;
}

// The underlying IntExpr of a plain Int literal, unwrapping grouping parens
// (`32` or `(32)`), or nullptr when the expression is not such a literal.
// Used by the U64 literal-adaptation rule (issue #277).
static const curlee::parser::IntExpr* plain_int_literal(const Expr& e)
{
    if (const auto* lit = std::get_if<curlee::parser::IntExpr>(&e.node); lit != nullptr)
    {
        return lit;
    }
    if (const auto* group = std::get_if<curlee::parser::GroupExpr>(&e.node);
        group != nullptr && group->inner != nullptr)
    {
        return plain_int_literal(*group->inner);
    }
    return nullptr;
}

// True if the expression is a negated Int literal (`-32` or `-(32)`). Such an
// initializer has a compile-time-known NEGATIVE value, which is never
// value-preserving when widening Int -> U64 (issue #277).
static bool is_negated_int_literal_expr(const Expr& e)
{
    const auto* un = std::get_if<curlee::parser::UnaryExpr>(&e.node);
    if (un == nullptr || un->op != curlee::lexer::TokenKind::Minus || un->rhs == nullptr)
    {
        return false;
    }
    return plain_int_literal(*un->rhs) != nullptr;
}

// Issue #277: parse a plain Int literal lexeme (decimal or 0x-hex, with
// optional '_' separators) into its numeric magnitude. Returns std::nullopt
// when the lexeme is not a valid literal or overflows uint64_t.
static std::optional<std::uint64_t> parse_int_literal_value(std::string_view lexeme)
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

// Result of the Int -> U64 widening gate (issue #277) for a binding position
// (`let` initializer or struct-literal field).
struct U64WidenCheck
{
    // Whether the Int -> U64 widening is accepted for this initializer.
    bool ok = false;
    // True when the initializer is a compile-time-known literal (plain or
    // negated) whose VALUE is what rejected the widening — distinguishes the
    // out-of-range diagnostic from a plain type mismatch.
    bool is_literal = false;
};

// Issue #277: can an Int-typed initializer construct a U64 value? Int -> U64
// widening is allowed when the value is (or can be) value-preserving: a
// compile-time-known literal must satisfy 0 <= v < 2^32 — all joeos physical
// addresses are 32-bit, and the MVP models U64 as its Int value with no
// wraparound, so a larger literal is a hard error rather than a silent
// truncation. Non-literal Int initializers widen unconditionally (their value
// is not known at compile time; the program is responsible for staying in the
// supported range).
static U64WidenCheck u64_widening_from_int(const Type& declared, const Type& init,
                                           const Expr& value)
{
    if (declared.kind != TypeKind::U64 || init.kind != TypeKind::Int)
    {
        return {};
    }
    constexpr std::uint64_t kMaxU64Widen = (std::uint64_t{1} << 32); // 2^32
    if (const auto* lit = plain_int_literal(value); lit != nullptr)
    {
        const auto magnitude = parse_int_literal_value(lit->lexeme);
        return U64WidenCheck{.ok = magnitude.has_value() && *magnitude < kMaxU64Widen,
                             .is_literal = true};
    }
    if (is_negated_int_literal_expr(value))
    {
        return U64WidenCheck{.ok = false, .is_literal = true};
    }
    return U64WidenCheck{.ok = true};
}

// True if the expression is a fixed-size array repeat literal `[v; N]` whose
// repeat value is a plain Int literal (parentheses unwrapped), e.g. `[0; 8]`.
// Used by the Int-literal -> unsigned element adaptation for array lets
// (mirrors the port_outb/Phys.write unsigned-literal rule, issue #278).
static bool is_array_repeat_int_literal(const Expr& e)
{
    const auto* arr = std::get_if<curlee::parser::ArrayLiteralExpr>(&e.node);
    if (arr == nullptr || arr->value == nullptr)
    {
        return false;
    }
    return plain_int_literal(*arr->value) != nullptr;
}

// The list-literal counterpart of is_array_repeat_int_literal: true if
// every element of `[e0, e1, ..., eN]` is a plain Int literal, e.g.
// `[0, 1, 2]`. Used by the same Int-literal -> unsigned element
// adaptation, extended to the list form (this ticket).
static bool is_array_list_int_literals(const Expr& e)
{
    const auto* arr = std::get_if<curlee::parser::ArrayLiteralExpr>(&e.node);
    if (arr == nullptr || !arr->is_list || arr->list_elements.empty())
    {
        return false;
    }
    for (const auto& el : arr->list_elements)
    {
        if (plain_int_literal(el) == nullptr)
        {
            return false;
        }
    }
    return true;
}

// True if a lexeme is a plain compile-time integer literal: decimal digits,
// hex (0x...) form, with optional underscore separators. Used for phys()
// addresses and port I/O ports (both must be constants).
static bool is_constant_int_literal(std::string_view lexeme)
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

static bool is_reserved_builtin_name(std::string_view name)
{
    static const std::unordered_set<std::string_view> reserved = {
        "print",           "__read_line",      "__tty_clear",      "__fs_read_text",
        "__fs_write_text", "__tty_write_at",   "__tty_flush",      "__rng_next_int",
        "__vec_new_int",   "__vec_len_int",    "__vec_push_int",   "__vec_get_int",
        "__vec_set_int",   "__vec_new_bool",   "__vec_len_bool",   "__vec_push_bool",
        "__vec_get_bool",  "__vec_set_bool",   "__set_new_int",    "__set_has_int",
        "__set_insert_int",
        "port_inb",        "port_outb",        "port_inw",
        "port_outw",       "port_inl",         "port_outl",
        "phys_read_u8",    "phys_read_u16",    "phys_read_u32",
        "phys_read_u64",   "phys_write_u8",    "phys_write_u16",
        "phys_write_u32",  "phys_write_u64",
        "addr_of",
    }; // GCOVR_EXCL_LINE
    return reserved.contains(name);
}

static bool collect_member_chain(const Expr& expr, std::vector<std::string_view>& out)
{
    if (const auto* name = std::get_if<NameExpr>(&expr.node))
    {
        out.push_back(name->name);
        return true;
    }

    if (const auto* mem = std::get_if<MemberExpr>(&expr.node))
    {
        if (mem->base == nullptr)
        {
            return false;
        }
        if (!collect_member_chain(*mem->base, out))
        {
            return false;
        }
        out.push_back(mem->member);
        return true;
    }

    return false;
}

struct Scope
{
    std::unordered_map<std::string_view, Type> vars;

    // Names in this scope that are not assignable: parameters and ghost
    // snapshot bindings. Parameters cannot be reassigned because call-site
    // ensures inheritance assumes a callee's parameters keep their entry
    // values (post_ctx binds callee param names to the caller's argument
    // expressions); ghost snapshots freeze a pre-state value and must never
    // be mutated. Assignment targets are therefore limited to local `let`
    // bindings (MVP semantics, documented in docs/loop-contracts.md).
    std::unordered_set<std::string_view> read_only;
};

class Checker
{
  public:
    [[nodiscard]] TypeCheckResult run(const curlee::parser::Program& program)
    {
        imported_module_keys_.clear();
        imported_module_aliases_.clear();
        for (const auto& imp : program.imports)
        {
            const std::string key = join_path(imp.path);
            imported_module_keys_.insert(key);
            if (imp.alias.has_value())
            {
                imported_module_aliases_.emplace(*imp.alias, key);
            }
        }

        collect_structs_and_enums(program);

        // Module-level mutable state (issue #287): validate each `static`
        // declaration and record its type so function bodies can read/assign it.
        collect_globals(program);

        // Builtins (compiler/runtime-provided).
        {
            FunctionType print_sig;
            // Minimal MVP: print supports the core scalar types.
            // (We model this as a pseudo-overload in the checker; the emitter enforces arity.)
            // Note: verification currently ignores builtins and does not attempt to lower them.
            print_sig.result = Type{.kind = TypeKind::Unit};
            // Placeholder; per-call validation happens in CallExpr checking.
            print_sig.params.push_back(Type{.kind = TypeKind::Unit});
            functions_.emplace("print", print_sig);
        }

        // Collect function signatures first.
        for (const auto& f : program.functions)
        {
            if (is_reserved_builtin_name(f.name))
            {
                error_at(f.span, "cannot declare builtin function '" + std::string(f.name) +
                                     "'");
                continue;
            }
            auto sig = function_signature(f);
            if (!sig.has_value())
            {
                continue;
            }
            functions_.emplace(f.name, *sig);
            function_bodies_.emplace(f.name, &f);
        }

        for (const auto& f : program.functions)
        {
            check_function(f);
        }

        if (!diags_.empty())
        {
            return diags_;
        }
        return info_;
    }

  private:
    std::unordered_map<std::string_view, FunctionType> functions_;
    // Ref-array aliasing (Rule B below): each function's AST, keyed by
    // name, so a call site can inspect the CALLEE's own body
    // without re-checking it. Populated in the same signature-collection
    // pass as `functions_`, so it is complete before any body is checked
    // regardless of declaration order.
    std::unordered_map<std::string_view, const Function*> function_bodies_;
    // Memoized result of collect_direct_array_names() over a function's
    // whole body, keyed by function name. A pure syntactic property of the
    // AST (not of check order), so it is safe to fill in lazily and reuse.
    std::unordered_map<std::string_view, std::unordered_set<std::string_view>>
        direct_global_refs_cache_;
    // Module-level mutable state (issue #287): name -> declared type. Populated
    // before function bodies are checked so reads/assignments resolve; the
    // resolver already reports duplicate names in the root scope.
    std::unordered_map<std::string_view, Type> globals_;
    // Names of `globals_` array entries that are immutable: declared
    // `ingest("…")` (issue #306 track 1 / #311, the resolver's ingestion
    // pass is the array's only writer, running once before verification)
    // or `const` (this ticket, the parser/type checker are the only
    // "writer" — the declaration's own initializer). An IndexAssignStmt
    // targeting one of these is rejected here rather than left to
    // silently mutate compile-time-known data the verifier's range facts
    // assume is fixed.
    std::unordered_set<std::string_view> immutable_globals_;
    std::unordered_set<std::string> imported_module_keys_;
    std::unordered_map<std::string_view, std::string> imported_module_aliases_;
    std::vector<Scope> scopes_;
    std::vector<Diagnostic> diags_;
    TypeInfo info_;
    int unsafe_depth_ = 0;
    // Spans of expressions that are floating-point comparisons (F64 >= F64 =>
    // Bool, issue #305), recorded at the comparison and consulted by
    // consumes_float_bool at every position that would consume such a Bool.
    // Keyed by span (not node id) because the consuming site sees a different
    // node than the comparison itself (a group/parenthesised condition).
    std::set<std::pair<std::size_t, std::size_t>> float_bool_spans_;

    struct StructInfo
    {
        std::unordered_map<std::string_view, Type> fields;
    };

    struct EnumInfo
    {
        struct VariantInfo
        {
            std::optional<Type> payload;
        };
        std::unordered_map<std::string_view, VariantInfo> variants;
        std::vector<std::string_view> variant_order;
    };

    std::unordered_map<std::string_view, StructInfo> structs_;
    std::unordered_map<std::string_view, EnumInfo> enums_;

    void collect_structs_and_enums(const curlee::parser::Program& program)
    {
        // First pass: collect names to allow forward references.
        for (const auto& s : program.structs)
        {
            // Note: enums_ is empty during this first structs-only pass.
            if (structs_.contains(s.name))
            {
                error_at(s.span, "duplicate type name '" + std::string(s.name) + "'");
                continue;
            }
            structs_.emplace(s.name, StructInfo{});
        }

        for (const auto& e : program.enums)
        {
            if (structs_.contains(e.name) || enums_.contains(e.name))
            {
                error_at(e.span, "duplicate type name '" + std::string(e.name) + "'");
                continue;
            }
            enums_.emplace(e.name, EnumInfo{}); // GCOVR_EXCL_LINE
        }

        // Second pass: resolve field/variant types.
        for (const auto& s : program.structs)
        {
            auto it = structs_.find(s.name);
            if (it == structs_.end()) // GCOVR_EXCL_LINE
            {
                continue; // GCOVR_EXCL_LINE
            }

            StructInfo info;
            for (const auto& field : s.fields)
            {
                if (field.type.is_array())
                {
                    error_at(field.type.span, "array types are only supported as local 'let' "
                                              "bindings in the MVP (not as struct fields)");
                    continue;
                }
                auto ft = type_from_ast(field.type);
                if (!ft.has_value())
                {
                    continue;
                }
                info.fields.emplace(field.name, *ft);
            }
            it->second = std::move(info);
        }

        for (const auto& e : program.enums)
        {
            auto it = enums_.find(e.name);
            if (it == enums_.end())
            {
                continue;
            }

            EnumInfo info;
            for (const auto& v : e.variants)
            {
                EnumInfo::VariantInfo vi;
                if (v.payload.has_value())
                {
                    if (v.payload->is_array())
                    {
                        error_at(v.payload->span, "array types are only supported as local "
                                                  "'let' bindings in the MVP (not as enum "
                                                  "variant payloads)");
                        continue;
                    }
                    auto pt = type_from_ast(*v.payload);
                    if (pt.has_value())
                    {
                        vi.payload = *pt;
                    }
                }
                info.variants.emplace(v.name, std::move(vi));
                info.variant_order.push_back(v.name);
            }
            it->second = std::move(info);
        }
    }

    // True if the initializer expression is a compile-time constant suitable
    // for a C file-scope `static` initializer: a plain Int literal (decimal or
    // hex, parentheses unwrapped), a negated Int literal (`-1`), or a Bool
    // literal. Arrays additionally require the `[v; N]` repeat form with a
    // constant repeat value (checked by the caller).
    static bool is_constant_static_initializer(const Expr& e)
    {
        if (plain_int_literal(e) != nullptr || is_negated_int_literal_expr(e))
        {
            return true;
        }
        if (std::get_if<curlee::parser::BoolExpr>(&e.node) != nullptr)
        {
            return true;
        }
        return false;
    }

    // True if every element of a `const` array's list literal is a
    // compile-time constant (is_constant_static_initializer's own scope:
    // a plain/negated Int literal or a Bool literal — a `--define`/`const`
    // reference already folded to one of those by the parser). Reports a
    // span-precise error naming the offending element and returns false
    // otherwise, so the caller can `continue` past this declaration.
    bool const_array_list_elements_ok(const ArrayLiteralExpr& arr,
                                      std::string_view name)
    {
        for (const auto& el : arr.list_elements)
        {
            if (!is_constant_static_initializer(el))
            {
                error_at(el.span, "const array '" + std::string(name) +
                                      "': every element must be a compile-time "
                                      "constant");
                return false;
            }
        }
        return true;
    }

    // Collect and validate module-level `static` declarations (issue #287).
    // MVP types are the storable scalars (Int/Bool/U8/U16/U32/U64) and
    // fixed-size arrays `[T; N]`; the initializer must be a compile-time
    // literal (C `static` initializers are constant expressions). Reads and
    // assignments from function bodies resolve through lookup_var/
    // lookup_assignable_var, which consult globals_ after the lexical scopes.
    void collect_globals(const curlee::parser::Program& program)
    {
        // Function names for collision defense (functions_ is not populated
        // until after collect_globals runs, so scan the AST directly).
        std::unordered_set<std::string_view> fn_names;
        for (const auto& f : program.functions)
        {
            fn_names.insert(f.name);
        }

        for (const auto& g : program.statics)
        {
            if (globals_.contains(g.name))
            {
                error_at(g.span, "duplicate static variable '" + std::string(g.name) + "'");
                continue;
            }
            if (fn_names.contains(g.name))
            {
                // Defense in depth: the resolver reports the root-scope
                // collision; keep the type checker self-contained too.
                error_at(g.span,
                         "static variable '" + std::string(g.name) +
                             "' conflicts with a function of the same name");
                continue;
            }
            if (is_reserved_builtin_name(g.name))
            {
                error_at(g.span, "cannot declare static variable with builtin name '" +
                                     std::string(g.name) + "'");
                continue;
            }

            auto declared = type_from_ast(g.type);
            if (!declared.has_value())
            {
                continue;
            }

            // Gate the supported kinds: storable scalars + fixed-size arrays.
            const TypeKind kind = declared->kind;
            const bool scalar = kind == TypeKind::Int || kind == TypeKind::Bool ||
                                is_phys_element_kind(kind);
            if (kind != TypeKind::Array && !scalar)
            {
                error_at(g.span,
                         "module-level static variables support only scalar (Int/Bool/U8/U16/"
                         "U32/U64) and fixed-size array ([T; N]) types in the MVP");
                continue;
            }

            if (kind == TypeKind::Array)
            {
                // The initializer must be a repeat literal, an `ingest(...)`,
                // or (this ticket) a list literal `[e0, e1, ...]`; count/
                // length matching happens below either way. A `const` array's
                // list literal additionally requires every element to be a
                // compile-time constant (a `let` array's may be arbitrary
                // expressions; this is what "elements must be constant in
                // const" means in practice).
                const auto* arr = std::get_if<ArrayLiteralExpr>(&g.value.node);
                const bool has_shape =
                    arr != nullptr &&
                    (arr->value != nullptr || arr->is_ingest || arr->is_list);
                if (!has_shape)
                {
                    error_at(g.value.span,
                            "static array '" + std::string(g.name) +
                                "': initializer must be an array repeat "
                                "literal [v; N], ingest(...), or a list "
                                "literal [e0, e1, ...]");
                    continue;
                }
                if (g.is_const && arr->is_list &&
                    !const_array_list_elements_ok(*arr, g.name))
                {
                    continue;
                }
            }
            else if (!is_constant_static_initializer(g.value))
            {
                error_at(g.value.span, "static '" + std::string(g.name) +
                                           "': initializer must be a compile-time "
                                           "literal (Int, Bool, or [v; N] repeat)");
                continue;
            }

            auto init = check_expr(g.value);
            if (!init.has_value())
            {
                continue;
            }

            // Match the initializer against the declared type with the same
            // adaptation rules as `let` bindings: array length/element matching
            // with the Int-literal -> unsigned element adaptation, and
            // Int -> U64 widening for U64 statics. An unsigned SCALAR static
            // (U8/U16/U32) rejects an Int-literal initializer exactly like an
            // unsigned `let` does (`let x: U8 = 0;` is rejected; unsigned
            // values come from unsigned sources, and static initializers must
            // be literals — so only U64 (widening) and unsigned arrays
            // (repeat-literal adaptation) are initializable from literals).
            if (*init != *declared)
            {
                if (declared->kind == TypeKind::Array || init->kind == TypeKind::Array)
                {
                    const bool len_ok = init->kind == TypeKind::Array &&
                                        declared->array_len == init->array_len;
                    // See the `let` binding's own version of this check for
                    // why the element NAME (not just element_kind) must
                    // match for a struct element.
                    const bool same_elem_kind =
                        init->kind == TypeKind::Array &&
                        *declared->element_kind == *init->element_kind;
                    const bool same_struct_name =
                        *declared->element_kind != TypeKind::Struct ||
                        declared->element_name == init->element_name;
                    const bool elem_ok = same_elem_kind && same_struct_name;
                    const bool literal_adapt =
                        init->kind == TypeKind::Array && init->element_kind == TypeKind::Int &&
                        is_phys_element_kind(*declared->element_kind) &&
                        (is_array_repeat_int_literal(g.value) ||
                         is_array_list_int_literals(g.value));
                    if (!len_ok || (!elem_ok && !literal_adapt))
                    {
                        error_at(g.span, "array type mismatch in static: expected " +
                                             to_display_string(*declared) + ", got " +
                                             to_display_string(*init));
                        continue;
                    }
                    // Exact match or the repeat-literal adaptation: register the
                    // global below (no `continue` — the binding is valid).
                }
                else
                {
                    const auto widen = u64_widening_from_int(*declared, *init, g.value);
                    if (widen.ok)
                    {
                        // Int -> U64 widening: value-preserving construction
                        // (issue #277), mirrors the `let` rule.
                    }
                    else if (widen.is_literal)
                    {
                        error_at(g.span, "U64 out of range: Int -> U64 widening requires "
                                         "0 <= value < 2^32 (4294967296)");
                        continue;
                    }
                    else
                    {
                        error_at(g.span, "type mismatch in static: expected " +
                                             std::string(to_string(*declared)) + ", got " +
                                             std::string(to_string(*init)));
                        continue;
                    }
                }
            }

            globals_.emplace(g.name, *declared);
            if (kind == TypeKind::Array)
            {
                const auto* arr = std::get_if<ArrayLiteralExpr>(&g.value.node);
                if ((arr != nullptr && arr->is_ingest) || g.is_const)
                {
                    immutable_globals_.insert(g.name);
                }
            }
        }
    }

    static bool is_python_ffi_call(const Expr& callee)
    {
        const auto* member = std::get_if<MemberExpr>(&callee.node);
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

    void push_scope() { scopes_.push_back(Scope{}); }
    void pop_scope() { scopes_.pop_back(); }

    [[nodiscard]] std::optional<Type> lookup_var(std::string_view name) const
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            if (auto found = it->vars.find(name); found != it->vars.end())
            {
                return found->second;
            }
        }
        // Module-level mutable state is visible from every function body
        // (issue #287): consult globals after the lexical scopes so a local
        // `let` can shadow a static.
        if (auto it = globals_.find(name); it != globals_.end())
        {
            return it->second;
        }
        return std::nullopt;
    }

    void declare_var(std::string_view name, Type t, bool read_only = false)
    {
        if (scopes_.empty()) // GCOVR_EXCL_LINE
        {
            push_scope(); // GCOVR_EXCL_LINE
        }
        scopes_.back().vars[name] = t;
        if (read_only)
        {
            scopes_.back().read_only.insert(name);
        }
    }

    // Resolve the type of a name for an assignment target, along with whether
    // the binding is assignable. Returns std::nullopt when the name is not a
    // variable (or is a function name).
    [[nodiscard]] std::optional<std::pair<Type, bool>>
    lookup_assignable_var(std::string_view name) const
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            if (auto found = it->vars.find(name); found != it->vars.end())
            {
                return std::make_pair(found->second, !it->read_only.contains(name));
            }
        }
        // Module-level mutable state is assignable from any function body
        // (issue #287); a local `let` shadowing a static takes precedence.
        if (auto it = globals_.find(name); it != globals_.end())
        {
            return std::make_pair(it->second, /*assignable=*/true);
        }
        return std::nullopt;
    }

    void error_at(Span span, std::string message)
    {
        Diagnostic d;
        d.severity = Severity::Error;
        d.message = std::move(message);
        d.span = span;
        diags_.push_back(std::move(d));
    }

    [[nodiscard]] bool has_capability_value(std::string_view cap_name) const
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            for (const auto& [var_name, t] : it->vars)
            {
                (void)var_name;
                if (t.kind == TypeKind::Capability && t.name == cap_name)
                {
                    return true;
                }
            }
        }
        return false;
    }

    void require_capability(std::string_view cap_name, Span use_span)
    {
        info_.required_capabilities.push_back(
            curlee::types::TypeInfo::RequiredCapability{.name = cap_name, .span = use_span});

        if (!has_capability_value(cap_name))
        {
            error_at(use_span, "missing capability value '" + std::string(cap_name) +
                                   "' (add a parameter of type cap " + std::string(cap_name) + ")");
        }
    }

    // True when every field of `struct_name` is a type an array element (and
    // its verifier field-tracking, see checker.cpp) can model: Int, Bool, or
    // an unsigned fixed-width kind. A struct with a float, array, or nested
    // struct field is out of scope for an array element (a struct's fields
    // can be any storable type as a plain value; this is stricter, only for
    // `[StructName; N]`).
    [[nodiscard]] bool struct_ok_as_array_element(
        std::string_view struct_name) const
    {
        const auto it = structs_.find(struct_name);
        if (it == structs_.end()) // GCOVR_EXCL_LINE
        {
            return false; // GCOVR_EXCL_LINE
        }
        for (const auto& [field_name, field_type] : it->second.fields)
        {
            const bool ok = field_type.kind == TypeKind::Int ||
                            field_type.kind == TypeKind::Bool ||
                            is_phys_element_kind(field_type.kind);
            if (!ok)
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] std::optional<Type> type_from_ast(const curlee::parser::TypeName& name)
    {
        // Fixed-size array type `[T; N]` (issue #278): T must be a storable
        // core element type and N a compile-time positive literal.
        if (name.is_array())
        {
            const auto elem = core_type_from_name(name.name);
            if (elem.has_value() && is_float_kind(elem->kind))
            {
                error_at(name.span, "array element type '" + std::string(name.name) +
                                        "' is not supported (float arrays are out of scope)");
                return std::nullopt;
            }

            TypeKind elem_kind;
            if (elem.has_value() && is_array_element_kind(elem->kind))
            {
                elem_kind = elem->kind;
            }
            else if (!elem.has_value() && structs_.contains(name.name))
            {
                if (!struct_ok_as_array_element(name.name))
                {
                    error_at(name.span, "struct '" + std::string(name.name) +
                                            "' has a field type that is not "
                                            "supported as an array element "
                                            "(expected Int, Bool, U8, U16, U32 "
                                            "or U64 fields)");
                    return std::nullopt;
                }
                elem_kind = TypeKind::Struct;
            }
            else
            {
                error_at(name.span, "array element type '" + std::string(name.name) +
                                        "' is not supported (expected Int, U8, "
                                        "U16, U32, U64 or a struct with only "
                                        "those field types)");
                return std::nullopt;
            }

            const auto len = parse_int_literal_value(*name.array_len);
            if (!len.has_value() || *len == 0)
            {
                error_at(name.span, "array length must be a positive integer literal");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Array,
                        .name = {},
                        .element_kind = elem_kind,
                        .element_name = name.name,
                        .array_len = *len,
                        .is_ref = name.is_ref,
                        .is_mut = name.is_mut};
        }

        // MVP: capability types are introduced by the explicit `cap <name>` syntax.
        if (name.is_capability)
        {
            return Type{.kind = TypeKind::Capability, .name = name.name};
        }

        // Physical memory pointer type: `Phys<U8|U16|U32|U64>`.
        if (name.name == "Phys")
        {
            if (!name.type_arg.has_value())
            {
                error_at(name.span, "Phys requires an element type argument (Phys<U8|U16|U32|U64>)");
                return std::nullopt;
            }
            const std::string_view elem = *name.type_arg;
            const auto elem_kind = phys_element_kind_from_name(elem);
            if (!elem_kind.has_value())
            {
                error_at(name.span, "unsupported Phys element kind '" + std::string(elem) +
                                        "' (expected U8, U16, U32 or U64)");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Phys, .name = "Phys", .element_kind = *elem_kind,
                        .element_name = elem};
        }

        const auto t = core_type_from_name(name.name);
        if (!t.has_value())
        {
            if (structs_.contains(name.name))
            {
                return Type{.kind = TypeKind::Struct, .name = name.name};
            }
            if (enums_.contains(name.name))
            {
                return Type{.kind = TypeKind::Enum, .name = name.name};
            }

            error_at(name.span, "unknown type '" + std::string(name.name) + "'");
            return std::nullopt;
        }
        return *t;
    }

    [[nodiscard]] std::optional<FunctionType> function_signature(const Function& f)
    {
        if (!f.return_type.has_value())
        {
            error_at(f.span,
                     "missing return type annotation for function '" + std::string(f.name) + "'");
            return std::nullopt;
        }

        // Arrays are freestanding-local bindings only in the MVP: they cannot
        // cross function boundaries (no slices/borrows yet; issue #278).
        if (f.return_type->is_array())
        {
            error_at(f.return_type->span, "array types are only supported as local 'let' "
                                          "bindings in the MVP (not as return types)");
            return std::nullopt;
        }

        auto ret = type_from_ast(*f.return_type);
        if (!ret.has_value())
        {
            return std::nullopt;
        }

        FunctionType sig;
        sig.result = *ret;

        for (const auto& p : f.params)
        {
            // Arrays may cross a function boundary only by reference
            // (this ticket): `&[T; N]` / `&mut [T; N]`. An array parameter
            // without `&`/`&mut` is still rejected, matching the pre-existing
            // by-value restriction (no slices/borrows/copies).
            if (p.type.is_array() && !p.type.is_ref)
            {
                error_at(p.type.span,
                        "array types are only supported as local 'let' "
                        "bindings or by-reference parameters "
                        "('&[T; N]' / '&mut [T; N]') in the MVP");
                return std::nullopt;
            }
            auto pt = type_from_ast(p.type);
            if (!pt.has_value())
            {
                return std::nullopt;
            }
            sig.params.push_back(*pt);
        }

        return sig;
    }

    void check_function(const Function& f)
    {
        auto it = functions_.find(f.name);
        if (it == functions_.end())
        {
            return;
        }

        push_scope();
        for (std::size_t i = 0; i < f.params.size(); ++i)
        {
            // Parameters are read-only (not assignable): call-site ensures
            // inheritance assumes callee parameters keep their entry values.
            declare_var(f.params[i].name, it->second.params[i], /*read_only=*/true);
        }

        // Contract-block ghost snapshots are declared (and their initializers
        // type-checked) before the body so that `ensures` clauses referencing
        // the snapshot names type-check against them. The snapshot bindings are
        // verification-only and never reach codegen.
        for (const auto& g : f.ghost_lets)
        {
            check_stmt_node(g, f.span, it->second.result);
        }

        for (const auto& s : f.body.stmts)
        {
            check_stmt(s, it->second.result);
        }

        pop_scope();
    }

    void check_stmt(const Stmt& s, Type expected_return)
    {
        std::visit([&](const auto& node) { check_stmt_node(node, s.span, expected_return); },
                   s.node);
    }

    void check_stmt_node(const LetStmt& s, Span stmt_span, Type)
    {
        auto declared = type_from_ast(s.type);
        if (!declared.has_value())
        {
            return;
        }

        // Mirror resolver semantics: declare before checking initializer.
        declare_var(s.name, *declared);

        // The annotation contextually types a float literal initializer.
        auto init = check_expr(s.value, *declared);
        if (!init.has_value())
        {
            return;
        }

        // After the initializer is checked, so a float comparison inside it has
        // been recorded: a Bool binding may not consume one yet (issue #305).
        if (declared->kind == TypeKind::Bool)
        {
            reject_float_bool_position(s.value);
        }

        if (*init != *declared)
        {
            // Fixed-size arrays: the length must match exactly and the element
            // type must match, with one adaptation — an Int LITERAL repeat
            // value (`[0; 16]`) adapts to an unsigned element width (U8/U16/
            // U32/U64), mirroring the port_outb / Phys.write unsigned-literal
            // rule. This is what makes `let rx: [U8; 16] = [0; 16];` (the
            // virtio_net.c rx_buf_state pattern) expressible.
            if (declared->kind == TypeKind::Array || init->kind == TypeKind::Array)
            {
                const bool len_ok = init->kind == TypeKind::Array &&
                                    declared->array_len == init->array_len;
                // Element-kind equality alone is not enough for a struct
                // element: every struct shares TypeKind::Struct, so a
                // mismatched struct NAME of the same shape (e.g. `[Other;
                // N]` for a `[Tile; N]` binding) must still be rejected.
                const bool same_elem_kind =
                    init->kind == TypeKind::Array &&
                    *declared->element_kind == *init->element_kind;
                const bool same_struct_name =
                    *declared->element_kind != TypeKind::Struct ||
                    declared->element_name == init->element_name;
                const bool elem_ok = same_elem_kind && same_struct_name;
                const bool literal_adapt =
                    init->kind == TypeKind::Array &&
                    init->element_kind == TypeKind::Int &&
                    is_phys_element_kind(*declared->element_kind) &&
                    (is_array_repeat_int_literal(s.value) ||
                     is_array_list_int_literals(s.value));
                if (!len_ok || (!elem_ok && !literal_adapt))
                {
                    error_at(stmt_span, "array type mismatch in let: expected " +
                                            to_display_string(*declared) + ", got " +
                                            to_display_string(*init));
                }
                return;
            }

            // U8/U16/U32 widen implicitly to Int in a `let` (this ticket):
            // `let v: Int = t[2];` on a `[U8; N]` element is accepted with no
            // conversion call, mirroring arithmetic's existing widening.
            if (widens_to_int(init->kind, declared->kind))
            {
                return;
            }

            const auto widen = u64_widening_from_int(*declared, *init, s.value);
            if (widen.ok)
            {
                // Int -> U64 widening (issue #277): value-preserving
                // construction of a U64 (e.g. a 32-bit physical address) from
                // an Int, or U64 literal adaptation.
            }
            else if (widen.is_literal)
            {
                error_at(stmt_span, "U64 out of range: Int -> U64 widening requires "
                                    "0 <= value < 2^32 (4294967296)");
            }
            else
            {
                error_at(stmt_span, "type mismatch in let: expected " +
                                        std::string(to_string(*declared)) + ", got " +
                                        std::string(to_string(*init)));
            }
        }
    }

    void check_stmt_node(const GhostLetStmt& s, Span stmt_span, Type)
    {
        // Ghost snapshots are type-checked like ordinary lets: the snapshot name
        // is declared with the annotated type (or inferred from the initializer
        // when omitted) and the initializer is checked for a matching type. The
        // binding is verification-only (the emitter rejects it in emitted
        // bodies), but type errors in ghost bindings must still be caught here.
        //
        // Fixed-size arrays are freestanding-local `let` bindings only in the
        // MVP (issue #278): a ghost snapshot of an array is meaningless because
        // predicates cannot reference array elements, so reject it here rather
        // than let a phantom array binding leak into contract checking.
        if (s.type.has_value() && s.type->is_array())
        {
            error_at(stmt_span, "array types are only supported as local 'let' "
                                "bindings in the MVP (not as ghost snapshots)");
            return;
        }

        std::optional<Type> declared;
        if (s.type.has_value())
        {
            declared = type_from_ast(*s.type);
            if (!declared.has_value())
            {
                return;
            }
        }

        // The annotation (when present) contextually types a float literal
        // initializer (issue #305 §5.2), exactly like an ordinary `let`.
        auto init = check_expr(s.value, declared);
        if (!init.has_value())
        {
            return;
        }

        if (declared.has_value())
        {
            if (*init != *declared)
            {
                const auto widen = u64_widening_from_int(*declared, *init, s.value);
                if (widen.ok)
                {
                    // Int -> U64 widening (issue #277): mirrors the `let` rule.
                }
                else if (widen.is_literal)
                {
                    error_at(stmt_span, "U64 out of range: Int -> U64 widening requires "
                                        "0 <= value < 2^32 (4294967296)");
                }
                else
                {
                    error_at(stmt_span, "type mismatch in ghost let: expected " +
                                            std::string(to_string(*declared)) + ", got " +
                                            std::string(to_string(*init)));
                }
            }
            // Ghost snapshots freeze a pre-state value; they are read-only.
            declare_var(s.name, *declared, /*read_only=*/true);
        }
        else
        {
            // Infer the snapshot type from the initializer.
            declare_var(s.name, *init, /*read_only=*/true);
        }
    }

    void check_stmt_node(const AssignStmt& s, Span stmt_span, Type)
    {
        // Assignment target must be an existing, assignable local binding.
        const auto target = lookup_assignable_var(s.name);
        if (!target.has_value())
        {
            if (functions_.find(s.name) != functions_.end())
            {
                error_at(stmt_span,
                         "cannot assign to function name '" + std::string(s.name) + "'");
            }
            else
            {
                error_at(stmt_span,
                         "cannot assign to unknown name '" + std::string(s.name) + "'");
            }
            return;
        }

        if (!target->second)
        {
            error_at(stmt_span,
                     "cannot assign to '" + std::string(s.name) +
                         "': parameters and ghost snapshots are read-only "
                         "(assignment targets must be local 'let' bindings)");
            return;
        }

        auto value_t = check_expr(s.value, target->first);
        if (!value_t.has_value())
        {
            return;
        }

        // After the RHS is checked, so a float comparison inside it has been
        // recorded (issue #305): a Bool assignment may not consume one yet.
        if (target->first.kind == TypeKind::Bool)
        {
            reject_float_bool_position(s.value);
        }

        const bool assign_widens =
            widens_to_int(value_t->kind, target->first.kind);
        if (*value_t != target->first && !assign_widens)
        {
            error_at(stmt_span, "type mismatch in assignment: expected " +
                                    std::string(to_string(target->first)) + ", got " +
                                    std::string(to_string(*value_t)));
        }
    }

    // Constant-index bounds gate for `arr[i]` reads and `arr[i] = v` writes:
    // an index that is a compile-time literal outside `0..N-1` is rejected
    // here with a precise diagnostic. Symbolic indices are left to the
    // verifier's per-access bounds obligation (which also covers constants, as
    // defense in depth).
    void check_constant_index_bounds(const Type& array_t, const Expr& index, Span access_span)
    {
        if (array_t.kind != TypeKind::Array || !array_t.array_len.has_value())
        {
            return;
        }
        const std::uint64_t len = *array_t.array_len;

        if (const auto* lit = plain_int_literal(index); lit != nullptr)
        {
            const auto magnitude = parse_int_literal_value(lit->lexeme);
            if (magnitude.has_value() && *magnitude >= len)
            {
                error_at(index.span, "array index out of bounds: constant index " +
                                         std::to_string(*magnitude) + " is not in 0.." +
                                         std::to_string(len - 1) + " (array length " +
                                         std::to_string(len) + ")");
            }
            return;
        }
        // A negated literal (`q[-1]`) is a constant negative index: always
        // out of bounds.
        if (is_negated_int_literal_expr(index))
        {
            const auto* un = std::get_if<curlee::parser::UnaryExpr>(&index.node);
            const auto magnitude =
                un != nullptr && un->rhs != nullptr
                    ? parse_int_literal_value(plain_int_literal(*un->rhs)->lexeme)
                    : std::optional<std::uint64_t>{};
            if (magnitude.has_value())
            {
                error_at(index.span, "array index out of bounds: constant index -" +
                                         std::to_string(*magnitude) + " is not in 0.." +
                                         std::to_string(len - 1) + " (array length " +
                                         std::to_string(len) + ")");
            }
        }
        (void)access_span;
    }

    void check_stmt_node(const IndexAssignStmt& s, Span stmt_span, Type)
    {
        // Element-write target must be an existing, assignable array binding.
        const auto target = lookup_assignable_var(s.name);
        if (!target.has_value())
        {
            error_at(stmt_span,
                     "cannot assign to unknown name '" + std::string(s.name) + "'");
            return;
        }
        // An ingested or `const` array's content is compile-time-fixed (its
        // only "writer" is the resolver's ingestion pass or the
        // declaration's own initializer, either way before verification);
        // a runtime store here is rejected before the generic read-only
        // check below so the diagnostic names the real reason instead of
        // the parameter/ghost-snapshot message.
        if (immutable_globals_.contains(s.name))
        {
            error_at(stmt_span, "cannot assign to '" + std::string(s.name) +
                                    "': this array is immutable (ingested "
                                    "or 'const')");
            return;
        }
        // A `&mut [T; N]` parameter (this ticket) is the one read-only
        // binding whose ELEMENTS may still be written: that is the whole
        // point of `&mut`. `is_mut` is only ever set together with
        // `is_ref` (never on a local/static array's own Type), so this
        // check alone is enough to identify it.
        const bool is_mut_ref_array = target->first.kind == TypeKind::Array &&
                                      target->first.is_mut;
        if (!target->second && !is_mut_ref_array)
        {
            if (target->first.kind == TypeKind::Array && target->first.is_ref)
            {
                error_at(stmt_span,
                         "cannot assign to '" + std::string(s.name) +
                             "': '&' is read-only (use '&mut' to write)");
            }
            else
            {
                error_at(stmt_span,
                         "cannot assign to '" + std::string(s.name) +
                             "': parameters and ghost snapshots are "
                             "read-only (assignment targets must be local "
                             "'let' bindings)");
            }
            return;
        }
        if (target->first.kind != TypeKind::Array)
        {
            error_at(stmt_span, "cannot index non-array binding '" + std::string(s.name) + "'");
            return;
        }

        const auto index_t = check_expr(s.index);
        if (index_t.has_value() && index_t->kind != TypeKind::Int &&
            !is_widening_unsigned(index_t->kind))
        {
            error_at(s.index.span, "array index must be an Int expression");
        }
        check_constant_index_bounds(target->first, s.index, stmt_span);

        // The element type contextually types a float literal value (a float
        // array is rejected earlier, so this only matters for diagnostics).
        const Type elem_type{.kind = *target->first.element_kind,
                             .name = target->first.element_name};

        if (elem_type.kind == TypeKind::Struct)
        {
            check_struct_array_field_assign(s, stmt_span, elem_type);
            return;
        }
        if (!s.field.empty())
        {
            error_at(stmt_span, "cannot access field '" + std::string(s.field) +
                                    "' on a scalar-element array '" +
                                    std::string(s.name) + "'");
            return;
        }

        const auto value_t = check_expr(s.value, elem_type);
        if (!value_t.has_value())
        {
            return;
        }

        // The value must match the element type, with the unsigned-literal
        // adaptation (`rx[i] = 2` on a [U8; N] array, mirroring port_outb).
        const bool int_literal_for_unsigned =
            value_t->kind == TypeKind::Int && is_phys_element_kind(elem_type.kind);
        if (*value_t != elem_type && !int_literal_for_unsigned)
        {
            error_at(stmt_span, "array element type mismatch in assignment to '" +
                                    std::string(s.name) + "': expected " +
                                    to_display_string(elem_type) + ", got " +
                                    to_display_string(*value_t));
        }
    }

    // `arr[i].field = value;` on an array of structs: `arr[i] = expr;`
    // (whole-element assignment) is not supported for a struct array — only
    // individual fields, matching what read access supports (`arr[i].x`).
    void reject_whole_element_struct_assign(const IndexAssignStmt& s,
                                            Span stmt_span)
    {
        error_at(stmt_span, "whole-element assignment to struct array '" +
                                std::string(s.name) +
                                "' is not supported; assign individual "
                                "fields ('" + std::string(s.name) +
                                "[i].field = value;')");
    }

    // `s.field`'s declared type, or nullopt after reporting its own
    // "unknown field" diagnostic.
    std::optional<Type> struct_assign_field_type(const IndexAssignStmt& s,
                                                  Span stmt_span,
                                                  const Type& elem_type)
    {
        const auto struct_it = structs_.find(elem_type.name);
        if (struct_it == structs_.end()) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto field_it = struct_it->second.fields.find(s.field);
        if (field_it == struct_it->second.fields.end())
        {
            error_at(stmt_span, "unknown field '" + std::string(s.field) +
                                    "' for struct '" +
                                    std::string(elem_type.name) + "'");
            return std::nullopt;
        }
        return field_it->second;
    }

    void check_struct_field_value_match(const IndexAssignStmt& s,
                                        Span stmt_span, const Type& field_type,
                                        const Type& value_t)
    {
        const bool int_literal_for_unsigned =
            value_t.kind == TypeKind::Int &&
            is_phys_element_kind(field_type.kind);
        if (value_t != field_type && !int_literal_for_unsigned)
        {
            error_at(stmt_span,
                    "struct field type mismatch in assignment to '" +
                        std::string(s.name) + "[i]." + std::string(s.field) +
                        "': expected " + to_display_string(field_type) +
                        ", got " + to_display_string(value_t));
        }
    }

    void check_struct_array_field_assign(const IndexAssignStmt& s,
                                         Span stmt_span, const Type& elem_type)
    {
        if (s.field.empty())
        {
            reject_whole_element_struct_assign(s, stmt_span);
            return;
        }
        auto field_type = struct_assign_field_type(s, stmt_span, elem_type);
        if (!field_type.has_value())
        {
            return;
        }
        const auto value_t = check_expr(s.value, *field_type);
        if (!value_t.has_value())
        {
            return;
        }
        check_struct_field_value_match(s, stmt_span, *field_type, *value_t);
    }

    void check_stmt_node(const ReturnStmt& s, Span stmt_span, Type expected_return)
    {
        if (!s.value.has_value())
        {
            if (expected_return.kind != TypeKind::Unit)
            {
                error_at(stmt_span, "return; used in non-Unit function");
            }
            return;
        }

        auto value_t = check_expr(*s.value, expected_return);
        if (!value_t.has_value())
        {
            return;
        }

        // After the return value is checked, so a float comparison inside it has
        // been recorded (issue #305): a Bool return may not consume one yet.
        if (expected_return.kind == TypeKind::Bool)
        {
            reject_float_bool_position(*s.value);
        }

        if (*value_t != expected_return &&
            !widens_to_int(value_t->kind, expected_return.kind))
        {
            error_at(stmt_span, "return type mismatch: expected " +
                                    std::string(to_string(expected_return)) + ", got " +
                                    std::string(to_string(*value_t)));
        }
    }

    void check_stmt_node(const ExprStmt& s, Span, Type) { (void)check_expr(s.expr); }

    void check_stmt_node(const BlockStmt& s, Span, Type expected_return)
    {
        push_scope();
        for (const auto& stmt : s.block->stmts)
        {
            check_stmt(stmt, expected_return);
        }
        pop_scope();
    }

    void check_stmt_node(const UnsafeStmt& s, Span, Type expected_return)
    {
        ++unsafe_depth_;
        push_scope();
        for (const auto& stmt : s.body->stmts)
        {
            check_stmt(stmt, expected_return);
        }
        pop_scope();
        --unsafe_depth_;
    }

    void check_stmt_node(const IfStmt& s, Span, Type expected_return)
    {
        const auto cond_t = check_expr(s.cond);
        if (cond_t.has_value() && cond_t->kind != TypeKind::Bool)
        {
            error_at(s.cond.span, "if condition type mismatch: expected Bool, got " +
                                      std::string(to_string(*cond_t)));
        }
        // F3 (issue #305 §4.3 step 6): a floating-point comparison IS legal as an
        // if/while condition — the verifier installs the margin-carrying
        // asymmetric branch facts for it. Only a Bool-valued *consumption*
        // elsewhere stays a hard error.

        push_scope();
        for (const auto& stmt : s.then_block->stmts)
        {
            check_stmt(stmt, expected_return);
        }
        pop_scope();

        if (s.else_block != nullptr)
        {
            push_scope();
            for (const auto& stmt : s.else_block->stmts)
            {
                check_stmt(stmt, expected_return);
            }
            pop_scope();
        }
    }

    void check_stmt_node(const WhileStmt& s, Span, Type expected_return)
    {
        const auto cond_t = check_expr(s.cond);
        if (cond_t.has_value() && cond_t->kind != TypeKind::Bool)
        {
            error_at(s.cond.span, "while condition type mismatch: expected Bool, got " +
                                      std::string(to_string(*cond_t)));
        }
        // F3: as above — a float comparison in a while condition is in fragment.

        push_scope();
        for (const auto& stmt : s.body->stmts)
        {
            check_stmt(stmt, expected_return);
        }
        if (s.continue_step != nullptr)
        {
            for (const auto& stmt : s.continue_step->stmts)
            {
                check_stmt(stmt, expected_return);
            }
        }
        pop_scope();
    }

    void check_stmt_node(const BreakStmt&, Span, Type) {}

    void check_stmt_node(const ContinueStmt&, Span, Type) {}

    void check_stmt_node(const MatchStmt& s, Span stmt_span, Type expected_return)
    {
        const auto value_t = check_expr(s.value);
        if (!value_t.has_value())
        {
            return;
        }
        if (value_t->kind != TypeKind::Enum)
        {
            error_at(stmt_span,
                     "match expects an enum value, got " + std::string(to_string(*value_t)));
            for (const auto& arm : s.arms)
            {
                push_scope();
                if (arm.body != nullptr)
                {
                    for (const auto& nested : arm.body->stmts)
                    {
                        check_stmt(nested, expected_return);
                    }
                }
                pop_scope();
            }
            return;
        }

        const auto enum_it = enums_.find(value_t->name);
        if (enum_it == enums_.end()) // GCOVR_EXCL_LINE
        {
            error_at(stmt_span,                                                 // GCOVR_EXCL_LINE
                     "unknown enum type '" + std::string(value_t->name) + "'"); // GCOVR_EXCL_LINE
            return;                                                             // GCOVR_EXCL_LINE
        }

        std::unordered_map<std::string_view, Span> seen_variants;

        for (const auto& arm : s.arms)
        {
            const auto& pattern = arm.pattern;

            if (pattern.enum_name != value_t->name)
            {
                error_at(pattern.span, "match arm uses enum '" + std::string(pattern.enum_name) +
                                           "' but matched value is '" + std::string(value_t->name) +
                                           "'");
            }

            const auto variant_it = enum_it->second.variants.find(pattern.variant_name);
            if (variant_it == enum_it->second.variants.end())
            {
                error_at(pattern.span, "unknown variant '" + std::string(pattern.variant_name) +
                                           "' for enum '" + std::string(value_t->name) + "'");
                push_scope();
                if (arm.body != nullptr)
                {
                    for (const auto& nested : arm.body->stmts)
                    {
                        check_stmt(nested, expected_return);
                    }
                }
                pop_scope();
                continue;
            }

            if (const auto seen_it = seen_variants.find(pattern.variant_name);
                seen_it != seen_variants.end())
            {
                Diagnostic d;
                d.severity = Severity::Error;
                d.message = "duplicate match arm for variant '" + std::string(value_t->name) +
                            "::" + std::string(pattern.variant_name) + "'";
                d.span = pattern.span;
                d.notes.push_back(
                    curlee::diag::Related{.message = "previous arm is here", // GCOVR_EXCL_LINE
                                          .span = seen_it->second});
                diags_.push_back(std::move(d));
            }
            else
            {
                seen_variants.emplace(pattern.variant_name, pattern.span);
            }

            push_scope();
            if (variant_it->second.payload.has_value())
            {
                if (!pattern.payload_name.has_value())
                {
                    error_at(pattern.span, "match arm for '" + std::string(value_t->name) +
                                               "::" + std::string(pattern.variant_name) +
                                               "' must bind payload with (name)");
                }
                else
                {
                    declare_var(*pattern.payload_name, *variant_it->second.payload);
                }
            }
            else if (pattern.payload_name.has_value())
            {
                error_at(pattern.span, "match arm for '" + std::string(value_t->name) +
                                           "::" + std::string(pattern.variant_name) +
                                           "' cannot bind payload (variant has no payload)");
            }

            if (arm.body != nullptr)
            {
                for (const auto& nested : arm.body->stmts)
                {
                    check_stmt(nested, expected_return);
                }
            }
            pop_scope();
        }

        std::vector<std::string_view> missing;
        for (const auto& variant_name : enum_it->second.variant_order)
        {
            if (!seen_variants.contains(variant_name))
            {
                missing.push_back(variant_name);
            }
        }
        if (!missing.empty())
        {
            std::string msg =
                "non-exhaustive match on enum '" + std::string(value_t->name) + "': missing arm";
            msg += (missing.size() == 1) ? " " : "s ";
            for (std::size_t i = 0; i < missing.size(); ++i)
            {
                if (i != 0)
                {
                    msg += ", ";
                }
                msg += std::string(value_t->name) + "::" + std::string(missing[i]);
            }
            error_at(stmt_span, std::move(msg));
        }
    }

    /**
     * @brief Type-check an expression, optionally under a known float context.
     *
     * `float_hint` carries a known float type (F32/F64) down to float *literals*
     * so that `let x: F32 = 0.5;`, an argument to an `F32`/`F64` parameter and an
     * `F32`/`F64` return all contextually type the literal (issue #305 §5.2).
     * Only the nodes that can contain a literal — the literal itself, grouping,
     * unary and binary expressions — forward the hint; every other node ignores
     * it. With no known float type, a float literal defaults to F64.
     */
    [[nodiscard]] std::optional<Type> check_expr(const Expr& e,
                                                 std::optional<Type> float_hint = std::nullopt)
    {
        auto t = std::visit(
            [&](const auto& node) -> std::optional<Type>
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, FloatExpr> || std::is_same_v<Node, GroupExpr> ||
                              std::is_same_v<Node, curlee::parser::UnaryExpr> ||
                              std::is_same_v<Node, BinaryExpr>)
                {
                    return check_expr_node(node, e.span, float_hint);
                }
                else
                {
                    return check_expr_node(node, e.span);
                }
            },
            e.node);
        if (t.has_value())
        {
            info_.expr_types.emplace(e.id, *t);
        }
        return t;
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::IntExpr&, Span)
    {
        return Type{.kind = TypeKind::Int};
    }

    // Floating-point literal (issue #305 §5.2): contextually typed. A known
    // F32/F64 context (annotation, F32/F64 parameter, F32/F64 return) wins;
    // with no known float type the literal defaults to F64. There are no
    // suffixes — `1.5f` lexes as `1.5` followed by the identifier `f`, which is
    // a parse error rather than a suffix.
    [[nodiscard]] std::optional<Type> check_expr_node(const FloatExpr&, Span,
                                                      std::optional<Type> float_hint)
    {
        if (float_hint.has_value() && is_float_kind(float_hint->kind))
        {
            return Type{.kind = float_hint->kind};
        }
        return Type{.kind = TypeKind::F64};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::BoolExpr&, Span)
    {
        return Type{.kind = TypeKind::Bool};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::StringExpr&, Span)
    {
        return Type{.kind = TypeKind::String};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const NameExpr& e, Span span)
    {
        if (const auto v = lookup_var(e.name); v.has_value())
        {
            // Arrays are not first-class values in the MVP: a bare array name
            // must be indexed (`q[i]`). Element writes go through
            // IndexAssignStmt, which resolves the binding directly.
            if (v->kind == TypeKind::Array)
            {
                error_at(span, "array '" + std::string(e.name) +
                                   "' must be indexed (e.g. " + std::string(e.name) +
                                   "[i]) to produce a value");
                return std::nullopt;
            }
            return *v;
        }

        // Allow referring to functions as values only for calls.
        if (functions_.find(e.name) != functions_.end())
        {
            error_at(span, "function name '" + std::string(e.name) + "' is not a value");
            return std::nullopt;
        }

        error_at(span, "unknown name '" + std::string(e.name) + "'");
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const IndexExpr& e, Span span)
    {
        if (e.base == nullptr || e.index == nullptr)
        {
            error_at(span, "invalid array index expression");
            return std::nullopt;
        }

        // The base must be a plain array binding (GroupExpr unwrapped); the
        // MVP has no arrays as first-class values and no multi-dimensional
        // indexing (`q[i][j]` is out of scope).
        const Expr* base = e.base.get();
        while (const auto* g = std::get_if<GroupExpr>(&base->node))
        {
            base = g->inner.get();
        }
        const auto* base_name = std::get_if<NameExpr>(&base->node);
        if (base_name == nullptr)
        {
            error_at(span, "only array bindings can be indexed in the MVP "
                           "(multi-dimensional arrays are not supported)");
            return std::nullopt;
        }
        const auto base_t = lookup_var(base_name->name);
        if (!base_t.has_value())
        {
            error_at(span, "unknown name '" + std::string(base_name->name) + "'");
            return std::nullopt;
        }
        if (base_t->kind != TypeKind::Array)
        {
            error_at(span, "cannot index non-array value '" + std::string(base_name->name) + "'");
            return std::nullopt;
        }

        const auto index_t = check_expr(*e.index);
        if (index_t.has_value() && index_t->kind != TypeKind::Int &&
            !is_widening_unsigned(index_t->kind))
        {
            error_at(e.index->span, "array index must be an Int expression");
            return std::nullopt;
        }
        check_constant_index_bounds(*base_t, *e.index, span);

        // The element read has the element's type (Int or an unsigned width).
        return Type{.kind = *base_t->element_kind, .name = base_t->element_name};
    }

    // One element of a list literal `[e0, e1, ..., eN]`: type-checked on
    // its own, then compared against the first element's kind (every
    // element must share one element kind — no mixed-width lists). Split
    // out of check_array_list_literal to keep it under the function-size
    // limit.
    [[nodiscard]] std::optional<TypeKind> check_array_list_element(
        const Expr& el, std::optional<TypeKind> want)
    {
        const auto t = check_expr(el);
        if (!t.has_value())
        {
            return std::nullopt;
        }
        if (is_float_kind(t->kind) || !is_array_element_kind(t->kind))
        {
            error_at(el.span, "array literal element type " +
                                  std::string(to_string(*t)) +
                                  " is not supported (expected Int, U8, "
                                  "U16, U32 or U64)");
            return std::nullopt;
        }
        if (want.has_value() && t->kind != *want)
        {
            error_at(el.span, "array literal element type mismatch: expected " +
                                  std::string(to_string(*want)) + ", got " +
                                  std::string(to_string(*t)));
            return std::nullopt;
        }
        return t->kind;
    }

    // List-literal counterpart of the repeat-form path above: every
    // element is checked individually and must share one element kind;
    // the literal's own length is however many elements it has (the
    // caller compares that against the declared array length, naming
    // both on a mismatch exactly as it already does for the repeat
    // form's length).
    [[nodiscard]] std::optional<Type>
    check_array_list_literal(const ArrayLiteralExpr& e, Span span)
    {
        if (e.list_elements.empty())
        {
            error_at(span, "array literal must have at least one element");
            return std::nullopt;
        }
        std::optional<TypeKind> elem_kind;
        for (const auto& el : e.list_elements)
        {
            const auto kind = check_array_list_element(el, elem_kind);
            if (!kind.has_value())
            {
                return std::nullopt;
            }
            elem_kind = kind;
        }
        return Type{.kind = TypeKind::Array,
                    .element_kind = *elem_kind,
                    .element_name = to_string(*elem_kind),
                    .array_len = e.list_elements.size()};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const ArrayLiteralExpr& e, Span span)
    {
        if (e.is_list)
        {
            return check_array_list_literal(e, span);
        }
        if (e.value == nullptr)
        {
            error_at(span, "invalid array literal");
            return std::nullopt;
        }
        const auto value_t = check_expr(*e.value);
        if (!value_t.has_value())
        {
            return std::nullopt;
        }
        if (is_float_kind(value_t->kind))
        {
            error_at(span, "array literal element type " + std::string(to_string(*value_t)) +
                               " is not supported (float arrays are out of scope)");
            return std::nullopt;
        }
        if (value_t->kind == TypeKind::Struct)
        {
            if (!struct_ok_as_array_element(value_t->name))
            {
                error_at(span,
                        "struct '" + std::string(value_t->name) +
                            "' has a field type that is not supported as "
                            "an array element (expected Int, Bool, U8, "
                            "U16, U32 or U64 fields)");
                return std::nullopt;
            }
        }
        else if (!is_array_element_kind(value_t->kind))
        {
            error_at(span, "array literal element type " +
                               std::string(to_string(*value_t)) +
                               " is not supported (expected Int, U8, U16, U32, "
                               "U64 or a struct with only those field types)");
            return std::nullopt;
        }
        const auto count = parse_int_literal_value(e.count_lexeme);
        if (!count.has_value() || *count == 0)
        {
            error_at(span, "array literal count must be a positive integer literal");
            return std::nullopt;
        }
        return Type{.kind = TypeKind::Array,
                    .element_kind = value_t->kind,
                    .element_name = to_string(*value_t),
                    .array_len = *count};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::UnaryExpr& e, Span span,
                                                      std::optional<Type> float_hint)
    {
        const auto rhs = check_expr(*e.rhs, float_hint);
        if (!rhs.has_value())
        {
            return std::nullopt;
        }

        using curlee::lexer::TokenKind;
        if (e.op == TokenKind::Minus)
        {
            // Unary negation is defined on floats too (issue #305 §5.2):
            // `-v` is the same F32/F64 type as `v`.
            if (is_float_kind(rhs->kind))
            {
                return *rhs;
            }
            if (rhs->kind != TypeKind::Int)
            {
                error_at(span, "unary '-' expects Int, F32 or F64");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Int};
        }

        if (e.op == TokenKind::Bang) // GCOVR_EXCL_LINE
        {
            if (rhs->kind != TypeKind::Bool)
            {
                error_at(span, "unary '!' expects Bool");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Bool};
        }

        // Bitwise complement: Int or any unsigned fixed-width integer type.
        if (e.op == TokenKind::Tilde)
        {
            if (rhs->kind != TypeKind::Int && !is_phys_element_kind(rhs->kind))
            {
                error_at(span, "unary '~' expects Int or an unsigned integer type (U8/U16/U32/U64)");
                return std::nullopt;
            }
            return *rhs;
        }

        error_at(span, "unsupported unary operator"); // GCOVR_EXCL_LINE
        return std::nullopt;                          // GCOVR_EXCL_LINE
    }

    // The mixed-operand diagnostic for a float binary operator: the language has
    // no implicit numeric conversions, so F32/F64 with anything else (including
    // each other) is a hard error naming the explicit conversion to reach for
    // (issue #305 §5.2, §7).
    [[nodiscard]] static std::string float_operand_mix_message(const Type& lhs, const Type& rhs)
    {
        const Type& fp = is_float_kind(lhs.kind) ? lhs : rhs;
        const Type& other = is_float_kind(lhs.kind) ? rhs : lhs;
        if (is_float_kind(other.kind))
        {
            return "cannot mix F32 and F64 operands (no implicit conversion; "
                   "use f32(...) or f64(...))";
        }
        return "cannot mix " + std::string(to_string(other.kind)) + " and " +
               std::string(to_string(fp.kind)) + " operands (no implicit conversion; use " +
               (fp.kind == TypeKind::F32 ? "f32" : "f64") + "(...))";
    }

    // The float arm of the binary-operator rule (issue #305 §5.2): `+ - * /` and
    // the six comparisons are defined on same-typed F32/F64 operands, while `%`
    // and the bitwise/shift operators are hard errors on floats.
    [[nodiscard]] std::optional<Type> check_float_binary(curlee::lexer::TokenKind op,
                                                         const Type& lhs, const Type& rhs,
                                                         Span span)
    {
        using curlee::lexer::TokenKind;
        const bool arithmetic = op == TokenKind::Plus || op == TokenKind::Minus ||
                                op == TokenKind::Star || op == TokenKind::Slash;
        const bool comparison = op == TokenKind::EqualEqual || op == TokenKind::BangEqual ||
                                op == TokenKind::Less || op == TokenKind::LessEqual ||
                                op == TokenKind::Greater || op == TokenKind::GreaterEqual;
        if (op == TokenKind::Percent)
        {
            error_at(span, "'%' is not supported on floating-point operands");
            return std::nullopt;
        }
        if (!arithmetic && !comparison)
        {
            // `& | ^ << >>` — the only operators left once `%` and `&&`/`||` are
            // routed elsewhere.
            error_at(span, "bitwise operators do not support floating-point operands");
            return std::nullopt;
        }
        if (lhs.kind != rhs.kind)
        {
            error_at(span, float_operand_mix_message(lhs, rhs));
            return std::nullopt;
        }
        return Type{.kind = comparison ? TypeKind::Bool : lhs.kind};
    }

    // True when a Bool-valued expression is (or wraps, via grouping, negation or
    // `&&`/`||`) a floating-point comparison (issue #305 §4.3 step 6). Such a
    // Bool carries a rounding margin the verifier cannot reason about until F3
    // supplies the asymmetric branch facts, so it may not be consumed as a
    // Boolean value yet.
    [[nodiscard]] bool consumes_float_bool(const Expr& e) const
    {
        if (float_bool_spans_.contains({e.span.start, e.span.end}))
        {
            return true;
        }
        if (const auto* group = std::get_if<GroupExpr>(&e.node); group != nullptr)
        {
            return consumes_float_bool(*group->inner);
        }
        if (const auto* unary = std::get_if<curlee::parser::UnaryExpr>(&e.node); unary != nullptr)
        {
            return consumes_float_bool(*unary->rhs);
        }
        const auto* binary = std::get_if<BinaryExpr>(&e.node);
        if (binary == nullptr || (binary->op != curlee::lexer::TokenKind::AndAnd &&
                                  binary->op != curlee::lexer::TokenKind::OrOr))
        {
            return false;
        }
        const bool lhs_float = consumes_float_bool(*binary->lhs);
        const bool rhs_float = consumes_float_bool(*binary->rhs);
        return lhs_float || rhs_float;
    }

    // Reject a floating-point comparison consumed as a Bool value with a
    // span-precise hard error — never a silently accepted predicate
    // (issue #305 §4.3 step 6).
    //
    // `condition_position` distinguishes the two cases:
    //   * an `if`/`while` condition is a LEGAL float-comparison position; the
    //     verifier simply cannot reason about it until F3 supplies the
    //     margin-carrying branch facts, so the message says "not implemented
    //     yet" rather than implying the position itself is out of scope;
    //   * any other Bool-valued position (binding, assignment, return) is
    //     permanently out of scope for the current fragment.
    void reject_float_bool_position(const Expr& e, bool condition_position = false)
    {
        if (!consumes_float_bool(e))
        {
            return;
        }
        if (condition_position)
        {
            error_at(e.span,
                     "verification of floating-point comparisons in conditions is not "
                     "implemented yet");
            return;
        }
        error_at(e.span, "floating-point comparisons are not supported in this position yet");
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const BinaryExpr& e, Span span,
                                                      std::optional<Type> float_hint)
    {
        const auto lhs = check_expr(*e.lhs, float_hint);
        const auto rhs = check_expr(*e.rhs, float_hint);
        if (!lhs.has_value() || !rhs.has_value())
        {
            return std::nullopt;
        }

        using curlee::lexer::TokenKind;

        // Floating point (issue #305 §5.2): an operator with an F32/F64 operand
        // takes the float arm; `&&`/`||` keep the Bool-only rule below.
        if ((is_float_kind(lhs->kind) || is_float_kind(rhs->kind)) && e.op != TokenKind::AndAnd &&
            e.op != TokenKind::OrOr)
        {
            auto result = check_float_binary(e.op, *lhs, *rhs, span);
            if (result.has_value() && result->kind == TypeKind::Bool)
            {
                // A floating-point comparison (issue #305 §4.3 step 6). Record
                // its span so the Bool-consuming positions can reject it: F1 has
                // no margin-carrying branch facts, so the result is not usable as
                // a Boolean value yet.
                float_bool_spans_.insert({span.start, span.end});
            }
            return result;
        }

        switch (e.op)
        {
        // Arithmetic (issue #274): Int+Int stays Int; U8/U16/U32 operands —
        // alone, with Int, or with each other — implicitly widen to Int
        // (value-preserving; unsigned arithmetic is defined as Int arithmetic,
        // no wraparound). U64 has no arithmetic/widening model in the MVP, so
        // any U64 arithmetic stays a hard error. `+` additionally supports
        // String+String.
        case TokenKind::Plus:
            if (lhs->kind == TypeKind::String && rhs->kind == TypeKind::String)
            {
                return Type{.kind = TypeKind::String};
            }
            [[fallthrough]];
        case TokenKind::Minus:
        case TokenKind::Star:
        case TokenKind::Slash:
        case TokenKind::Percent:
        {
            const bool lhs_ok = lhs->kind == TypeKind::Int || is_phys_element_kind(lhs->kind);
            const bool rhs_ok = rhs->kind == TypeKind::Int || is_phys_element_kind(rhs->kind);
            if (lhs->kind == TypeKind::Int && rhs->kind == TypeKind::Int)
            {
                return Type{.kind = TypeKind::Int};
            }
            if (!lhs_ok || !rhs_ok)
            {
                if (e.op == TokenKind::Plus)
                {
                    error_at(span, "'+' expects Int+Int or String+String");
                }
                else if (e.op == TokenKind::Percent)
                {
                    error_at(span, "'%' expects Int operands "
                                   "(U8/U16/U32 implicitly widen to Int)");
                }
                else
                {
                    error_at(span, "arithmetic operators expect Int operands "
                                   "(U8/U16/U32 implicitly widen to Int)");
                }
                return std::nullopt;
            }
            if (lhs->kind == TypeKind::U64 || rhs->kind == TypeKind::U64)
            {
                error_at(span, "arithmetic with U64 is not supported (U8/U16/U32 "
                               "implicitly widen to Int; U64 widening is out of scope)");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Int};
        }

        // Bitwise operators (issue #270 + #274): same-type operands (Int, or a
        // matching unsigned width) keep that type. U8/U16/U32 interoperate with
        // Int: an Int LITERAL adapts to the unsigned width (mirroring
        // `port_outb(0x3F8, 0x48)`), and a non-literal Int widens the unsigned
        // operand to Int. U64 does not widen (out of scope) and mixed unsigned
        // widths remain a hard error.
        case TokenKind::Amp:
        case TokenKind::Pipe:
        case TokenKind::Caret:
        case TokenKind::ShiftLeft:
        case TokenKind::ShiftRight:
        {
            const bool lhs_ok = lhs->kind == TypeKind::Int || is_phys_element_kind(lhs->kind);
            const bool rhs_ok = rhs->kind == TypeKind::Int || is_phys_element_kind(rhs->kind);
            if (!lhs_ok || !rhs_ok)
            {
                error_at(span, "bitwise operators expect Int or unsigned integer "
                               "operands (U8/U16/U32/U64)");
                return std::nullopt;
            }
            if (lhs->kind == rhs->kind)
            {
                return *lhs;
            }
            if (lhs->kind == TypeKind::U64 || rhs->kind == TypeKind::U64)
            {
                error_at(span, "bitwise operators expect matching operand types "
                               "(U64 does not widen to Int)");
                return std::nullopt;
            }
            if (is_widening_unsigned(lhs->kind) && rhs->kind == TypeKind::Int)
            {
                return is_int_literal_expr(*e.rhs) ? *lhs : Type{.kind = TypeKind::Int};
            }
            if (is_widening_unsigned(rhs->kind) && lhs->kind == TypeKind::Int)
            {
                return is_int_literal_expr(*e.lhs) ? *rhs : Type{.kind = TypeKind::Int};
            }
            error_at(span, "bitwise operators expect matching operand types");
            return std::nullopt;
        }

        // Comparisons (issue #274): same-kind operands (Int, or a matching
        // unsigned width) compare directly; U8/U16/U32 mixed with Int (or each
        // other) compare via implicit widening to Int. U64 does not widen, so a
        // U64-vs-anything-else comparison is a hard error.
        case TokenKind::EqualEqual:
        case TokenKind::BangEqual:
        case TokenKind::Less:
        case TokenKind::LessEqual:
        case TokenKind::Greater:
        case TokenKind::GreaterEqual:
        {
            const bool lhs_ok = lhs->kind == TypeKind::Int || is_phys_element_kind(lhs->kind);
            const bool rhs_ok = rhs->kind == TypeKind::Int || is_phys_element_kind(rhs->kind);
            if (!lhs_ok || !rhs_ok)
            {
                error_at(span, "comparison operators expect Int operands or unsigned "
                               "integer operands (U8/U16/U32 widen to Int)");
                return std::nullopt;
            }
            if (lhs->kind == rhs->kind)
            {
                return Type{.kind = TypeKind::Bool};
            }
            if (lhs->kind == TypeKind::U64 || rhs->kind == TypeKind::U64)
            {
                error_at(span, "comparison operators expect matching operand types "
                               "(U64 does not widen to Int)");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Bool};
        }

        case TokenKind::AndAnd:
        case TokenKind::OrOr:
            if (lhs->kind != TypeKind::Bool || rhs->kind != TypeKind::Bool)
            {
                error_at(span, "boolean operators expect Bool operands");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Bool};

        default:
            break;
        }

        error_at(span, "unsupported binary operator"); // GCOVR_EXCL_LINE
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const MemberExpr& e, Span span)
    {
        if (e.base == nullptr)
        {
            error_at(span, "invalid member access");
            return std::nullopt;
        }

        const auto base_t = check_expr(*e.base);
        if (!base_t.has_value())
        {
            return std::nullopt;
        }

        if (base_t->kind != TypeKind::Struct)
        {
            error_at(span, "cannot access field '" + std::string(e.member) +
                               "' on non-struct type " + std::string(to_string(*base_t)));
            return std::nullopt;
        }

        const auto it = structs_.find(base_t->name);
        // This is an internal consistency guard: a Struct type should always resolve
        // to a known struct definition in `structs_`.
        //
        // Keep it for robustness, but exclude it from coverage since it should be
        // unreachable for all well-formed programs that pass earlier phases.
        // GCOVR_EXCL_START
        if (it == structs_.end())
        {
            error_at(span, "unknown struct type '" + std::string(base_t->name) + "'");
            return std::nullopt;
        }
        // GCOVR_EXCL_STOP

        const auto fit = it->second.fields.find(e.member);
        if (fit == it->second.fields.end())
        {
            error_at(span, "unknown field '" + std::string(e.member) + "' on struct '" +
                               std::string(base_t->name) + "'");
            return std::nullopt;
        }

        return fit->second;
    }

    // Ref-array aliasing (Rule B below): every array-binding name
    // syntactically written in `e` — a NameExpr or RefArgExpr naming
    // a `globals_` entry — is inserted into `out`. Mirrors
    // assign_expr_ids_program's per-node-kind Expr recursion (parser.cpp)
    // so a name buried in a nested call argument, operand or field is
    // still found; filtering to `globals_` here (rather than in a
    // separate pass) keeps the result directly usable without a type walk.
    void collect_direct_array_names(
        const Expr& e, std::unordered_set<std::string_view>& out) const
    {
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, NameExpr> ||
                              std::is_same_v<Node, RefArgExpr>)
                {
                    if (globals_.contains(node.name))
                    {
                        out.insert(node.name);
                    }
                }
                else if constexpr (std::is_same_v<Node, UnaryExpr>)
                {
                    collect_direct_array_names(*node.rhs, out);
                }
                else if constexpr (std::is_same_v<Node, BinaryExpr>)
                {
                    collect_direct_array_names(*node.lhs, out);
                    collect_direct_array_names(*node.rhs, out);
                }
                else if constexpr (std::is_same_v<Node, CallExpr>)
                {
                    collect_direct_array_names(*node.callee, out);
                    for (const auto& arg : node.args)
                    {
                        collect_direct_array_names(arg, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, MemberExpr> ||
                                   std::is_same_v<Node, PhysReadExpr>)
                {
                    collect_direct_array_names(*node.base, out);
                }
                else if constexpr (std::is_same_v<Node, PhysWriteExpr>)
                {
                    collect_direct_array_names(*node.base, out);
                    collect_direct_array_names(*node.value, out);
                }
                else if constexpr (std::is_same_v<Node, PortIOExpr>)
                {
                    collect_direct_array_names(*node.port, out);
                    if (node.value != nullptr)
                    {
                        collect_direct_array_names(*node.value, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>)
                {
                    collect_direct_array_names(*node.addr, out);
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>)
                {
                    collect_direct_array_names(*node.addr, out);
                    collect_direct_array_names(*node.value, out);
                }
                else if constexpr (std::is_same_v<Node, AddrOfExpr>)
                {
                    if (node.target != nullptr)
                    {
                        collect_direct_array_names(*node.target, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, GroupExpr>)
                {
                    collect_direct_array_names(*node.inner, out);
                }
                else if constexpr (std::is_same_v<Node, StructLiteralExpr>)
                {
                    for (const auto& f : node.fields)
                    {
                        if (f.value != nullptr)
                        {
                            collect_direct_array_names(*f.value, out);
                        }
                    }
                }
                else if constexpr (std::is_same_v<Node, IndexExpr>)
                {
                    collect_direct_array_names(*node.base, out);
                    collect_direct_array_names(*node.index, out);
                }
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                {
                    if (node.value != nullptr)
                    {
                        collect_direct_array_names(*node.value, out);
                    }
                    for (const auto& el : node.list_elements)
                    {
                        collect_direct_array_names(el, out);
                    }
                }
            },
            e.node);
    }

    // Statement-level counterpart of collect_direct_array_names(Expr):
    // mirrors assign_expr_ids_stmt's per-node-kind Stmt recursion, plus
    // IndexAssignStmt's own `name` (an element WRITE by name, which
    // — unlike a read — is not reachable via any nested Expr).
    void collect_direct_array_names(
        const Stmt& s, std::unordered_set<std::string_view>& out) const
    {
        std::visit(
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, LetStmt> ||
                              std::is_same_v<Node, GhostLetStmt> ||
                              std::is_same_v<Node, AssignStmt>)
                {
                    collect_direct_array_names(node.value, out);
                }
                else if constexpr (std::is_same_v<Node, IndexAssignStmt>)
                {
                    if (globals_.contains(node.name))
                    {
                        out.insert(node.name);
                    }
                    collect_direct_array_names(node.index, out);
                    collect_direct_array_names(node.value, out);
                }
                else if constexpr (std::is_same_v<Node, ReturnStmt>)
                {
                    if (node.value.has_value())
                    {
                        collect_direct_array_names(*node.value, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, ExprStmt>)
                {
                    collect_direct_array_names(node.expr, out);
                }
                else if constexpr (std::is_same_v<Node, BlockStmt>)
                {
                    collect_direct_array_names(*node.block, out);
                }
                else if constexpr (std::is_same_v<Node, IfStmt>)
                {
                    collect_direct_array_names(node.cond, out);
                    collect_direct_array_names(*node.then_block, out);
                    if (node.else_block != nullptr)
                    {
                        collect_direct_array_names(*node.else_block, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, WhileStmt>)
                {
                    collect_direct_array_names(node.cond, out);
                    collect_direct_array_names(*node.body, out);
                }
                else if constexpr (std::is_same_v<Node, MatchStmt>)
                {
                    collect_direct_array_names(node.value, out);
                    for (const auto& arm : node.arms)
                    {
                        if (arm.body != nullptr)
                        {
                            collect_direct_array_names(*arm.body, out);
                        }
                    }
                }
                else if constexpr (std::is_same_v<Node, UnsafeStmt>)
                {
                    collect_direct_array_names(*node.body, out);
                }
            },
            s.node);
    }

    void collect_direct_array_names(
        const curlee::parser::Block& b,
        std::unordered_set<std::string_view>& out) const
    {
        for (const auto& stmt : b.stmts)
        {
            collect_direct_array_names(stmt, out);
        }
    }

    // Memoized set of `globals_` names syntactically written anywhere in
    // `fn_name`'s own body (Rule B below). A pure AST property, safe to
    // compute lazily regardless of check order (see function_bodies_).
    [[nodiscard]] const std::unordered_set<std::string_view>&
    direct_global_refs(std::string_view fn_name)
    {
        if (const auto cached = direct_global_refs_cache_.find(fn_name);
            cached != direct_global_refs_cache_.end())
        {
            return cached->second;
        }
        std::unordered_set<std::string_view> refs;
        const auto it = function_bodies_.find(fn_name);
        if (it != function_bodies_.end())
        {
            collect_direct_array_names(it->second->body, refs);
        }
        auto emplaced =
            direct_global_refs_cache_.emplace(fn_name, std::move(refs));
        return emplaced.first->second;
    }

    // Ref-array aliasing (this ticket). Rule A: the same array may not be
    // passed twice in one call when either corresponding parameter is
    // `&mut` — two independent Z3 array-sort terms for what is actually
    // one runtime array would let the callee "prove" facts that do not
    // hold (see Rule B's comment for the same soundness concern). Rule B:
    // a callee may not directly name (read, write, or forward by
    // reference) a module static that this call also passes to it as
    // `&mut` — the callee's own body-check gives that static's global
    // term and the `&mut` parameter's term no relationship, so a proof
    // that one is unaffected by writes through the other would be sound
    // in the verifier's model but false at runtime if they alias. Both
    // rules are checked once, here, syntactically (by argument name),
    // which is sufficient because scope resolution guarantees one name
    // names one binding within a single argument list.
    void check_ref_arg_aliasing(const CallExpr& e,
                               std::string_view callee_name, Span span)
    {
        const auto& refs = direct_global_refs(callee_name);
        for (std::size_t i = 0; i < e.args.size(); ++i)
        {
            const auto* ref_i = std::get_if<RefArgExpr>(&e.args[i].node);
            if (ref_i == nullptr)
            {
                continue;
            }
            if (ref_i->is_mut && refs.contains(ref_i->name))
            {
                error_at(span, "'" + std::string(callee_name) + "' names '" +
                                   std::string(ref_i->name) +
                                   "' directly; it cannot also be passed to "
                                   "it as '&mut'");
            }
            for (std::size_t j = i + 1; j < e.args.size(); ++j)
            {
                const auto* ref_j = std::get_if<RefArgExpr>(&e.args[j].node);
                if (ref_j != nullptr && ref_j->name == ref_i->name &&
                    (ref_i->is_mut || ref_j->is_mut))
                {
                    error_at(span, "'" + std::string(ref_i->name) +
                                       "' is passed twice in one call and "
                                       "at least one parameter is '&mut'");
                }
            }
        }
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const CallExpr& e, Span span)
    {
        if (is_python_ffi_call(*e.callee))
        {
            if (unsafe_depth_ == 0)
            {
                error_at(span, "python_ffi.call requires an unsafe context");
                return std::nullopt;
            }

            require_capability("python.ffi", span);

            if (!e.args.empty())
            {
                error_at(span, "python_ffi.call is stubbed and currently takes 0 arguments");
                return std::nullopt;
            }

            return Type{.kind = TypeKind::Unit};
        }

        if (const auto* callee_scoped = std::get_if<ScopedNameExpr>(&e.callee->node);
            callee_scoped != nullptr)
        {
            const auto enum_it = enums_.find(callee_scoped->lhs);
            if (enum_it == enums_.end())
            {
                error_at(span, "unknown enum type '" + std::string(callee_scoped->lhs) + "'");
                return std::nullopt;
            }

            const auto var_it = enum_it->second.variants.find(callee_scoped->rhs);
            if (var_it == enum_it->second.variants.end())
            {
                error_at(span, "unknown variant '" + std::string(callee_scoped->rhs) +
                                   "' for enum '" + std::string(callee_scoped->lhs) + "'");
                return std::nullopt;
            }

            if (!var_it->second.payload.has_value())
            {
                if (!e.args.empty())
                {
                    error_at(span, "enum variant '" + std::string(callee_scoped->lhs) +
                                       "::" + std::string(callee_scoped->rhs) +
                                       "' does not take a payload");
                }
                return Type{.kind = TypeKind::Enum, .name = callee_scoped->lhs};
            }

            if (e.args.size() != 1)
            {
                error_at(span, "enum variant '" + std::string(callee_scoped->lhs) +
                                   "::" + std::string(callee_scoped->rhs) +
                                   "' expects exactly 1 payload argument");
                return Type{.kind = TypeKind::Enum, .name = callee_scoped->lhs};
            }

            const auto arg_t = check_expr(e.args[0], *var_it->second.payload);
            if (arg_t.has_value() && *arg_t != *var_it->second.payload)
            {
                error_at(span, "enum payload type mismatch for '" +
                                   std::string(callee_scoped->lhs) +
                                   "::" + std::string(callee_scoped->rhs) + "': expected " +
                                   std::string(to_string(*var_it->second.payload)) + ", got " +
                                   std::string(to_string(*arg_t)));
            }

            return Type{.kind = TypeKind::Enum, .name = callee_scoped->lhs};
        }

        std::string_view callee_name;
        if (const auto* callee_direct = std::get_if<NameExpr>(&e.callee->node);
            callee_direct != nullptr)
        {
            callee_name = callee_direct->name;
        }
        else if (const auto* callee_member = std::get_if<MemberExpr>(&e.callee->node);
                 callee_member != nullptr)
        {
            // Module-qualified call: either `alias.fn(...)` or `foo.bar.fn(...)`.
            std::vector<std::string_view> parts;
            if (!collect_member_chain(*e.callee, parts))
            {
                error_at(span, "only direct calls are supported (callee must be a name)");
                return std::nullopt;
            }

            const std::string_view member = parts.back();
            const std::vector<std::string_view> qualifier(parts.begin(), parts.end() - 1);

            bool qualifier_ok = false;
            if (qualifier.size() == 1)
            {
                if (imported_module_aliases_.contains(qualifier[0]))
                {
                    qualifier_ok = true;
                }
            }
            if (!qualifier_ok)
            {
                const std::string key = join_path(qualifier);
                if (imported_module_keys_.contains(key))
                {
                    qualifier_ok = true;
                }
            }

            if (!qualifier_ok)
            {
                error_at(span, "unknown module qualifier in call: '" + join_path(qualifier) + "'");
                return std::nullopt;
            }

            callee_name = member;
        }
        else
        {
            error_at(span, "only direct calls are supported (callee must be a name)");
            return std::nullopt;
        }

        if (callee_name == "print")
        {
            if (e.args.size() != 1)
            {
                error_at(span, "print expects exactly 1 argument");
                return std::nullopt;
            }

            require_capability("io.stdout", span);

            const auto arg_t = check_expr(e.args[0]);
            if (!arg_t.has_value())
            {
                return std::nullopt;
            }
            if (arg_t->kind != TypeKind::Int && arg_t->kind != TypeKind::Bool &&
                arg_t->kind != TypeKind::String)
            {
                error_at(span, "print only supports Int, Bool, or String");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        }

        const auto check_builtin_arity = [&](std::size_t arity,
                                             std::string_view name) -> bool
        {
            if (e.args.size() != arity)
            {
                error_at(span, std::string(name) + " expects exactly " + std::to_string(arity) +
                                   " argument(s)");
                return false;
            }
            return true;
        };

        if (callee_name == "__read_line")
        {
            if (!check_builtin_arity(1, callee_name))
            {
                return std::nullopt;
            }
            require_capability("io.stdin", span);
            (void)check_expr(e.args[0]);
            return Type{.kind = TypeKind::String};
        }

        if (callee_name == "__fs_read_text")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }
            require_capability("fs.read", span);
            const auto path_t = check_expr(e.args[0]);
            (void)check_expr(e.args[1]);
            if (path_t.has_value() && path_t->kind != TypeKind::String)
            {
                error_at(span, "fs path must be String");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::String};
        }

        if (callee_name == "__fs_write_text")
        {
            if (!check_builtin_arity(3, callee_name))
            {
                return std::nullopt;
            }
            require_capability("fs.write", span);
            const auto path_t = check_expr(e.args[0]);
            const auto content_t = check_expr(e.args[1]);
            (void)check_expr(e.args[2]);
            if (path_t.has_value() && path_t->kind != TypeKind::String)
            {
                error_at(span, "fs path must be String");
                return std::nullopt;
            }
            if (content_t.has_value() && content_t->kind != TypeKind::String)
            {
                error_at(span, "fs content must be String");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__tty_clear")
        {
            if (!check_builtin_arity(1, callee_name))
            {
                return std::nullopt;
            }
            require_capability("io.tty", span);
            (void)check_expr(e.args[0]);
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__tty_write_at")
        {
            if (!check_builtin_arity(4, callee_name))
            {
                return std::nullopt;
            }
            require_capability("io.tty", span);
            const auto row_t = check_expr(e.args[0]);
            const auto col_t = check_expr(e.args[1]);
            const auto text_t = check_expr(e.args[2]);
            (void)check_expr(e.args[3]);
            if (row_t.has_value() && row_t->kind != TypeKind::Int)
            {
                error_at(span, "tty row must be Int");
                return std::nullopt;
            }
            if (col_t.has_value() && col_t->kind != TypeKind::Int)
            {
                error_at(span, "tty col must be Int");
                return std::nullopt;
            }
            if (text_t.has_value() && text_t->kind != TypeKind::String)
            {
                error_at(span, "tty text must be String");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__tty_flush")
        {
            if (!check_builtin_arity(1, callee_name))
            {
                return std::nullopt;
            }
            require_capability("io.tty", span);
            (void)check_expr(e.args[0]);
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__rng_next_int")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }
            require_capability("rng.seeded", span);
            const auto max_t = check_expr(e.args[0]);
            (void)check_expr(e.args[1]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            {
                error_at(span, "rng max must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Int};
        }

        if (callee_name == "__vec_new_int")
        {
            if (!check_builtin_arity(1, callee_name))
            {
                return std::nullopt;
            }
            const auto max_t = check_expr(e.args[0]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            {
                error_at(span, "vec max length must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Vec, .element_kind = TypeKind::Int};
        }

        if (callee_name == "__vec_len_int")
        {
            if (!check_builtin_arity(1, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            return Type{.kind = TypeKind::Int};
        }

        if (callee_name == "__vec_push_int")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            const auto value_t = check_expr(e.args[1]);
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            {
                error_at(span, "vec value must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__vec_get_int")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            const auto index_t = check_expr(e.args[1]);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                error_at(span, "vec index must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Int};
        }

        if (callee_name == "__vec_set_int")
        {
            if (!check_builtin_arity(3, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            const auto index_t = check_expr(e.args[1]);
            const auto value_t = check_expr(e.args[2]);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                error_at(span, "vec index must be Int");
                return std::nullopt;
            }
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            {
                error_at(span, "vec value must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__vec_new_bool")
        {
            if (!check_builtin_arity(1, callee_name))
            {
                return std::nullopt;
            }
            const auto max_t = check_expr(e.args[0]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            {
                error_at(span, "vec max length must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Vec, .element_kind = TypeKind::Bool};
        }

        if (callee_name == "__vec_len_bool")
        {
            if (!check_builtin_arity(1, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            return Type{.kind = TypeKind::Int};
        }

        if (callee_name == "__vec_push_bool")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            const auto value_t = check_expr(e.args[1]);
            if (value_t.has_value() && value_t->kind != TypeKind::Bool)
            {
                error_at(span, "vec value must be Bool");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__vec_get_bool")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            const auto index_t = check_expr(e.args[1]);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                error_at(span, "vec index must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Bool};
        }

        if (callee_name == "__vec_set_bool")
        {
            if (!check_builtin_arity(3, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            const auto index_t = check_expr(e.args[1]);
            const auto value_t = check_expr(e.args[2]);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                error_at(span, "vec index must be Int");
                return std::nullopt;
            }
            if (value_t.has_value() && value_t->kind != TypeKind::Bool)
            {
                error_at(span, "vec value must be Bool");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__set_new_int")
        {
            if (!check_builtin_arity(0, callee_name))
            {
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Set, .element_kind = TypeKind::Int};
        }

        if (callee_name == "__set_has_int")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            const auto value_t = check_expr(e.args[1]);
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            {
                error_at(span, "set value must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Bool};
        }

        if (callee_name == "__set_insert_int")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            const auto value_t = check_expr(e.args[1]);
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            {
                error_at(span, "set value must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "variant_is")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }

            const auto value_t = check_expr(e.args[0]);
            if (!value_t.has_value() || value_t->kind != TypeKind::Enum)
            {
                error_at(span, "variant_is expects enum value as first argument");
                return std::nullopt;
            }

            const auto* variant = std::get_if<ScopedNameExpr>(&e.args[1].node);
            if (variant == nullptr)
            {
                error_at(span, "variant_is expects enum variant tag as second argument");
                return std::nullopt;
            }

            if (variant->lhs != value_t->name)
            {
                error_at(span, "variant_is enum mismatch between value and variant tag");
                return std::nullopt;
            }

            const auto enum_it = enums_.find(variant->lhs);
            if (enum_it == enums_.end() || // GCOVR_EXCL_LINE
                !enum_it->second.variants.contains(variant->rhs))
            {
                error_at(span, "unknown variant '" + std::string(variant->rhs) +
                                   "' for enum '" + std::string(variant->lhs) + "'");
                return std::nullopt;
            }

            return Type{.kind = TypeKind::Bool};
        }

        if (callee_name == "variant_unwrap")
        {
            if (!check_builtin_arity(2, callee_name))
            {
                return std::nullopt;
            }

            const auto value_t = check_expr(e.args[0]);
            if (!value_t.has_value() || value_t->kind != TypeKind::Enum)
            {
                error_at(span, "variant_unwrap expects enum value as first argument");
                return std::nullopt;
            }

            const auto* variant = std::get_if<ScopedNameExpr>(&e.args[1].node);
            if (variant == nullptr)
            {
                error_at(span, "variant_unwrap expects enum variant tag as second argument");
                return std::nullopt;
            }

            if (variant->lhs != value_t->name)
            {
                error_at(span, "variant_unwrap enum mismatch between value and variant tag");
                return std::nullopt;
            }

            const auto enum_it = enums_.find(variant->lhs);
            // GCOVR_EXCL_START
            if (enum_it == enums_.end())
            {
                error_at(span, "unknown enum type '" + std::string(variant->lhs) + "'");
                return std::nullopt;
            }
            // GCOVR_EXCL_STOP

            const auto var_it = enum_it->second.variants.find(variant->rhs);
            if (var_it == enum_it->second.variants.end())
            {
                error_at(span, "unknown variant '" + std::string(variant->rhs) +
                                   "' for enum '" + std::string(variant->lhs) + "'");
                return std::nullopt;
            }

            if (!var_it->second.payload.has_value())
            {
                error_at(span, "variant_unwrap expects a payload-carrying variant");
                return std::nullopt;
            }

            return *var_it->second.payload;
        }

        // Explicit numeric conversions (issue #305 §5.2): `f32(e)` / `f64(e)` are
        // the ONLY way to move between Int, F32 and F64 — there is no implicit
        // conversion in either direction, and F32 <-> F64 (lossy one way) must be
        // spelled out. The float -> Int truncating conversion is computation-only
        // and out of scope here.
        if (callee_name == "f32" || callee_name == "f64")
        {
            if (!check_builtin_arity(1, callee_name))
            {
                return std::nullopt;
            }
            return check_numeric_conversion(callee_name, e.args[0], span);
        }

        const auto it = functions_.find(callee_name);
        if (it == functions_.end())
        {
            error_at(span, "unknown function '" + std::string(callee_name) + "'");
            return std::nullopt;
        }

        const auto& sig = it->second;
        // Builtin placeholder signatures may not match; only user functions are checked here.
        if (e.args.size() != sig.params.size())
        {
            error_at(span,
                     "wrong number of arguments for call to '" + std::string(callee_name) + "'");
            return std::nullopt;
        }

        // Ref-array aliasing (this ticket): checked once per call, ahead of
        // the per-argument type loop below (which only ever compares one
        // argument against its own parameter and cannot see across them).
        check_ref_arg_aliasing(e, callee_name, span);

        for (std::size_t i = 0; i < e.args.size(); ++i)
        {
            // The parameter's type contextually types a float literal argument.
            const auto arg_t = check_expr(e.args[i], sig.params[i]);
            if (!arg_t.has_value())
            {
                continue;
            }
            if (*arg_t != sig.params[i] &&
                !widens_to_int(arg_t->kind, sig.params[i].kind))
            {
                error_at(span,
                         "argument type mismatch for call to '" + std::string(callee_name) + "'");
            }
        }

        return sig.result;
    }

    // `f32(e)` / `f64(e)` (issue #305 §5.2): an explicit numeric conversion from
    // Int, F32 or F64. Every other argument type is a hard error, the result is
    // always the named float width, and the argument is checked under that width
    // so a float literal is typed by the conversion (`f32(1.5)` is F32).
    [[nodiscard]] std::optional<Type> check_numeric_conversion(std::string_view name,
                                                               const Expr& arg, Span span)
    {
        const TypeKind result_kind = name == "f32" ? TypeKind::F32 : TypeKind::F64;
        const auto arg_t = check_expr(arg, Type{.kind = result_kind});
        if (!arg_t.has_value())
        {
            return std::nullopt;
        }
        if (arg_t->kind != TypeKind::Int && !is_float_kind(arg_t->kind))
        {
            error_at(span, std::string(name) + " expects an Int, F32 or F64 argument, got " +
                               std::string(to_string(*arg_t)));
            return std::nullopt;
        }
        return Type{.kind = result_kind};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PhysExpr& e, Span span)
    {
        // Rule (1): the address must be a compile-time integer literal (decimal or hex).
        if (!is_constant_int_literal(e.lexeme))
        {
            error_at(span, "physical address must be a constant literal");
            return std::nullopt;
        }

        const auto elem_kind = phys_element_kind_from_name(e.element_kind);
        if (!elem_kind.has_value())
        {
            error_at(span, "unsupported Phys element kind '" + std::string(e.element_kind) +
                               "' (expected U8, U16, U32 or U64)");
            return std::nullopt;
        }

        return Type{.kind = TypeKind::Phys,
                    .name = "Phys",
                    .element_kind = *elem_kind,
                    .element_name = e.element_kind};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PhysReadExpr& e,
                                                      Span span)
    {
        // Rules (2)+(3): read() only inside `unsafe` and requires `cap phys.mem`.
        if (unsafe_depth_ == 0)
        {
            error_at(span, "physical memory access requires an unsafe block");
            return std::nullopt;
        }
        require_capability("phys.mem", span);

        if (e.base == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto base_t = check_expr(*e.base);
        if (!base_t.has_value())
        {
            return std::nullopt;
        }
        if (base_t->kind != TypeKind::Phys)
        {
            error_at(span, "read() can only be called on a Phys<T> value");
            return std::nullopt;
        }
        if (!base_t->element_kind.has_value()) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        // read() returns the element kind T.
        return Type{.kind = *base_t->element_kind, .name = base_t->element_name};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PhysWriteExpr& e,
                                                      Span span)
    {
        // Rules (2)+(3): write(v) only inside `unsafe` and requires `cap phys.mem`.
        if (unsafe_depth_ == 0)
        {
            error_at(span, "physical memory access requires an unsafe block");
            return std::nullopt;
        }
        require_capability("phys.mem", span);

        if (e.base == nullptr || e.value == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto base_t = check_expr(*e.base);
        if (!base_t.has_value())
        {
            return std::nullopt;
        }
        if (base_t->kind != TypeKind::Phys)
        {
            error_at(span, "write() can only be called on a Phys<T> value");
            return std::nullopt;
        }
        if (!base_t->element_kind.has_value()) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto value_t = check_expr(*e.value);
        if (!value_t.has_value())
        {
            return std::nullopt;
        }
        // Accept Int literals when writing to unsigned element kinds (e.g. `fb.write(0xFF8800)`
        // on Phys<U32>): the physical address space is little-endian byte-oriented and the
        // compiler range-checks at the freestanding target. Exact unsigned types must still match.
        const Type elem_type{.kind = *base_t->element_kind, .name = base_t->element_name};
        const bool int_literal_for_unsigned =
            (*value_t).kind == TypeKind::Int && is_phys_element_kind(*base_t->element_kind);
        if (*value_t != elem_type && !int_literal_for_unsigned)
        {
            error_at(span, "write() value type mismatch: expected " +
                               std::string(base_t->element_name) + ", got " +
                               std::string(to_string(*value_t)));
        }
        return Type{.kind = TypeKind::Unit};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PortIOExpr& e,
                                                      Span span)
    {
        // Rules (2)+(3): port I/O only inside `unsafe` and requires `cap phys.mem`,
        // mirroring the Phys<T> read()/write() gate. Ports have no address-range
        // fault model in the verifier, so no OOB obligation is introduced.
        if (unsafe_depth_ == 0)
        {
            error_at(span, "port I/O access requires an unsafe block");
            return std::nullopt;
        }
        require_capability("phys.mem", span);

        // Rule (1): the port must be an Int expression (issue #276). A
        // compile-time constant literal (decimal or hex) is the MVP baseline;
        // a `let`-bound base plus a constant offset (the virtio_net.c pattern)
        // is the runtime-port extension. Any other type is rejected.
        const auto port_t = check_expr(*e.port);
        if (!port_t.has_value())
        {
            return std::nullopt;
        }
        if (port_t->kind != TypeKind::Int)
        {
            error_at(span, "port I/O address must be an Int expression");
            return std::nullopt;
        }

        const std::string_view op = e.op;
        const bool is_out = op.rfind("port_out", 0) == 0;
        const bool is_word = op == "port_inw" || op == "port_outw";
        const bool is_long = op == "port_inl" || op == "port_outl";
        const TypeKind width_kind = is_long ? TypeKind::U32 : (is_word ? TypeKind::U16 : TypeKind::U8);

        if (!is_out)
        {
            // Reads (port_in*) take only the port; the parser never attaches a value.
            if (e.value != nullptr) // GCOVR_EXCL_LINE
            {
                return std::nullopt; // GCOVR_EXCL_LINE
            }
            return Type{.kind = width_kind};
        }

        // Writes (port_out*) take a value of the matching unsigned width. Int
        // literals are accepted (e.g. `port_outb(0x3F8, 0x48)`) mirroring the
        // Phys write() handling of hex/underscore constants.
        if (e.value == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto value_t = check_expr(*e.value);
        if (!value_t.has_value())
        {
            return std::nullopt;
        }
        const Type expected{.kind = width_kind};
        const bool int_literal_for_unsigned =
            value_t->kind == TypeKind::Int && is_phys_element_kind(width_kind);
        if (*value_t != expected && !int_literal_for_unsigned)
        {
            error_at(span, "port I/O value type mismatch for '" + std::string(op) +
                               "': expected " + std::string(to_string(expected)) + ", got " +
                               std::string(to_string(*value_t)));
            return std::nullopt;
        }
        return Type{.kind = TypeKind::Unit};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const RuntimePhysReadExpr& e, Span span)
    {
        // Rules (2)+(3): runtime phys reads only inside `unsafe` and require
        // `cap phys.mem`, mirroring the Phys<T> read()/write() and port I/O
        // gates. Trusted/opaque to the verifier: no address-range obligation
        // is introduced (the caller asserts the address is mapped via the
        // capability).
        if (unsafe_depth_ == 0)
        {
            error_at(span, "physical memory access requires an unsafe block");
            return std::nullopt;
        }
        require_capability("phys.mem", span);

        // Rule (1): the address is a general Int or U64 expression (issue
        // #279) — a runtime value such as the boot-stub-captured multiboot2
        // info base, optionally plus a mutable byte cursor. U64 is accepted
        // for reads of 64-bit pointer-shaped addresses (the mb2.c framebuffer
        // address field read back via this mechanism). Any other type is
        // rejected.
        if (e.addr == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto addr_t = check_expr(*e.addr);
        if (!addr_t.has_value())
        {
            return std::nullopt;
        }
        if (addr_t->kind != TypeKind::Int && addr_t->kind != TypeKind::U64)
        {
            error_at(span, "runtime phys read address must be an Int or U64 expression");
            return std::nullopt;
        }

        // The read returns the unsigned width named by the builtin:
        // phys_read_u8 -> U8, ..., phys_read_u64 -> U64.
        const TypeKind width_kind = (e.op == "phys_read_u8")   ? TypeKind::U8
                                    : (e.op == "phys_read_u16") ? TypeKind::U16
                                    : (e.op == "phys_read_u32") ? TypeKind::U32
                                                                : TypeKind::U64;
        return Type{.kind = width_kind};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const RuntimePhysWriteExpr& e, Span span)
    {
        // Rules (2)+(3): runtime phys writes only inside `unsafe` and require
        // `cap phys.mem`, mirroring the Phys<T> read()/write() and port I/O
        // gates. Trusted/opaque to the verifier: a write is a side effect with
        // no verifier axioms — nothing to prove, same as `Phys<T>.write()`
        // today, so no address-range obligation is introduced (the caller
        // asserts the address is mapped via the capability).
        if (unsafe_depth_ == 0)
        {
            error_at(span, "physical memory access requires an unsafe block");
            return std::nullopt;
        }
        require_capability("phys.mem", span);

        // Rule (1): the address is a general Int or U64 expression (issue
        // #285), mirroring the phys_read_* rule (issue #279) — a runtime value
        // such as the framebuffer base `fb_addr` discovered at boot, optionally
        // plus a mutable pixel cursor. U64 is accepted for 64-bit
        // pointer-shaped addresses. Any other type is rejected.
        if (e.addr == nullptr || e.value == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto addr_t = check_expr(*e.addr);
        if (!addr_t.has_value())
        {
            return std::nullopt;
        }
        if (addr_t->kind != TypeKind::Int && addr_t->kind != TypeKind::U64)
        {
            error_at(span, "runtime phys write address must be an Int or U64 expression");
            return std::nullopt;
        }

        // The value must be the unsigned width named by the builtin
        // (phys_write_u8 -> U8, ..., phys_write_u64 -> U64). An Int value is
        // accepted for unsigned widths (the literal-adaptation rule mirroring
        // Phys<T>.write() and port_out*: e.g. `phys_write_u32(fb, 0xFF8800)`).
        const TypeKind width_kind = (e.op == "phys_write_u8")   ? TypeKind::U8
                                    : (e.op == "phys_write_u16") ? TypeKind::U16
                                    : (e.op == "phys_write_u32") ? TypeKind::U32
                                                                 : TypeKind::U64;
        const auto value_t = check_expr(*e.value);
        if (!value_t.has_value())
        {
            return std::nullopt;
        }
        const Type expected{.kind = width_kind};
        const bool int_for_unsigned =
            value_t->kind == TypeKind::Int && is_phys_element_kind(width_kind);
        if (*value_t != expected && !int_for_unsigned)
        {
            error_at(span, "runtime phys write value type mismatch for '" +
                               std::string(e.op) + "': expected " +
                               std::string(to_string(expected)) + ", got " +
                               std::string(to_string(*value_t)));
            return std::nullopt;
        }
        // A write is a side effect: the expression's type is Unit.
        return Type{.kind = TypeKind::Unit};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const AddrOfExpr& e, Span span)
    {
        // Rules (2)+(3): address-of only inside `unsafe` and requires
        // `cap phys.mem`, mirroring the Phys<T> read()/write(), port I/O and
        // runtime phys read/write gates (issues #279/#285). The returned
        // address is trusted/opaque to the verifier — the caller asserts it
        // hands the address to a device that may DMA into it via the
        // capability.
        if (unsafe_depth_ == 0)
        {
            error_at(span, "address-of requires an unsafe block");
            return std::nullopt;
        }
        require_capability("phys.mem", span);

        // Rule (1): the target must be a plain array binding name — a
        // freestanding-local `let q: [T; N]` or a module-level `static`
        // (both resolve through lookup_var to TypeKind::Array). Grouping
        // parens are unwrapped (mirroring the IndexExpr base rule); indexed
        // elements, scalars and unknown names are rejected. This is exactly
        // "the address of ONE array I already own" (issue #286) — no element
        // addresses, no pointer arithmetic.
        if (e.target == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const Expr* target = e.target.get();
        while (const auto* g = std::get_if<GroupExpr>(&target->node))
        {
            target = g->inner.get();
        }
        const auto* target_name = std::get_if<NameExpr>(&target->node);
        if (target_name == nullptr)
        {
            error_at(span, "addr_of expects a fixed-size array binding "
                           "(e.g. addr_of(rx_buf)), not an element or expression");
            return std::nullopt;
        }
        const auto target_t = lookup_var(target_name->name);
        if (!target_t.has_value())
        {
            error_at(span, "unknown name '" + std::string(target_name->name) + "'");
            return std::nullopt;
        }
        if (target_t->kind != TypeKind::Array)
        {
            error_at(span, "addr_of expects a fixed-size array binding, got '" +
                               std::string(target_name->name) + "' of type " +
                               std::string(to_string(*target_t)));
            return std::nullopt;
        }

        // The address is an Int: the natural address type for the runtime
        // phys builtins (which accept Int or U64) and for the virtio PFN
        // arithmetic (`base >> 12`; U64 has no arithmetic model in the MVP).
        // A descriptor's U64 `addr` field is reachable via the Int -> U64
        // widening (issue #277).
        return Type{.kind = TypeKind::Int};
    }

    [[nodiscard]] std::optional<Type>
    check_expr_node(const RefArgExpr& e, Span span)
    {
        // `&a` / `&mut a` (this ticket): the target must be a plain array
        // binding name, resolving through lookup_var to TypeKind::Array —
        // the same rule as addr_of's target above, but for an ordinary
        // by-reference call argument rather than a raw address.
        const auto target_t = lookup_var(e.name);
        if (!target_t.has_value())
        {
            error_at(span, "unknown name '" + std::string(e.name) + "'");
            return std::nullopt;
        }
        if (target_t->kind != TypeKind::Array)
        {
            error_at(span, "'&'/'&mut' expects a fixed-size array binding, "
                           "got '" + std::string(e.name) + "' of type " +
                               std::string(to_string(*target_t)));
            return std::nullopt;
        }
        if (e.is_mut && immutable_globals_.contains(e.name))
        {
            error_at(span, "cannot pass '" + std::string(e.name) +
                               "' as '&mut': this array is immutable "
                               "(ingested or 'const')");
            return std::nullopt;
        }
        Type ref_t = *target_t;
        ref_t.is_ref = true;
        ref_t.is_mut = e.is_mut;
        return ref_t;
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const GroupExpr& e, Span,
                                                      std::optional<Type> float_hint)
    {
        return check_expr(*e.inner, float_hint);
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const StructLiteralExpr& e, Span span)
    {
        const auto it = structs_.find(e.type_name);
        if (it == structs_.end())
        {
            error_at(span, "unknown struct type '" + std::string(e.type_name) + "'");
            return std::nullopt;
        }

        std::unordered_set<std::string_view> seen;
        for (const auto& field : e.fields)
        {
            seen.insert(field.name);

            const auto f_it = it->second.fields.find(field.name);
            if (f_it == it->second.fields.end())
            {
                error_at(field.span, "unknown field '" + std::string(field.name) +
                                         "' for struct '" + std::string(e.type_name) + "'");
                (void)check_expr(*field.value);
                continue;
            }

            const auto init_t = check_expr(*field.value, f_it->second);
            if (!init_t.has_value())
            {
                continue;
            }

            if (*init_t != f_it->second)
            {
                const auto widen = u64_widening_from_int(f_it->second, *init_t, *field.value);
                if (widen.ok)
                {
                    // Int -> U64 widening (issue #277): a struct U64 field can
                    // be initialized from an Int-typed value or an Int literal
                    // (the vring descriptor `addr` shape).
                }
                else if (widen.is_literal)
                {
                    error_at(field.span, "U64 out of range: Int -> U64 widening requires "
                                         "0 <= value < 2^32 (4294967296)");
                }
                else
                {
                    error_at(field.span, "field '" + std::string(field.name) +
                                             "' type mismatch: expected " +
                                             std::string(to_string(f_it->second)) + ", got " +
                                             std::string(to_string(*init_t)));
                }
            }
        }

        std::vector<std::string_view> missing;
        missing.reserve(it->second.fields.size());
        for (const auto& [field_name, _] : it->second.fields)
        {
            if (!seen.contains(field_name))
            {
                missing.push_back(field_name);
            }
        }

        if (!missing.empty())
        {
            std::string msg =
                "struct literal for '" + std::string(e.type_name) + "' is missing required field";
            msg += (missing.size() == 1) ? " '" : "s: ";
            for (std::size_t i = 0; i < missing.size(); ++i)
            {
                if (missing.size() == 1)
                {
                    msg += std::string(missing[i]) + "'";
                }
                else
                {
                    if (i != 0)
                    {
                        msg += ", ";
                    }
                    msg += "'" + std::string(missing[i]) + "'";
                }
            }
            error_at(span, std::move(msg));
        }

        return Type{.kind = TypeKind::Struct, .name = e.type_name};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const ScopedNameExpr& e, Span span)
    {
        const auto enum_it = enums_.find(e.lhs);
        if (enum_it == enums_.end())
        {
            error_at(span, "unknown enum type '" + std::string(e.lhs) + "'");
            return std::nullopt;
        }

        const auto var_it = enum_it->second.variants.find(e.rhs);
        if (var_it == enum_it->second.variants.end())
        {
            error_at(span, "unknown variant '" + std::string(e.rhs) + "' for enum '" +
                               std::string(e.lhs) + "'");
            return std::nullopt;
        }

        if (var_it->second.payload.has_value())
        {
            error_at(span, "enum variant '" + std::string(e.lhs) + "::" + std::string(e.rhs) +
                               "' requires a payload; use " + std::string(e.lhs) +
                               "::" + std::string(e.rhs) + "(expr)");
            return std::nullopt;
        }

        return Type{.kind = TypeKind::Enum, .name = e.lhs};
    }
};

} // namespace

TypeCheckResult type_check(const curlee::parser::Program& program)
{
    return Checker().run(program);
}

} // namespace curlee::types
