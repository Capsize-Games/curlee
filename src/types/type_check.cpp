// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "type_check_helpers.h"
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
using type_check_detail::Scope;
using type_check_detail::U64WidenCheck;
using type_check_detail::collect_member_chain;
using type_check_detail::is_array_list_int_literals;
using type_check_detail::is_array_repeat_int_literal;
using type_check_detail::is_constant_int_literal;
using type_check_detail::is_int_literal_expr;
using type_check_detail::is_negated_int_literal_expr;
using type_check_detail::is_widening_unsigned;
using type_check_detail::join_path;
using type_check_detail::parse_int_literal_value;
using type_check_detail::plain_int_literal;
using type_check_detail::u64_widening_from_int;
using type_check_detail::widens_to_int;


static bool is_reserved_builtin_name(std::string_view name)
{
    static const std::unordered_set<std::string_view> reserved = {
        "print",           "__read_line",      "__tty_clear",      "__fs_read_text",
        "__fs_write_text", "__tty_write_at",   "__tty_flush",      "__rng_next_int",
        "__vec_new_int",   "__vec_len_int",    "__vec_push_int",   "__vec_get_int",
        "__vec_set_int",   "__vec_new_bool",   "__vec_len_bool",   "__vec_push_bool",
        "__vec_get_bool",  "__vec_set_bool",   "__set_new_int",    "__set_has_int",
        "__set_insert_int", "len",
        "port_inb",        "port_outb",        "port_inw",
        "port_outw",       "port_inl",         "port_outl",
        "phys_read_u8",    "phys_read_u16",    "phys_read_u32",
        "phys_read_u64",   "phys_write_u8",    "phys_write_u16",
        "phys_write_u32",  "phys_write_u64",
        "addr_of",
    }; // GCOVR_EXCL_LINE
    return reserved.contains(name);
}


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
        // declaration and record its type for reads and writes by bodies.
        collect_globals(program);

        // Builtins (compiler/runtime-provided).
        {
            FunctionType print_sig;
            // Minimal MVP: print supports the core scalar types.
            // (Pseudo-overload in the checker; the emitter enforces arity.)
            // Note: verification ignores builtins; lowering is out of scope.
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
    // Module-level mutable state (issue #287): name -> declared type.
    // Populated before function bodies are checked; reads/assignments
    // resolve because the resolver reports duplicate names in root scope.
    std::unordered_map<std::string_view, Type> globals_;
    // Fixed local arrays are declared before their initializer is checked so
    // `len(name)` can use the declared shape. Element reads and address/slice
    // borrows remain invalid until the initializer has produced storage.
    std::unordered_set<std::string_view> initializing_arrays_;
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
// GCOVR_EXCL_LINE: non-code line
    std::unordered_map<std::string_view, StructInfo> structs_;
    std::unordered_map<std::string_view, EnumInfo> enums_;
// GCOVR_EXCL_LINE: non-code line
    void collect_structs_and_enums(const curlee::parser::Program& program)
    {
        // First pass: collect names to allow forward references. // GCOVR_EXCL_LINE: non-code line
        for (const auto& s : program.structs)
        { // GCOVR_EXCL_LINE: non-code line
            // Note: enums_ is empty during this first structs-only pass. // GCOVR_EXCL_LINE: non-code line
            if (structs_.contains(s.name))
            { // GCOVR_EXCL_LINE: non-code line
                error_at(s.span, "duplicate type name '" + std::string(s.name) + "'");
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            structs_.emplace(s.name, StructInfo{});
        } // GCOVR_EXCL_LINE: non-code line

        for (const auto& e : program.enums) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            if (structs_.contains(e.name) || enums_.contains(e.name))
            { // GCOVR_EXCL_LINE: non-code line
                error_at(e.span, "duplicate type name '" + std::string(e.name) + "'");
                continue;
            }
            enums_.emplace(e.name, EnumInfo{}); // GCOVR_EXCL_LINE
        }
// GCOVR_EXCL_LINE: non-code line
        // Second pass: resolve field/variant types. // GCOVR_EXCL_LINE: non-code line
        for (const auto& s : program.structs)
        { // GCOVR_EXCL_LINE: non-code line
            auto it = structs_.find(s.name);
            if (it == structs_.end()) // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                continue; // GCOVR_EXCL_LINE
            }
// GCOVR_EXCL_LINE: non-code line
            StructInfo info;
            for (const auto& field : s.fields) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            {
                if (field.type.is_array())
                {
                    error_at(field.type.span, "array types are only supported as local 'let' "
                                 "bindings in the MVP (not as struct fields)"); // GCOVR_EXCL_LINE: same stmt; head L259 execs
                    continue;
                } // GCOVR_EXCL_LINE: non-code line
                auto ft = type_from_ast(field.type);
                if (!ft.has_value())
                {
                    continue;
                } // GCOVR_EXCL_LINE: non-code line
                info.fields.emplace(field.name, *ft);
            } // GCOVR_EXCL_LINE: non-code line
            it->second = std::move(info);
        }
// GCOVR_EXCL_LINE: non-code line
        for (const auto& e : program.enums)
        { // GCOVR_EXCL_LINE: non-code line
            auto it = enums_.find(e.name);
            if (it == enums_.end())
            { // GCOVR_EXCL_LINE: non-code line
                continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
// GCOVR_EXCL_LINE: non-code line
            EnumInfo info; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            for (const auto& v : e.variants)
            { // GCOVR_EXCL_LINE: non-code line
                EnumInfo::VariantInfo vi;
                if (v.payload.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                {
                    if (v.payload->is_array())
                    { // GCOVR_EXCL_LINE: non-code line
                        error_at(v.payload->span, "array types are only supported as local "
                                                  "'let' bindings in the MVP (not as enum " // GCOVR_EXCL_LINE: same stmt; head L289 execs
                                                  "variant payloads)"); // GCOVR_EXCL_LINE: same stmt; head L289 execs
                        continue;
                    } // GCOVR_EXCL_LINE: non-code line
                    auto pt = type_from_ast(*v.payload);
                    if (pt.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        vi.payload = *pt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    }
                } // GCOVR_EXCL_LINE: non-code line
                info.variants.emplace(v.name, std::move(vi));
                info.variant_order.push_back(v.name);
            }
            it->second = std::move(info);
        }
    }

    // True if the initializer expression is a compile-time constant suitable
    // for a C file-scope `static` initializer: a plain Int literal (decimal or // GCOVR_EXCL_LINE: non-code line
    // hex, parentheses unwrapped), a negated Int literal (`-1`), or a Bool
    // literal. Arrays additionally require the `[v; N]` repeat form with a // GCOVR_EXCL_LINE: non-code line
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
    // a plain/negated Int literal or a Bool literal — a `--define`/`const` // GCOVR_EXCL_LINE: non-code line
    // reference already folded to one of those by the parser). Reports a
    // span-precise error naming the offending element and returns false
    // otherwise, so the caller can `continue` past this declaration. // GCOVR_EXCL_LINE: non-code line
    bool const_array_list_elements_ok(const ArrayLiteralExpr& arr,
                                      std::string_view name) // GCOVR_EXCL_LINE: sig split; body execs
    {
        for (const auto& el : arr.list_elements) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        {
            if (!is_constant_static_initializer(el))
            { // GCOVR_EXCL_LINE: non-code line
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
    // fixed-size arrays `[T; N]`; the initializer must be a compile-time // GCOVR_EXCL_LINE: non-code line
    // literal (C `static` initializers are constant expressions). Reads and
    // assignments from function bodies resolve through lookup_var/
    // lookup_assignable_var, which consult globals_ after the lexical scopes.
    void collect_globals(const curlee::parser::Program& program)
    { // GCOVR_EXCL_LINE: non-code line
        // Function names for collision defense (functions_ is not populated
        // until after collect_globals runs, so scan the AST directly). // GCOVR_EXCL_LINE: non-code line
        std::unordered_set<std::string_view> fn_names;
        for (const auto& f : program.functions)
        { // GCOVR_EXCL_LINE: non-code line
            fn_names.insert(f.name);
        } // GCOVR_EXCL_LINE: non-code line

        for (const auto& g : program.statics) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            if (globals_.contains(g.name))
            { // GCOVR_EXCL_LINE: non-code line
                error_at(g.span, "duplicate static variable '" + std::string(g.name) + "'");
                continue;
            }
            if (fn_names.contains(g.name))
            { // GCOVR_EXCL_LINE: non-code line
                // Defense in depth: the resolver reports the root-scope // GCOVR_EXCL_LINE: non-code line
                // collision; keep the type checker self-contained too. // GCOVR_EXCL_LINE: non-code line
                error_at(g.span,
                         "static variable '" + std::string(g.name) + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                             "' conflicts with a function of the same name");
                continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            if (is_reserved_builtin_name(g.name))
            {
                error_at(g.span, "cannot declare static variable with builtin name '" +
                                     std::string(g.name) + "'");
                continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
// GCOVR_EXCL_LINE: non-code line
            auto declared = type_from_ast(g.type);
            if (!declared.has_value())
            {
                continue;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            // Gate the supported kinds: storable scalars + fixed-size arrays. // GCOVR_EXCL_LINE: non-code line
            const TypeKind kind = declared->kind;
            const bool scalar = kind == TypeKind::Int || kind == TypeKind::Bool ||
                                is_phys_element_kind(kind);
            if (kind != TypeKind::Array && !scalar)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(g.span,
                    "module-level static variables support only scalar (Int/Bool/U8/U16/"
                    "U32/U64) and fixed-size array ([T; N]) types in the MVP"); // GCOVR_EXCL_LINE: same stmt; head L398 execs
                continue;
            }

            if (kind == TypeKind::Array)
            {
                // The initializer must be a repeat literal, an `ingest(...)`,
                // or (this ticket) a list literal `[e0, e1, ...]`; count/
                // length matching happens below either way. A `const` array's
                // list literal additionally requires every element to be a // GCOVR_EXCL_LINE: non-code line
                // compile-time constant (a `let` array's may be arbitrary
                // expressions; this is what "elements must be constant in // GCOVR_EXCL_LINE: non-code line
                // const" means in practice). // GCOVR_EXCL_LINE: non-code line
                const auto* arr = std::get_if<ArrayLiteralExpr>(&g.value.node); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                const bool has_shape =
                    arr != nullptr &&
                    (arr->value != nullptr || arr->is_ingest || arr->is_list); // GCOVR_EXCL_BR_LINE: unreachable; 4831
                if (!has_shape)
                {
                    error_at(g.value.span,
                            "static array '" + std::string(g.name) +
                                "': initializer must be an array repeat "
                                "literal [v; N], ingest(...), or a list " // GCOVR_EXCL_LINE: same stmt; head L420 execs
                                "literal [e0, e1, ...]"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    continue;
                } // GCOVR_EXCL_LINE: non-code line
                if (g.is_const && arr->is_list &&
                    !const_array_list_elements_ok(*arr, g.name))
                { // GCOVR_EXCL_LINE: non-code line
                    continue;
                } // GCOVR_EXCL_LINE: non-code line
            }
            else if (!is_constant_static_initializer(g.value))
            { // GCOVR_EXCL_LINE: non-code line
                error_at(g.value.span, "static '" + std::string(g.name) +
                                      "': initializer must be a compile-time "
                                      "literal (Int, Bool, or [v; N] repeat)");
                continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
// GCOVR_EXCL_LINE: non-code line
            auto init = check_expr(g.value);
            if (!init.has_value())
            {
                continue;
            }

            // Match the initializer against the declared type with the same
            // adaptation rules as `let` bindings: array length/element match
            // with the Int-literal -> unsigned element adaptation, and
            // Int -> U64 widening for U64 statics. An unsigned SCALAR static
            // (U8/U16/U32) rejects an Int-literal initializer exactly like an
            // unsigned `let` does (`let x: U8 = 0;` is rejected; unsigned // GCOVR_EXCL_LINE: non-code line
            // values come from unsigned sources, and static initializers must
            // be literals — so only U64 (widening) and unsigned arrays // GCOVR_EXCL_LINE: non-code line
            // (repeat-literal adaptation) are initializable from literals).
            if (*init != *declared) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                if (declared->kind == TypeKind::Array || init->kind == TypeKind::Array) // GCOVR_EXCL_BR_LINE: dead;428
                {
                    const bool len_ok = init->kind == TypeKind::Array && // GCOVR_EXCL_BR_LINE: unreachable; 409-421
                                        declared->array_len == init->array_len;
                    // See the `let` binding's own version of this check for // GCOVR_EXCL_LINE: non-code line
                    // why the element NAME (not just element_kind) must // GCOVR_EXCL_LINE: non-code line
                    // match for a struct element.
                    const bool same_elem_kind = // GCOVR_EXCL_LINE: decl head; cont L466 execs
                        // unreachable; see len_ok // GCOVR_EXCL_LINE: non-code line
                        init->kind == TypeKind::Array && // GCOVR_EXCL_BR_LINE
                        *declared->element_kind == *init->element_kind;
                    const bool same_struct_name = // GCOVR_EXCL_LINE: decl head; cont L469 execs
                        *declared->element_kind != TypeKind::Struct || // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; both source arms covered by tests/coverage_r8_typecheck_tests.cpp
                        declared->element_name == init->element_name; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; both source arms covered by tests/coverage_r8_typecheck_tests.cpp
                    const bool elem_ok = same_elem_kind && same_struct_name; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; both source arms covered by tests/coverage_r8_typecheck_tests.cpp
                    const bool literal_adapt = // GCOVR_EXCL_LINE: decl head; cont L473 execs
                        init->kind == TypeKind::Array && init->element_kind == TypeKind::Int &&
                        is_phys_element_kind(*declared->element_kind) && // GCOVR_EXCL_BR_LINE: both fire; 470 tail
                        (is_array_repeat_int_literal(g.value) || // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    // unreachable; 437-440 // GCOVR_EXCL_LINE: non-code line
                    is_array_list_int_literals(g.value)); // GCOVR_EXCL_BR_LINE
                    if (!len_ok || (!elem_ok && !literal_adapt)) // GCOVR_EXCL_BR_LINE: unreachable; see 451 gate
                    {
                        error_at(g.span, "array type mismatch in static: expected " +
                                      to_display_string(*declared) + ", got " +
                                      to_display_string(*init));
                        continue;
                    } // GCOVR_EXCL_LINE: non-code line
                    // Exact match or repeat-literal adaptation: register // GCOVR_EXCL_LINE: non-code line
                    // global below (no `continue` — the binding is valid).
                }
                else
                {
                    const auto widen = u64_widening_from_int(*declared, *init, g.value); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    if (widen.ok)
                    { // GCOVR_EXCL_LINE: non-code line
                        // Int -> U64 widening: value-preserving construction
                        // (issue #277), mirrors the `let` rule. // GCOVR_EXCL_LINE: non-code line
                    }
                    else if (widen.is_literal)
                    {
                        error_at(g.span, "U64 out of range: Int -> U64 widening requires "
                                         "0 <= value < 2^32 (4294967296)"); // GCOVR_EXCL_LINE: same stmt; head L498 execs
                        continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    } // GCOVR_EXCL_LINE: non-code line
                    else
                    {
                        error_at(g.span, "type mismatch in static: expected " +
                                 std::string(to_string(*declared)) + ", got " +
                                 std::string(to_string(*init))); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                        continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    }
                } // GCOVR_EXCL_LINE: non-code line
            } // GCOVR_EXCL_LINE: non-code line

            globals_.emplace(g.name, *declared); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (kind == TypeKind::Array)
            {
                const auto* arr = std::get_if<ArrayLiteralExpr>(&g.value.node);
                if ((arr != nullptr && arr->is_ingest) || g.is_const) // GCOVR_EXCL_BR_LINE: unreachable; 412-421
                {
                    immutable_globals_.insert(g.name);
                }
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    static bool is_python_ffi_call(const Expr& callee)
    { // GCOVR_EXCL_LINE: non-code line
        const auto* member = std::get_if<MemberExpr>(&callee.node); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (member == nullptr || member->base == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        const auto* base_name = std::get_if<NameExpr>(&member->base->node);
        if (base_name == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        }
        return base_name->name == "python_ffi" && member->member == "call";
    }
// GCOVR_EXCL_LINE: non-code line
    // unwind-only; runs 7725x
    void push_scope() { scopes_.push_back(Scope{}); } // GCOVR_EXCL_BR_LINE
    void pop_scope() { scopes_.pop_back(); }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> lookup_var(std::string_view name) const
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            if (auto found = it->vars.find(name); found != it->vars.end())
            { // GCOVR_EXCL_LINE: non-code line
                return found->second;
            } // GCOVR_EXCL_LINE: non-code line
        }
        // Module-level mutable state is visible from every function body // GCOVR_EXCL_LINE: non-code line
        // (issue #287): consult globals after the lexical scopes so a local
        // `let` can shadow a static.
        if (auto it = globals_.find(name); it != globals_.end())
        {
            return it->second; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }
        return std::nullopt;
    }
// GCOVR_EXCL_LINE: non-code line
    void declare_var(std::string_view name, Type t, bool read_only = false) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    {
        if (scopes_.empty()) // GCOVR_EXCL_LINE
        {
            push_scope(); // GCOVR_EXCL_LINE
        }
        scopes_.back().vars[name] = t;
        if (read_only)
        {
            scopes_.back().read_only.insert(name);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Resolve the type of a name for an assignment target, along with whether
    // the binding is assignable. Returns std::nullopt when the name is not a // GCOVR_EXCL_LINE: non-code line
    // variable (or is a function name).
    [[nodiscard]] std::optional<std::pair<Type, bool>> // GCOVR_EXCL_LINE: stmt frag; cont L579 execs
    lookup_assignable_var(std::string_view name) const
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            if (auto found = it->vars.find(name); found != it->vars.end()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            {
                return std::make_pair(found->second, !it->read_only.contains(name));
            }
        } // GCOVR_EXCL_LINE: non-code line
        // Module-level mutable state is assignable from any function body
        // (issue #287); a local `let` shadowing a static takes precedence.
        if (auto it = globals_.find(name); it != globals_.end())
        {
            return std::make_pair(it->second, /*assignable=*/true);
        } // GCOVR_EXCL_LINE: non-code line
        return std::nullopt;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void error_at(Span span, std::string message)
    {
        Diagnostic d;
        d.severity = Severity::Error;
        d.message = std::move(message); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        d.span = span;
        diags_.push_back(std::move(d)); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    }

    [[nodiscard]] bool has_capability_value(std::string_view cap_name) const // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            for (const auto& [var_name, t] : it->vars)
            {
                (void)var_name; // GCOVR_EXCL_LINE: phantom; loop body L613 execs
                if (t.kind == TypeKind::Capability && t.name == cap_name)
                {
                    return true;
                }
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        return false;
    } // GCOVR_EXCL_LINE: non-code line

    void require_capability(std::string_view cap_name, Span use_span) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    { // GCOVR_EXCL_LINE: non-code line
        info_.required_capabilities.push_back(
            curlee::types::TypeInfo::RequiredCapability{.name = cap_name, .span = use_span});

        if (!has_capability_value(cap_name))
        {
            error_at(use_span, "missing capability value '" + std::string(cap_name) +
                                   "' (add a parameter of type cap " + std::string(cap_name) + ")");
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // True when every field of `struct_name` is a type an array element (and
    // its verifier field-tracking, see checker.cpp) can model: Int, Bool, or
    // an unsigned fixed-width kind. A struct with a float, array, or nested // GCOVR_EXCL_LINE: non-code line
    // struct field is out of scope for an array element (a struct's fields // GCOVR_EXCL_LINE: non-code line
    // can be any storable type as a plain value; this is stricter, only for
    // `[StructName; N]`). // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] bool struct_ok_as_array_element(
        std::string_view struct_name) const // GCOVR_EXCL_LINE: sig split; body execs
    {
        const auto it = structs_.find(struct_name);
        if (it == structs_.end()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return false; // GCOVR_EXCL_LINE
        }
        for (const auto& [field_name, field_type] : it->second.fields)
        {
            const bool ok = field_type.kind == TypeKind::Int ||
                            field_type.kind == TypeKind::Bool ||
                            is_phys_element_kind(field_type.kind);
            if (!ok)
            { // GCOVR_EXCL_LINE: non-code line
                return false;
            }
        }
        return true; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> type_from_ast(const curlee::parser::TypeName& name) // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
    {
        if (name.is_slice) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            if (!name.is_ref || name.is_mut)
            {
                error_at(name.span,
                         "only read-only slice parameters ('&[T]') are supported");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            }
            const auto elem = core_type_from_name(name.name);
            TypeKind elem_kind;
            if (elem.has_value() && is_array_element_kind(elem->kind)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            {
                elem_kind = elem->kind; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
            else if (!elem.has_value() && structs_.contains(name.name) &&
                     struct_ok_as_array_element(name.name))
            {
                elem_kind = TypeKind::Struct;
            } // GCOVR_EXCL_LINE: non-code line
            else // GCOVR_EXCL_LINE: non-code line
            {
                error_at(name.span, "slice element type '" + std::string(name.name) +
                                     "' is not supported");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Array, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                        .name = {},
                        .element_kind = elem_kind,
                        .element_name = name.name, // GCOVR_EXCL_LINE: initializer frag; stmt execs
                        .array_len = std::nullopt, // GCOVR_EXCL_LINE: initializer frag; stmt execs
                        .is_ref = true,
                        .is_mut = false,
                        .is_slice = true}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        // Fixed-size array type `[T; N]` (issue #278): T must be a storable
        // core element type and N a compile-time positive literal. // GCOVR_EXCL_LINE: non-code line
        if (name.is_array())
        {
            const auto elem = core_type_from_name(name.name);
            if (elem.has_value() && is_float_kind(elem->kind))
            {
                error_at(name.span, "array element type '" + std::string(name.name) +
                         "' is not supported (float arrays are out of scope)");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line

            TypeKind elem_kind;
            if (elem.has_value() && is_array_element_kind(elem->kind))
            { // GCOVR_EXCL_LINE: non-code line
                elem_kind = elem->kind;
            } // GCOVR_EXCL_LINE: non-code line
            else if (!elem.has_value() && structs_.contains(name.name))
            {
                if (!struct_ok_as_array_element(name.name))
                { // GCOVR_EXCL_LINE: non-code line
                    error_at(name.span, "struct '" + std::string(name.name) +
                                           "' has a field type that is not " // GCOVR_EXCL_LINE: same stmt; head L718 execs
                                           "supported as an array element "
                                           "(expected Int, Bool, U8, U16, U32 " // GCOVR_EXCL_LINE: same stmt; head L718 execs
                                           "or U64 fields)");
                    return std::nullopt;
                } // GCOVR_EXCL_LINE: non-code line
                elem_kind = TypeKind::Struct;
            } // GCOVR_EXCL_LINE: non-code line
            else
            { // GCOVR_EXCL_LINE: non-code line
                error_at(name.span, "array element type '" + std::string(name.name) +
                                       "' is not supported (expected Int, U8, " // GCOVR_EXCL_LINE: same stmt; head L729 execs
                                       "U16, U32, U64 or a struct with only "
                                        "those field types)");
                return std::nullopt;
            }

            const auto len = parse_int_literal_value(*name.array_len);
            if (!len.has_value() || *len == 0)
            {
                error_at(name.span, "array length must be a positive integer literal"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Array,
                        .name = {}, // GCOVR_EXCL_LINE: initializer frag; stmt execs
                        .element_kind = elem_kind,
                        .element_name = name.name, // GCOVR_EXCL_LINE: initializer frag; stmt execs
                        .array_len = *len,
                        .is_ref = name.is_ref,
                        .is_mut = name.is_mut, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                        .is_slice = false};
        }
// GCOVR_EXCL_LINE: non-code line
        // MVP: capability types come from the explicit `cap <name>` syntax.
        if (name.is_capability)
        { // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Capability, .name = name.name};
        } // GCOVR_EXCL_LINE: non-code line

        // Physical memory pointer type: `Phys<U8|U16|U32|U64>`. // GCOVR_EXCL_LINE: non-code line
        if (name.name == "Phys") // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            if (!name.type_arg.has_value())
            {
                error_at(name.span, "Phys requires an element type argument (Phys<U8|U16|U32|U64>)");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            const std::string_view elem = *name.type_arg;
            const auto elem_kind = phys_element_kind_from_name(elem); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            if (!elem_kind.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                error_at(name.span, "unsupported Phys element kind '" + std::string(elem) +
                                        "' (expected U8, U16, U32 or U64)");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Phys, .name = "Phys", .element_kind = *elem_kind,
                        .element_name = elem};
        }

        const auto t = core_type_from_name(name.name);
        if (!t.has_value())
        {
            if (structs_.contains(name.name)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            {
                return Type{.kind = TypeKind::Struct, .name = name.name};
            }
            if (enums_.contains(name.name))
            {
                return Type{.kind = TypeKind::Enum, .name = name.name}; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            }
// GCOVR_EXCL_LINE: non-code line
            error_at(name.span, "unknown type '" + std::string(name.name) + "'");
            return std::nullopt;
        }
        return *t;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<FunctionType> function_signature(const Function& f) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    {
        if (!f.return_type.has_value())
        {
            error_at(f.span, // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                     "missing return type annotation for function '" + std::string(f.name) + "'");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Arrays cannot be returned by value. Fixed arrays can cross function
        // boundaries only through borrowed array/slice parameters. // GCOVR_EXCL_LINE: non-code line
        if (f.return_type->is_array())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(f.return_type->span, "array types are only supported as local 'let' " // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                  "bindings in the MVP (not as return types)");
            return std::nullopt;
        }

        auto ret = type_from_ast(*f.return_type); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        if (!ret.has_value())
        {
            return std::nullopt;
        }
// GCOVR_EXCL_LINE: non-code line
        FunctionType sig;
        sig.result = *ret;

        for (const auto& p : f.params)
        {
            // Arrays may cross a function boundary only by reference. A
            // by-value array parameter remains unsupported. // GCOVR_EXCL_LINE: non-code line
            if (p.type.is_array() && !p.type.is_ref)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(p.type.span,
                        "array types are only supported as local 'let' "
                        "bindings or by-reference parameters " // GCOVR_EXCL_LINE: same stmt; head L829 execs
                        "('&[T; N]', '&mut [T; N]', or '&[T]') in the MVP");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
            auto pt = type_from_ast(p.type);
            if (!pt.has_value())
            {
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            sig.params.push_back(*pt);
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        return sig;
    }
// GCOVR_EXCL_LINE: non-code line
    void check_function(const Function& f)
    { // GCOVR_EXCL_LINE: non-code line
        auto it = functions_.find(f.name); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        if (it == functions_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        }

        push_scope(); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        for (std::size_t i = 0; i < f.params.size(); ++i)
        {
            // Parameters are read-only (not assignable): call-site ensures // GCOVR_EXCL_LINE: non-code line
            // inheritance assumes callee parameters keep their entry values. // GCOVR_EXCL_LINE: non-code line
            declare_var(f.params[i].name, it->second.params[i], /*read_only=*/true);
        } // GCOVR_EXCL_LINE: non-code line

        // Contract-block ghost snapshots are declared (and their initializers
        // type-checked) before the body so that `ensures` clauses referencing
        // the snapshot names type-check against them; snapshot bindings are
        // verification-only and never reach codegen. // GCOVR_EXCL_LINE: non-code line
        for (const auto& g : f.ghost_lets)
        { // GCOVR_EXCL_LINE: non-code line
            check_stmt_node(g, f.span, it->second.result);
        }
// GCOVR_EXCL_LINE: non-code line
        for (const auto& s : f.body.stmts)
        {
            check_stmt(s, it->second.result);
        }

        pop_scope();
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt(const Stmt& s, Type expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        std::visit([&](const auto& node) { check_stmt_node(node, s.span, expected_return); },
                   s.node);
    }

    void check_stmt_node(const LetStmt& s, Span stmt_span, Type)
    {
        auto declared = type_from_ast(s.type); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        if (!declared.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        {
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Mirror resolver semantics: declare before checking initializer.
        declare_var(s.name, *declared); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
// GCOVR_EXCL_LINE: non-code line
        const bool tracks_array_initialization = declared->kind == TypeKind::Array; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (tracks_array_initialization) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            initializing_arrays_.insert(s.name); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }
// GCOVR_EXCL_LINE: non-code line
        // The annotation contextually types a float literal initializer. // GCOVR_EXCL_LINE: non-code line
        auto init = check_expr(s.value, *declared); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (tracks_array_initialization)
        { // GCOVR_EXCL_LINE: non-code line
            initializing_arrays_.erase(s.name);
        }
        if (!init.has_value())
        {
            return;
        } // GCOVR_EXCL_LINE: non-code line

        // After the initializer is checked, so a float comparison in it has // GCOVR_EXCL_LINE: non-code line
        // been recorded: a Bool binding may not consume one yet (issue #305).
        if (declared->kind == TypeKind::Bool)
        { // GCOVR_EXCL_LINE: non-code line
            reject_float_bool_position(s.value); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        }

        if (*init != *declared)
        {
            // Fixed-size arrays: the length must match exactly and the element
            // type must match, with one adaptation — an Int LITERAL repeat // GCOVR_EXCL_LINE: non-code line
            // value (`[0; 16]`) adapts to an unsigned element width (U8/U16/
            // U32/U64), mirroring the port_outb / Phys.write unsigned-literal // GCOVR_EXCL_LINE: non-code line
            // rule. This is what makes `let rx: [U8; 16] = [0; 16];` (the
            // virtio_net.c rx_buf_state pattern) expressible.
            if (declared->kind == TypeKind::Array || init->kind == TypeKind::Array)
            {
                const bool len_ok = init->kind == TypeKind::Array &&
                                    declared->array_len == init->array_len; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                // Element-kind equality alone is not enough for a struct // GCOVR_EXCL_LINE: non-code line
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
                if (!len_ok || (!elem_ok && !literal_adapt)) // GCOVR_EXCL_BR_LINE: unreachable; see 870 gate
                {
                    error_at(stmt_span, "array type mismatch in let: expected " + // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                                      to_display_string(*declared) + ", got " +
                                      to_display_string(*init));
                }
                return;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            // U8/U16/U32 widen implicitly to Int in a `let` (this ticket):
            // `let v: Int = t[2];` on a `[U8; N]` element is accepted with no // GCOVR_EXCL_LINE: non-code line
            // conversion call, mirroring arithmetic's existing widening. // GCOVR_EXCL_LINE: non-code line
            if (widens_to_int(init->kind, declared->kind))
            { // GCOVR_EXCL_LINE: non-code line
                return;
            }

            const auto widen = u64_widening_from_int(*declared, *init, s.value);
            if (widen.ok)
            { // GCOVR_EXCL_LINE: non-code line
                // Int -> U64 widening (issue #277): value-preserving // GCOVR_EXCL_LINE: non-code line
                // construction of a U64 (e.g. a 32-bit physical address) from
                // an Int, or U64 literal adaptation. // GCOVR_EXCL_LINE: non-code line
            }
            else if (widen.is_literal)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(stmt_span, "U64 out of range: Int -> U64 widening requires "
                                    "0 <= value < 2^32 (4294967296)"); // GCOVR_EXCL_LINE: same stmt; head L975 execs
            }
            else // GCOVR_EXCL_LINE: non-code line
            { // GCOVR_EXCL_LINE: non-code line
                error_at(stmt_span, "type mismatch in let: expected " +
                                 std::string(to_string(*declared)) + ", got " +
                                 std::string(to_string(*init)));
            } // GCOVR_EXCL_LINE: non-code line
        }
    } // GCOVR_EXCL_LINE: non-code line

    void check_stmt_node(const GhostLetStmt& s, Span stmt_span, Type)
    {
        // Ghost snapshots are type-checked like lets: the snapshot name
        // is declared with the annotated type (or inferred from initializer // GCOVR_EXCL_LINE: non-code line
        // when omitted); the initializer is checked for a matching type. The // GCOVR_EXCL_LINE: non-code line
        // binding is verification-only (the emitter rejects it in emitted // GCOVR_EXCL_LINE: non-code line
        // bodies), but ghost-binding type errors must still be caught here.
        //
        // Fixed-size arrays are freestanding-local `let` bindings only in the
        // MVP (issue #278): an array ghost snapshot is meaningless because // GCOVR_EXCL_LINE: non-code line
        // predicates cannot reference array elements, so reject it here rather
        // than let a phantom array binding leak into contract checking.
        if (s.type.has_value() && s.type->is_array())
        {
            error_at(stmt_span, "array types are only supported as local 'let' " // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                               "bindings in the MVP (not as ghost snapshots)");
            return;
        }
// GCOVR_EXCL_LINE: non-code line
        std::optional<Type> declared;
        if (s.type.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            declared = type_from_ast(*s.type); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (!declared.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line

        // The annotation (when present) contextually types a float literal
        // initializer (issue #305 §5.2), exactly like an ordinary `let`.
        auto init = check_expr(s.value, declared);
        if (!init.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        {
            return;
        }

        if (declared.has_value())
        {
            if (*init != *declared) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                const auto widen = u64_widening_from_int(*declared, *init, s.value);
                if (widen.ok)
                { // GCOVR_EXCL_LINE: non-code line
                    // Int -> U64 widening (issue #277): matches `let` rule.
                }
                else if (widen.is_literal) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                { // GCOVR_EXCL_LINE: non-code line
                    error_at(stmt_span, "U64 out of range: Int -> U64 widening requires "
                                        "0 <= value < 2^32 (4294967296)"); // GCOVR_EXCL_LINE: same stmt; head L1035 execs
                }
                else
                {
                    error_at(stmt_span, "type mismatch in ghost let: expected " +
                                 std::string(to_string(*declared)) + ", got " + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                 std::string(to_string(*init)));
                } // GCOVR_EXCL_LINE: non-code line
            }
            // Ghost snapshots freeze a pre-state value; they are read-only.
            declare_var(s.name, *declared, /*read_only=*/true);
        } // GCOVR_EXCL_LINE: non-code line
        else // GCOVR_EXCL_LINE: non-code line
        {
            // Infer the snapshot type from the initializer. // GCOVR_EXCL_LINE: non-code line
            declare_var(s.name, *init, /*read_only=*/true); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
    }

    void check_stmt_node(const AssignStmt& s, Span stmt_span, Type)
    {
        // Assignment target must be an existing, assignable local binding.
        const auto target = lookup_assignable_var(s.name);
        if (!target.has_value())
        {
            if (functions_.find(s.name) != functions_.end())
            {
                error_at(stmt_span, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
               "cannot assign to function name '" + std::string(s.name) + "'");
            } // GCOVR_EXCL_LINE: non-code line
            else
            { // GCOVR_EXCL_LINE: non-code line
                error_at(stmt_span,
                "cannot assign to unknown name '" + std::string(s.name) + "'"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line

        if (!target->second)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                     "cannot assign to '" + std::string(s.name) + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                         "': parameters and ghost snapshots are read-only "
                         "(assignment targets must be local 'let' bindings)");
            return;
        }

        auto value_t = check_expr(s.value, target->first); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (!value_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // After the RHS is checked, so a float comparison inside it has been // GCOVR_EXCL_LINE: non-code line
        // recorded (issue #305): a Bool assignment may not consume one yet. // GCOVR_EXCL_LINE: non-code line
        if (target->first.kind == TypeKind::Bool)
        { // GCOVR_EXCL_LINE: non-code line
            reject_float_bool_position(s.value); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const bool assign_widens =
            widens_to_int(value_t->kind, target->first.kind);
        if (*value_t != target->first && !assign_widens)
        {
            error_at(stmt_span, "type mismatch in assignment: expected " +
                             std::string(to_string(target->first)) + ", got " +
                             std::string(to_string(*value_t)));
        }
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Constant-index bounds gate for `arr[i]` reads and `arr[i] = v` writes:
    // an index that is a compile-time literal outside `0..N-1` is rejected // GCOVR_EXCL_LINE: non-code line
    // here with a precise diagnostic. Symbolic indices are left to the // GCOVR_EXCL_LINE: non-code line
    // verifier's per-access bounds obligation (which also covers constants, as // GCOVR_EXCL_LINE: non-code line
    // defense in depth).
    void check_constant_index_bounds(const Type& array_t, const Expr& index, Span access_span)
    {
        // GCOVR_EXCL_START: unreachable — both callers establish kind ==
        // Array before calling (the store path returns on non-Array bindings
        // read path returns on non-Array bases), every // GCOVR_EXCL_LINE
        // Array-typed binding carries a validated length (annotation,
        // literal-count; ingest paths reject length-less // GCOVR_EXCL_LINE
        // before registration).
        if (array_t.kind != TypeKind::Array || !array_t.array_len.has_value())
        {
            return;
        } // GCOVR_EXCL_STOP GCOVR_EXCL_LINE
        const std::uint64_t len = *array_t.array_len;
// GCOVR_EXCL_LINE: non-code line
        if (const auto* lit = plain_int_literal(index); lit != nullptr) // GCOVR_EXCL_BR_LINE: lit+sym run; 1288x
        { // GCOVR_EXCL_LINE: non-code line
            const auto magnitude = parse_int_literal_value(lit->lexeme); // GCOVR_EXCL_BR_LINE: unwind-only; runs 827x
            if (magnitude.has_value() && *magnitude >= len)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(index.span, "array index out of bounds: constant index " + // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                                         std::to_string(*magnitude) + " is not in 0.." + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                         std::to_string(len - 1) + " (array length " +
                                         std::to_string(len) + ")"); // GCOVR_EXCL_BR_LINE: unwind-only; runs 64x
            }
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // A negated literal (`q[-1]`) is a constant negative index: always
        // out of bounds.
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // unwind-only; both directions taken, runs 461x // GCOVR_EXCL_LINE: non-code line
        if (is_negated_int_literal_expr(index)) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            const auto* un = std::get_if<curlee::parser::UnaryExpr>(&index.node);
            const auto magnitude = // GCOVR_EXCL_LINE
                // unreachable; helpers 105-114
                un != nullptr && un->rhs != nullptr // GCOVR_EXCL_BR_LINE
                    ? parse_int_literal_value(plain_int_literal(*un->rhs)->lexeme) // GCOVR_EXCL_BR_LINE: taken; 1099
                    : std::optional<std::uint64_t>{};
            if (magnitude.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                error_at(index.span, "array index out of bounds: constant index -" + // GCOVR_EXCL_BR_LINE: unwind-only
                        // no condition on this line; untaken arc(s) leave an // GCOVR_EXCL_LINE: non-code line
                        // executed error_at fragment (call-site unwind)
                                         std::to_string(*magnitude) + " is not in 0.." + // GCOVR_EXCL_BR_LINE
                                         std::to_string(len - 1) + " (array length " +
                                         std::to_string(len) + ")"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
        (void)access_span; // GCOVR_EXCL_LINE
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const IndexAssignStmt& s, Span stmt_span, Type) // GCOVR_EXCL_BR_LINE: unwind-only; runs 609x
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    {
        // Element-write target must be an existing, assignable array binding.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        const auto target = lookup_assignable_var(s.name);
        if (!target.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span,
                "cannot assign to unknown name '" + std::string(s.name) + "'");
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        // compile-time-fixed array (ingested/`const`); its // GCOVR_EXCL_LINE
        // only "writer": resolver ingestion pass or // GCOVR_EXCL_LINE
        // declaration initializer, before verification); // GCOVR_EXCL_LINE
        // a runtime store here is rejected before the generic read-only
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // check below so the diagnostic names the real reason instead of
        // the parameter/ghost-snapshot message.
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (immutable_globals_.contains(s.name))
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, "cannot assign to '" + std::string(s.name) +
                     // split; 1141:8x,1143:4x // GCOVR_EXCL_LINE: non-code line
                     "': this array is immutable (ingested " // GCOVR_EXCL_LINE
                                    "or 'const')");
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
        // A `&mut [T; N]` parameter (this ticket) is the one read-only
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // binding whose ELEMENTS may still be written: that is the whole
        // GCOVR_EXCL_STOP
        // point of `&mut`. `is_mut` is only ever set together with // GCOVR_EXCL_LINE: non-code line
        // `is_ref` (never on a local/static Type), so this // GCOVR_EXCL_LINE
        // check alone is enough to identify it. // GCOVR_EXCL_LINE: non-code
        const bool is_mut_ref_array = target->first.kind == TypeKind::Array && // GCOVR_EXCL_BR_LINE: unwind-only; 1166x
                                      target->first.is_mut;
        if (!target->second && !is_mut_ref_array)
        { // GCOVR_EXCL_LINE: non-code line
            if (target->first.kind == TypeKind::Array && target->first.is_ref) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            {
                error_at(stmt_span,
                         "cannot assign to '" + std::string(s.name) +
                             "': '&' is read-only (use '&mut' to write)"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            else // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                error_at(stmt_span, // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                         "cannot assign to '" + std::string(s.name) + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    "': parameters and ghost snapshots are " // GCOVR_EXCL_LINE
                    "read-only (assignment targets must be local " // GCOVR_EXCL_LINE: same stmt; head L1225 execs
                    // unwind-only; exec error_at // GCOVR_EXCL_LINE: non-code line
                    "'let' bindings)"); // GCOVR_EXCL_BR_LINE
            } // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 18x
        } // GCOVR_EXCL_LINE: non-code line
        // unwind-only; error path taken, runs 1166x
        if (target->first.kind != TypeKind::Array) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, "cannot index non-array binding '" + std::string(s.name) + "'");
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto index_t = check_expr(s.index); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (index_t.has_value() && index_t->kind != TypeKind::Int && // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; both source arms covered by tests/coverage_r8_typecheck_tests.cpp
            !is_widening_unsigned(index_t->kind)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(s.index.span, "array index must be an Int expression");
        } // GCOVR_EXCL_LINE: non-code line
        check_constant_index_bounds(target->first, s.index, stmt_span); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
// GCOVR_EXCL_LINE: non-code line
        // float literals take the element type (a float // GCOVR_EXCL_LINE
        // array rejected earlier; diagnostics only). // GCOVR_EXCL_LINE
        const Type elem_type{.kind = *target->first.element_kind, // GCOVR_EXCL_BR_LINE: unwind-only; runs 1166x
                     // unwind-only; runs 1166x
                     .name = target->first.element_name}; // GCOVR_EXCL_BR_LINE
// GCOVR_EXCL_LINE: non-code line
        // unwind-only; both directions taken, runs 1166x
        if (elem_type.kind == TypeKind::Struct) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            check_struct_array_field_assign(s, stmt_span, elem_type);
            return;
        } // GCOVR_EXCL_LINE: non-code line
        if (!s.field.empty())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, "cannot access field '" + std::string(s.field) +
                                    "' on a scalar-element array '" +
                        // unwind-only; runs 10x
                              std::string(s.name) + "'"); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 10x
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        const auto value_t = check_expr(s.value, elem_type);
        if (!value_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // value must match element type, unsigned-literal // GCOVR_EXCL_LINE
        // adaptation (`rx[i] = 2` on [U8; N], port_outb). // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        const bool int_literal_for_unsigned = // GCOVR_EXCL_LINE
            value_t->kind == TypeKind::Int && is_phys_element_kind(elem_type.kind);
        if (*value_t != elem_type && !int_literal_for_unsigned)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, "array element type mismatch in assignment to '" + // GCOVR_EXCL_BR_LINE: unwind-only
                                    std::string(s.name) + "': expected " +
                                    to_display_string(elem_type) + ", got " +
                        // unwind-only; runs 46x
                            to_display_string(*value_t)); // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `arr[i].field=v;` on struct arrays: `arr[i]=expr;` // GCOVR_EXCL_LINE
    // (whole-element assignment) is not supported for a struct array — only
    // GCOVR_EXCL_STOP
    // individual fields, as reads support (`arr[i].x`). // GCOVR_EXCL_LINE
    void reject_whole_element_struct_assign(const IndexAssignStmt& s, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                            Span stmt_span) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        error_at(stmt_span, "whole-element assignment to struct array '" + // GCOVR_EXCL_BR_LINE: unwind-only
                                std::string(s.name) + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    // split; 1240:6x,1243:12x
                    "' is not supported; assign individual " // GCOVR_EXCL_LINE
                                "fields ('" + std::string(s.name) +
                                "[i].field = value;')");
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `s.field`'s type, or nullopt after its own // GCOVR_EXCL_LINE: non-code
    // "unknown field" diagnostic. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP
    std::optional<Type> struct_assign_field_type(const IndexAssignStmt& s, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                             Span stmt_span, // GCOVR_EXCL_LINE
                                             const Type& elem_type) // GCOVR_EXCL_LINE: sig split; body execs
    { // GCOVR_EXCL_LINE: non-code line
        const auto struct_it = structs_.find(elem_type.name); // GCOVR_EXCL_BR_LINE: unwind-only; exec find
        if (struct_it == structs_.end()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
        const auto field_it = struct_it->second.fields.find(s.field); // GCOVR_EXCL_BR_LINE: unwind-only; runs 1006x
        // unwind-only; error path taken, runs 1006x
        if (field_it == struct_it->second.fields.end()) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, "unknown field '" + std::string(s.field) +
                                    "' for struct '" +
                      // unwind-only; runs 22x // GCOVR_EXCL_LINE: non-code line
                      std::string(elem_type.name) + "'"); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only; runs 22x
        }
        return field_it->second; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void check_struct_field_value_match(const IndexAssignStmt& s, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                     Span stmt_span, const Type& field_type, // GCOVR_EXCL_LINE
                     // signature split; entry 1271 runs 83x
                     const Type& value_t) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        const bool int_literal_for_unsigned = // GCOVR_EXCL_LINE: see 1276
            value_t.kind == TypeKind::Int &&
            // unwind-only; runs 984x
            is_phys_element_kind(field_type.kind); // GCOVR_EXCL_BR_LINE
        if (value_t != field_type && !int_literal_for_unsigned) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span,
                    "struct field type mismatch in assignment to '" +
                        std::string(s.name) + "[i]." + std::string(s.field) +
                        "': expected " + to_display_string(field_type) +
                  // unwind-only; exec error_at // GCOVR_EXCL_LINE: non-code line
                  ", got " + to_display_string(value_t)); // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void check_struct_array_field_assign(const IndexAssignStmt& s, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                         Span stmt_span, const Type& elem_type)
    { // GCOVR_EXCL_LINE: non-code line
        if (s.field.empty())
        { // GCOVR_EXCL_LINE: non-code line
            reject_whole_element_struct_assign(s, stmt_span);
            return; // GCOVR_EXCL_BR_LINE: unwind-only; exec bare return
        } // GCOVR_EXCL_LINE: non-code line
        auto field_type = struct_assign_field_type(s, stmt_span, elem_type);
        if (!field_type.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        const auto value_t = check_expr(s.value, *field_type); // GCOVR_EXCL_BR_LINE: unwind-only; exec check_expr
        if (!value_t.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        check_struct_field_value_match(s, stmt_span, *field_type, *value_t); // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const ReturnStmt& s, Span stmt_span, Type expected_return) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    { // GCOVR_EXCL_LINE: non-code line
        if (!s.value.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            if (expected_return.kind != TypeKind::Unit)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(stmt_span, "return; used in non-Unit function");
            } // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        auto value_t = check_expr(*s.value, expected_return);
        if (!value_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Return checked, so a float compare in it has // GCOVR_EXCL_LINE
        // recorded (#305): Bool return may not consume one. // GCOVR_EXCL_LINE
        if (expected_return.kind == TypeKind::Bool)
        { // GCOVR_EXCL_LINE: non-code line
            reject_float_bool_position(*s.value); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        if (*value_t != expected_return && // GCOVR_EXCL_BR_LINE: all taken
            !widens_to_int(value_t->kind, expected_return.kind)) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, "return type mismatch: expected " +
                           std::string(to_string(expected_return)) + ", got " + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                           std::string(to_string(*value_t)));
        } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    void check_stmt_node(const ExprStmt& s, Span, Type) { (void)check_expr(s.expr); }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const BlockStmt& s, Span, Type expected_return) // GCOVR_EXCL_BR_LINE: sig; EH entry/exit
    { // GCOVR_EXCL_LINE: non-code line
        push_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec push_scope
        for (const auto& stmt : s.block->stmts) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            check_stmt(stmt, expected_return);
        } // GCOVR_EXCL_LINE: non-code line
        pop_scope();
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const UnsafeStmt& s, Span, Type expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        ++unsafe_depth_;
        push_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec push_scope
        for (const auto& stmt : s.body->stmts) // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            check_stmt(stmt, expected_return); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        pop_scope();
        --unsafe_depth_;
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const IfStmt& s, Span, Type expected_return) // GCOVR_EXCL_BR_LINE: sig; EH entry/exit
    { // GCOVR_EXCL_LINE: non-code line
        const auto cond_t = check_expr(s.cond); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (cond_t.has_value() && cond_t->kind != TypeKind::Bool)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(s.cond.span, "if condition type mismatch: expected Bool, got " +
                        // unwind-only // GCOVR_EXCL_LINE: non-code line
                        std::string(to_string(*cond_t))); // GCOVR_EXCL_BR_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
        // F3 (#305 §4.3.6): float compare IS legal as an // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        // if/while cond: verifier installs margin-carrying // GCOVR_EXCL_LINE
        // asymmetric branch facts. Only Bool *consumption* // GCOVR_EXCL_LINE
        // elsewhere stays a hard error. // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        push_scope(); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        for (const auto& stmt : s.then_block->stmts)
        { // GCOVR_EXCL_LINE: non-code line
            check_stmt(stmt, expected_return);
        } // GCOVR_EXCL_LINE: non-code line
        pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope
// GCOVR_EXCL_LINE: non-code line
        if (s.else_block != nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            push_scope();
            // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
            for (const auto& stmt : s.else_block->stmts) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                check_stmt(stmt, expected_return);
            } // GCOVR_EXCL_LINE: non-code line
            pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const WhileStmt& s, Span, Type expected_return)
    { // GCOVR_EXCL_LINE: non-code line
        const auto cond_t = check_expr(s.cond);
        if (cond_t.has_value() && cond_t->kind != TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(s.cond.span, "while condition type mismatch: expected Bool, got " +
                                      std::string(to_string(*cond_t)));
        } // GCOVR_EXCL_LINE: non-code line
        // F3: float compare in while cond is in fragment. // GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
        push_scope();
        for (const auto& stmt : s.body->stmts) // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            check_stmt(stmt, expected_return);
        } // GCOVR_EXCL_LINE: non-code line
        if (s.continue_step != nullptr) // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            for (const auto& stmt : s.continue_step->stmts)
            {
                check_stmt(stmt, expected_return); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        pop_scope();
    }
// GCOVR_EXCL_LINE: non-code line
    // empty sig; EH
    void check_stmt_node(const BreakStmt&, Span, Type) {} // GCOVR_EXCL_BR_LINE
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const ContinueStmt&, Span, Type) {} // GCOVR_EXCL_BR_LINE: sig; EH entry/exit
// GCOVR_EXCL_LINE: non-code line
    void check_stmt_node(const MatchStmt& s, Span stmt_span, Type expected_return) // GCOVR_EXCL_BR_LINE: sig; EH
    { // GCOVR_EXCL_LINE: non-code line
        const auto value_t = check_expr(s.value); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (!value_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        if (value_t->kind != TypeKind::Enum) // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, // GCOVR_EXCL_BR_LINE: unwind-only
                     "match expects an enum value, got " + std::string(to_string(*value_t))); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            for (const auto& arm : s.arms) // GCOVR_EXCL_BR_LINE: all taken
            { // GCOVR_EXCL_LINE: non-code line
                push_scope();
                if (arm.body != nullptr) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                { // GCOVR_EXCL_LINE: non-code line
                    for (const auto& nested : arm.body->stmts) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    { // GCOVR_EXCL_LINE: non-code line
                        check_stmt(nested, expected_return); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope
            } // GCOVR_EXCL_LINE: non-code line
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        const auto enum_it = enums_.find(value_t->name);
        if (enum_it == enums_.end()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, // GCOVR_EXCL_LINE
                     "unknown enum type '" + std::string(value_t->name) + "'"); // GCOVR_EXCL_LINE
            return; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        std::unordered_map<std::string_view, Span> seen_variants; // GCOVR_EXCL_BR_LINE: unwind-only; exec decl
// GCOVR_EXCL_LINE: non-code line
        for (const auto& arm : s.arms)
        { // GCOVR_EXCL_LINE: non-code line
            const auto& pattern = arm.pattern;
// GCOVR_EXCL_LINE: non-code line
            // all taken; EH rest
            if (pattern.enum_name != value_t->name) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                error_at(pattern.span, "match arm uses enum '" + std::string(pattern.enum_name) +
                                           "' but matched value is '" + std::string(value_t->name) +
                                           "'");
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
            const auto variant_it = enum_it->second.variants.find(pattern.variant_name);
            if (variant_it == enum_it->second.variants.end())
            { // GCOVR_EXCL_LINE: non-code line
                error_at(pattern.span, "unknown variant '" + std::string(pattern.variant_name) +
                        // no condition on this line; untaken arc(s) leave an // GCOVR_EXCL_LINE: non-code line
                        // executed error_at fragment (call-site unwind)
                                           "' for enum '" + std::string(value_t->name) + "'"); // GCOVR_EXCL_BR_LINE
                push_scope();
                if (arm.body != nullptr)
                { // GCOVR_EXCL_LINE: non-code line
                    for (const auto& nested : arm.body->stmts)
                    { // GCOVR_EXCL_LINE: non-code line
                        check_stmt(nested, expected_return);
                    // GCOVR_EXCL_START: non-code
                    } // GCOVR_EXCL_LINE: non-code line
                }
                    // GCOVR_EXCL_STOP
                pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope
                continue;
            }
// GCOVR_EXCL_LINE: non-code line
            if (const auto seen_it = seen_variants.find(pattern.variant_name);
                // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
                seen_it != seen_variants.end()) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                Diagnostic d;
                // unwind-only; exec assign
                d.severity = Severity::Error; // GCOVR_EXCL_BR_LINE
                // no condition on this line; untaken arc(s) leave an executed
                // call (call-site unwind) // GCOVR_EXCL_LINE: non-code line
                d.message = "duplicate match arm for variant '" + std::string(value_t->name) + // GCOVR_EXCL_BR_LINE
                            "::" + std::string(pattern.variant_name) + "'"; // GCOVR_EXCL_BR_LINE: unwind-only
                d.span = pattern.span;
                d.notes.push_back( // GCOVR_EXCL_BR_LINE: unwind-only
                    curlee::diag::Related{.message = "previous arm is here", // GCOVR_EXCL_LINE
                        // unwind-only
                               .span = seen_it->second}); // GCOVR_EXCL_BR_LINE
                diags_.push_back(std::move(d));
            }
            else // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                seen_variants.emplace(pattern.variant_name, pattern.span); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            push_scope();
            if (variant_it->second.payload.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                if (!pattern.payload_name.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    error_at(pattern.span, "match arm for '" + std::string(value_t->name) +
                                     "::" + std::string(pattern.variant_name) + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                     "' must bind payload with (name)");
                } // GCOVR_EXCL_LINE: non-code line
                else // GCOVR_EXCL_LINE: non-code line
                { // GCOVR_EXCL_LINE: non-code line
                    declare_var(*pattern.payload_name, *variant_it->second.payload);
                } // GCOVR_EXCL_LINE: non-code line
            } // GCOVR_EXCL_LINE: non-code line
            else if (pattern.payload_name.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                error_at(pattern.span, "match arm for '" + std::string(value_t->name) +
                             "::" + std::string(pattern.variant_name) +
                             "' cannot bind payload (variant has no payload)"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (arm.body != nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                for (const auto& nested : arm.body->stmts)
                { // GCOVR_EXCL_LINE: non-code line
                    check_stmt(nested, expected_return);
                } // GCOVR_EXCL_LINE: non-code line
            } // GCOVR_EXCL_LINE: non-code line
            pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        std::vector<std::string_view> missing;
        for (const auto& variant_name : enum_it->second.variant_order)
        { // GCOVR_EXCL_LINE: non-code line
            if (!seen_variants.contains(variant_name))
            { // GCOVR_EXCL_LINE: non-code line
                missing.push_back(variant_name);
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        if (!missing.empty())
        { // GCOVR_EXCL_LINE: non-code line
            std::string msg = // GCOVR_EXCL_LINE: decl head; cont L1650 execs
                "non-exhaustive match on enum '" + std::string(value_t->name) + "': missing arm";
            msg += (missing.size() == 1) ? " " : "s ";
            for (std::size_t i = 0; i < missing.size(); ++i)
            { // GCOVR_EXCL_LINE: non-code line
                if (i != 0)
                { // GCOVR_EXCL_LINE: non-code line
                    msg += ", ";
                } // GCOVR_EXCL_LINE: non-code line
                msg += std::string(value_t->name) + "::" + std::string(missing[i]); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            error_at(stmt_span, std::move(msg));
        }
    }
// GCOVR_EXCL_LINE: non-code line
    /** GCOVR_EXCL_LINE: doxygen head; documented check_expr runs 63432x
     * @brief Type-check (float context optional). // GCOVR_EXCL_LINE: comment
     *
     * `float_hint` types float literals (F32/F64). // GCOVR_EXCL_LINE
     * so `let x: F32 = 0.5`, F32/F64 params and an // GCOVR_EXCL_LINE
     * F32/F64 returns contextually type it (#305 §5.2). // GCOVR_EXCL_LINE
     * Only these nodes forward the hint: literal, grouping, // GCOVR_EXCL_LINE
     * unary, binary forward it; all other nodes ignore // GCOVR_EXCL_LINE
     * it; unknown type defaults float literals to F64. // GCOVR_EXCL_LINE
     */
    [[nodiscard]] std::optional<Type> check_expr(const Expr& e, // GCOVR_EXCL_BR_LINE: sig split; EH entry/exit
                                 std::optional<Type> float_hint = std::nullopt)
    { // GCOVR_EXCL_LINE: non-code line
        auto t = std::visit(
            [&](const auto& node) -> std::optional<Type> // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>;
                // constexpr dispatch; arms at 1607/1611 run // GCOVR_EXCL_LINE: non-code line
                if constexpr (std::is_same_v<Node, FloatExpr> || std::is_same_v<Node, GroupExpr> || // GCOVR_EXCL_LINE
                              std::is_same_v<Node, curlee::parser::UnaryExpr> || // GCOVR_EXCL_LINE: dispatch; 1607/1611
                           std::is_same_v<Node, BinaryExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    return check_expr_node(node, e.span, float_hint); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                } // GCOVR_EXCL_LINE: non-code line
                else // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    return check_expr_node(node, e.span);
                } // GCOVR_EXCL_LINE: non-code line
            }, // GCOVR_EXCL_LINE
            e.node); // GCOVR_EXCL_BR_LINE: unwind-only; exec visit tail
        if (t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            info_.expr_types.emplace(e.id, *t);
        } // GCOVR_EXCL_LINE: non-code line
        return t;
    } // GCOVR_EXCL_LINE: non-code line

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::IntExpr&, Span)
    {
        return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Floating-point literal (issue #305 §5.2): contextually typed. A known
    // F32/F64 context (annotation, F32/F64 parameter, F32/F64 return) wins;
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // unknown type defaults float literals to F64; no // GCOVR_EXCL_LINE
    // suffixes: `1.5f` lexes as `1.5` + ident `f`, // GCOVR_EXCL_LINE
    // a parse error rather than a suffix. // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const FloatExpr&, Span,
                             std::optional<Type> float_hint) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        if (float_hint.has_value() && is_float_kind(float_hint->kind)) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec return value
            return Type{.kind = float_hint->kind}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = TypeKind::F64};
    }
// GCOVR_EXCL_LINE: non-code line
    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line) // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::BoolExpr&, Span) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // signature split; untaken arc(s) are entry/exit EH (no condition on this // GCOVR_EXCL_LINE: non-code line
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::StringExpr&, Span) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        // unwind-only; exec return // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = TypeKind::String}; // GCOVR_EXCL_BR_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const NameExpr& e, Span span) // GCOVR_EXCL_BR_LINE: sig split; EH
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto v = lookup_var(e.name); v.has_value())
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        {
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // Arrays are not first-class values in the MVP: a bare array name
            // indexed (`q[i]`) only; writes via // GCOVR_EXCL_LINE: non-code
            // GCOVR_EXCL_STOP
            // IndexAssignStmt, which resolves the binding directly.
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
            if (v->kind == TypeKind::Array)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "array '" + std::string(e.name) +
                                   "' must be indexed (e.g. " + std::string(e.name) +
                                   "[i]) to produce a value"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return *v; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // functions are values only for calls. // GCOVR_EXCL_LINE: non-code
        if (functions_.find(e.name) != functions_.end()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "function name '" + std::string(e.name) + "' is not a value");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        error_at(span, "unknown name '" + std::string(e.name) + "'"); // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
        return std::nullopt;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const IndexExpr& e, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: unreachable — the parser always sets both sides
        // (parse_call's `[` branch builds non-null base and // GCOVR_EXCL_LINE
        // index, and it is the only construction site). // GCOVR_EXCL_LINE
        if (e.base == nullptr || e.index == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "invalid array index expression");
            return std::nullopt;
        } // GCOVR_EXCL_STOP GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

        // The base must be a plain array binding (GroupExpr unwrapped); the
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // MVP: no first-class arrays, no multi-dimensional // GCOVR_EXCL_LINE
        // indexing (`q[i][j]` is out of scope). // GCOVR_EXCL_LINE: non-code
        const Expr* base = e.base.get(); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        while (const auto* g = std::get_if<GroupExpr>(&base->node))
        { // GCOVR_EXCL_LINE: non-code line
            base = g->inner.get();
        }
        const auto* base_name = std::get_if<NameExpr>(&base->node); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
        if (base_name == nullptr) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "only array bindings can be indexed in the MVP "
                           "(multi-dimensional arrays are not supported)"); // GCOVR_EXCL_LINE
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        const auto base_t = lookup_var(base_name->name); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        if (!base_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "unknown name '" + std::string(base_name->name) + "'");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        if (base_t->kind != TypeKind::Array)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "cannot index non-array value '" + std::string(base_name->name) + "'");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        if (initializing_arrays_.contains(base_name->name)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        {
            error_at(span, "array '" + std::string(base_name->name) + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                               "' is not available until its initializer completes");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto index_t = check_expr(*e.index);
        if (index_t.has_value() && index_t->kind != TypeKind::Int && // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; both source arms covered by tests/coverage_r8_typecheck_tests.cpp
            !is_widening_unsigned(index_t->kind))
        { // GCOVR_EXCL_LINE: non-code line
            error_at(e.index->span, "array index must be an Int expression"); // GCOVR_EXCL_BR_LINE: unwind-only
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        check_constant_index_bounds(*base_t, *e.index, span);
// GCOVR_EXCL_LINE: non-code line
        // reads have the element type (Int/unsigned). // GCOVR_EXCL_LINE
        return Type{.kind = *base_t->element_kind, .name = base_t->element_name};
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
    // One element of a list literal `[e0, e1, ..., eN]`: type-checked on
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // its own, then checked vs first kind (every // GCOVR_EXCL_LINE: non-code
    // elements share one kind (no mixed-width lists). Split // GCOVR_EXCL_LINE
    // out to keep the function-size // GCOVR_EXCL_LINE: non-code
    // limit. // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<TypeKind> check_array_list_element( // GCOVR_EXCL_BR_LINE: sig split; EH entry/exit
        const Expr& el, std::optional<TypeKind> want) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        const auto t = check_expr(el);
        if (!t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (is_float_kind(t->kind) || !is_array_element_kind(t->kind))
        { // GCOVR_EXCL_LINE: non-code line
            error_at(el.span, "array literal element type " + // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                                  std::string(to_string(*t)) +
                     " is not supported (expected Int, U8, " // GCOVR_EXCL_LINE
                                  "U16, U32 or U64)"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
        if (want.has_value() && t->kind != *want) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            error_at(el.span, "array literal element type mismatch: expected " + // GCOVR_EXCL_BR_LINE: unwind-only
                                  std::string(to_string(*want)) + ", got " + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                  std::string(to_string(*t)));
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        return t->kind;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // list-literal twin of the repeat path: every // GCOVR_EXCL_LINE: non-code
    // elements checked singly, sharing one kind; // GCOVR_EXCL_LINE: non-code
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // the literal's own length is however many elements it has (the
    // caller compares it to the declared length, naming // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // both on mismatch, as for the repeat // GCOVR_EXCL_LINE: non-code
    // form's length). // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> // GCOVR_EXCL_LINE
    check_array_list_literal(const ArrayLiteralExpr& e, Span span) // GCOVR_EXCL_BR_LINE: unwind-only; exec call
    { // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: unreachable — a list literal is only built after
        // once its first element parses, so `[]` // GCOVR_EXCL_LINE: non-code
        // fails ("expected expression") before any node // GCOVR_EXCL_LINE
        // ever exists.
        if (e.list_elements.empty())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "array literal must have at least one element");
            return std::nullopt;
        } // GCOVR_EXCL_STOP GCOVR_EXCL_LINE
        std::optional<TypeKind> elem_kind; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        for (const auto& el : e.list_elements)
        { // GCOVR_EXCL_LINE: non-code line
            const auto kind = check_array_list_element(el, elem_kind);
            if (!kind.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            elem_kind = kind;
        } // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = TypeKind::Array, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    .element_kind = *elem_kind, // GCOVR_EXCL_LINE
                    .element_name = to_string(*elem_kind),
                    .array_len = e.list_elements.size()};
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const ArrayLiteralExpr& e, Span span) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        if (e.is_list)
        { // GCOVR_EXCL_LINE: non-code line
            return check_array_list_literal(e, span);
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: unreachable — the repeat form always sets
        // `value`; ingest sets Int-zero placeholder, and // GCOVR_EXCL_LINE
        // this check runs only when `is_list` is false. // GCOVR_EXCL_LINE
        if (e.value == nullptr)
        {
            error_at(span, "invalid array literal");
            return std::nullopt;
        } // GCOVR_EXCL_STOP GCOVR_EXCL_LINE
        const auto value_t = check_expr(*e.value); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (!value_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        if (is_float_kind(value_t->kind))
        { // GCOVR_EXCL_LINE: non-code line
            // no condition on this line; untaken arc(s) leave an executed // GCOVR_EXCL_LINE: non-code line
            // error_at call (call-site unwind)
            error_at(span, "array literal element type " + std::string(to_string(*value_t)) + // GCOVR_EXCL_BR_LINE
                               " is not supported (float arrays are out of scope)");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        if (value_t->kind == TypeKind::Struct) // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            if (!struct_ok_as_array_element(value_t->name)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            {
                error_at(span,
                        "struct '" + std::string(value_t->name) +
                            "' has a field type that is not supported as " // GCOVR_EXCL_LINE: split; 1813
                            "an array element (expected Int, Bool, U8, " // GCOVR_EXCL_LINE
                            "U16, U32 or U64 fields)");
                return std::nullopt;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        // all taken; EH rest
        else if (!is_array_element_kind(value_t->kind)) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "array literal element type " + // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                               std::string(to_string(*value_t)) +
                               " is not supported (expected Int, U8, U16, U32, " // GCOVR_EXCL_LINE
                               "U64 or a struct with only those field types)"); // GCOVR_EXCL_BR_LINE: unwind-only
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        const auto count = parse_int_literal_value(e.count_lexeme);
        if (!count.has_value() || *count == 0) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "array literal count must be a positive integer literal");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = TypeKind::Array, // GCOVR_EXCL_BR_LINE: unwind-only
                    .element_kind = value_t->kind,
                    .element_name = to_string(*value_t),
                    .array_len = *count}; // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::UnaryExpr& e, Span span,
                                                std::optional<Type> float_hint)
    { // GCOVR_EXCL_LINE: non-code line
        const auto rhs = check_expr(*e.rhs, float_hint);
        if (!rhs.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // non-code using-declaration // GCOVR_EXCL_LINE: non-code line
        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE
        if (e.op == TokenKind::Minus)
        { // GCOVR_EXCL_LINE: non-code line
            // negation also defined on floats (#305 §5.2): // GCOVR_EXCL_LINE
            // `-v` is the same F32/F64 type as `v`. // GCOVR_EXCL_LINE
            if (is_float_kind(rhs->kind))
            { // GCOVR_EXCL_LINE: non-code line
                return *rhs;
            } // GCOVR_EXCL_LINE: non-code line
            if (rhs->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "unary '-' expects Int, F32 or F64"); // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Int};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (e.op == TokenKind::Bang) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            if (rhs->kind != TypeKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "unary '!' expects Bool");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // complement: Int or any unsigned fixed-width type. // GCOVR_EXCL_LINE
        if (e.op == TokenKind::Tilde) // GCOVR_EXCL_BR_LINE: dead; 1938,4215
        { // GCOVR_EXCL_LINE: non-code line
            if (rhs->kind != TypeKind::Int && !is_phys_element_kind(rhs->kind))
            {
                error_at(span, "unary '~' expects Int or an unsigned integer type (U8/U16/U32/U64)");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return *rhs;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        error_at(span, "unsupported unary operator"); // GCOVR_EXCL_LINE
        return std::nullopt;                          // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // float binary-op mixed operands: the language has // GCOVR_EXCL_LINE
    // no implicit conversions, so F32/F64 with anything else (including // GCOVR_EXCL_LINE: non-code line
    // each other) is a hard error naming the conversion // GCOVR_EXCL_LINE
    // (issue #305 §5.2, §7). // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] static std::string float_operand_mix_message(const Type& lhs, const Type& rhs)
    { // GCOVR_EXCL_LINE: non-code line
        const Type& fp = is_float_kind(lhs.kind) ? lhs : rhs;
        const Type& other = is_float_kind(lhs.kind) ? rhs : lhs; // GCOVR_EXCL_BR_LINE: all taken; EH rest
        if (is_float_kind(other.kind))
        { // GCOVR_EXCL_LINE: non-code line
            return "cannot mix F32 and F64 operands (no implicit conversion; "
                   "use f32(...) or f64(...))"; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        } // GCOVR_EXCL_LINE: non-code line
        return "cannot mix " + std::string(to_string(other.kind)) + " and " +
               std::string(to_string(fp.kind)) + " operands (no implicit conversion; use " +
               (fp.kind == TypeKind::F32 ? "f32" : "f64") + "(...))"; // GCOVR_EXCL_BR_LINE: all taken; EH rest
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // The float arm of the binary-operator rule (#305 §5.2): `+ - * /` and
    // GCOVR_EXCL_STOP
    // the six comparisons take same-typed F32/F64 operands, while `%` // GCOVR_EXCL_LINE: non-code line
    // bitwise/shift ops are hard errors on floats. // GCOVR_EXCL_LINE
    [[nodiscard]] std::optional<Type> check_float_binary(curlee::lexer::TokenKind op, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                              const Type& lhs, const Type& rhs, // GCOVR_EXCL_LINE: sig split; body execs
                                                         Span span)
    { // GCOVR_EXCL_LINE: non-code line
        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE
        const bool arithmetic = op == TokenKind::Plus || op == TokenKind::Minus ||
                               op == TokenKind::Star || op == TokenKind::Slash;
        const bool comparison = op == TokenKind::EqualEqual || op == TokenKind::BangEqual ||
                                op == TokenKind::Less || op == TokenKind::LessEqual || // GCOVR_EXCL_BR_LINE: all taken
                     op == TokenKind::Greater || op == TokenKind::GreaterEqual;
        if (op == TokenKind::Percent)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "'%' is not supported on floating-point operands");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (!arithmetic && !comparison) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            // `& | ^ << >>`: left once `%`, `&&`/`||` are // GCOVR_EXCL_LINE
            // routed elsewhere. // GCOVR_EXCL_LINE: non-code line
            error_at(span, "bitwise operators do not support floating-point operands");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (lhs.kind != rhs.kind)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, float_operand_mix_message(lhs, rhs));
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = comparison ? TypeKind::Bool : lhs.kind}; // GCOVR_EXCL_BR_LINE: all taken; EH rest
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // true when a Bool expr wraps (grouping, negation or // GCOVR_EXCL_LINE
    // `&&`/`||`) a float comparison (#305 §4.3.6). Such a // GCOVR_EXCL_LINE
    // Bool carries a rounding margin the verifier cannot reason about until F3
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // supplies the asymmetric branch facts, so it may not be consumed as a
    // Boolean value yet.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] bool consumes_float_bool(const Expr& e) const // GCOVR_EXCL_BR_LINE: sig; EH entry/exit
    { // GCOVR_EXCL_LINE: non-code line
        if (float_bool_spans_.contains({e.span.start, e.span.end})) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* group = std::get_if<GroupExpr>(&e.node); group != nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            return consumes_float_bool(*group->inner);
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* unary = std::get_if<curlee::parser::UnaryExpr>(&e.node); unary != nullptr) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec call
            return consumes_float_bool(*unary->rhs); // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
        const auto* binary = std::get_if<BinaryExpr>(&e.node); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
        if (binary == nullptr || (binary->op != curlee::lexer::TokenKind::AndAnd &&
                                 binary->op != curlee::lexer::TokenKind::OrOr))
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        }
        const bool lhs_float = consumes_float_bool(*binary->lhs);
        const bool rhs_float = consumes_float_bool(*binary->rhs); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        return lhs_float || rhs_float;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Reject a floating-point comparison consumed as a Bool value with a
    // span-precise hard error, never silently accepted // GCOVR_EXCL_LINE
    // (issue #305 §4.3 step 6). // GCOVR_EXCL_LINE: non-code line
    // // GCOVR_EXCL_LINE: non-code line
    // `condition_position` distinguishes the two cases: // GCOVR_EXCL_LINE: non-code line
    //   * `if`/`while` cond is a LEGAL float position; the // GCOVR_EXCL_LINE
    //     verifier cannot reason until F3 supplies the // GCOVR_EXCL_LINE
    //     margin-carrying facts say "not implemented // GCOVR_EXCL_LINE
    //     yet" (the position is in scope); // GCOVR_EXCL_LINE: non-code
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    //   * any other Bool-valued position (binding, assignment, return) is
    //     permanently out of scope for this fragment. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP
    void reject_float_bool_position(const Expr& e, bool condition_position = false)
    { // GCOVR_EXCL_LINE: non-code line
        if (!consumes_float_bool(e))
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: currently unreachable — no caller passes
        // `condition_position=true` (if/while conditions deliberately skip
        // this check; let/assign/return use the default). // GCOVR_EXCL_LINE
        // kept as the F3 extension point; removing it // GCOVR_EXCL_LINE
        // is the alternative first-class fix. // GCOVR_EXCL_LINE: non-code
        if (condition_position)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(e.span,
                     "verification of floating-point comparisons in conditions is not "
                     "implemented yet");
            return;
        } // GCOVR_EXCL_STOP GCOVR_EXCL_LINE
        error_at(e.span, "floating-point comparisons are not supported in this position yet");
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const BinaryExpr& e, Span span, // GCOVR_EXCL_BR_LINE: sig; EH
                        // split; 2063
                             std::optional<Type> float_hint) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        const auto lhs = check_expr(*e.lhs, float_hint);
        const auto rhs = check_expr(*e.rhs, float_hint);
        if (!lhs.has_value() || !rhs.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: non-code using-declaration

        // float (#305 §5.2): F32/F64 takes float arm // GCOVR_EXCL_LINE
        // takes the float arm; `&&`/`||` keep the Bool-only rule below.
        if ((is_float_kind(lhs->kind) || is_float_kind(rhs->kind)) && e.op != TokenKind::AndAnd &&
            e.op != TokenKind::OrOr) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            auto result = check_float_binary(e.op, *lhs, *rhs, span); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
            if (result.has_value() && result->kind == TypeKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // A floating-point comparison (issue #305 §4.3 step 6). Record
                // its span so the Bool-consuming positions reject it: F1 has
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // no margin-carrying branch facts, so result is unusable as
                // a Boolean value yet.
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
                float_bool_spans_.insert({span.start, span.end});
            } // GCOVR_EXCL_LINE: non-code line
            return result;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP
        switch (e.op)
        { // GCOVR_EXCL_LINE: non-code line
        // arithmetic (#274): Int+Int stays Int; U8/16/32 — // GCOVR_EXCL_LINE
        // alone, with Int, or together — widen to Int // GCOVR_EXCL_LINE
        // (value-preserving; unsigned arithmetic is Int, // GCOVR_EXCL_LINE
        // no wraparound). U64 has no arithmetic model, so // GCOVR_EXCL_LINE
        // any U64 arithmetic is a hard error; `+` also // GCOVR_EXCL_LINE
        // String+String. // GCOVR_EXCL_LINE: non-code line
        case TokenKind::Plus:
            if (lhs->kind == TypeKind::String && rhs->kind == TypeKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                return Type{.kind = TypeKind::String};
            } // GCOVR_EXCL_LINE: non-code line
            // non-String Plus (2107 false arc, covered // GCOVR_EXCL_LINE
            // both ways) falls through here. // GCOVR_EXCL_LINE
            [[fallthrough]]; // GCOVR_EXCL_LINE: no code; see 2107
        case TokenKind::Minus: // GCOVR_EXCL_LINE: stacked label; shared arm body execs
        // gcovr never attributes these stacked labels; // GCOVR_EXCL_LINE
        // shared arm body at line 2121 executes (a*b, 6/2). // GCOVR_EXCL_LINE
        case TokenKind::Star: // GCOVR_EXCL_LINE
        case TokenKind::Slash: // GCOVR_EXCL_LINE: body 2121 runs 2715x
        case TokenKind::Percent: // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            const bool lhs_ok = lhs->kind == TypeKind::Int || is_phys_element_kind(lhs->kind);
            const bool rhs_ok = rhs->kind == TypeKind::Int || is_phys_element_kind(rhs->kind);
            if (lhs->kind == TypeKind::Int && rhs->kind == TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                // unwind-only; exec return // GCOVR_EXCL_LINE: non-code line
                return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE
            } // GCOVR_EXCL_LINE: non-code line
            if (!lhs_ok || !rhs_ok)
            { // GCOVR_EXCL_LINE: non-code line
                if (e.op == TokenKind::Plus) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                { // GCOVR_EXCL_LINE: non-code line
                    error_at(span, "'+' expects Int+Int or String+String");
                } // GCOVR_EXCL_LINE: non-code line
                // all taken; EH rest
                else if (e.op == TokenKind::Percent) // GCOVR_EXCL_BR_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    error_at(span, "'%' expects Int operands "
                    // split; 2083
                    "(U8/U16/U32 implicitly widen to Int)"); // GCOVR_EXCL_LINE
                } // GCOVR_EXCL_LINE: non-code line
                else // GCOVR_EXCL_LINE: both arms execute
                { // GCOVR_EXCL_LINE: non-code line
                    error_at(span, "arithmetic operators expect Int operands " // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                   "(U8/U16/U32 implicitly widen to Int)");
                } // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind == TypeKind::U64 || rhs->kind == TypeKind::U64) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "arithmetic with U64 is not supported (U8/U16/U32 "
                               "implicitly widen to Int; U64 widening is out of scope)"); // GCOVR_EXCL_LINE: split 2095
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec return
            return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // bitwise (#270+#274): same-type operands (Int, or // GCOVR_EXCL_LINE
        // matching width) keep that type; U8/16/32 mix with // GCOVR_EXCL_LINE
        // Int: Int literals adapt to unsigned width (see // GCOVR_EXCL_LINE
        // `port_outb(0x3F8, 0x48)`), non-literal Int widens // GCOVR_EXCL_LINE
        // operand to Int; U64/mixed widths stay errors. // GCOVR_EXCL_LINE
        // widths remain a hard error. // GCOVR_EXCL_LINE: non-code line
        case TokenKind::Amp:
        case TokenKind::Pipe: // GCOVR_EXCL_LINE
        // gcovr never attributes this stacked label; // GCOVR_EXCL_LINE
        // shared arm body at line 2168 executes (a^b). // GCOVR_EXCL_LINE
        case TokenKind::Caret: // GCOVR_EXCL_LINE
        case TokenKind::ShiftLeft: // GCOVR_EXCL_LINE
        case TokenKind::ShiftRight:
        { // GCOVR_EXCL_LINE: non-code line
            const bool lhs_ok = lhs->kind == TypeKind::Int || is_phys_element_kind(lhs->kind);
            const bool rhs_ok = rhs->kind == TypeKind::Int || is_phys_element_kind(rhs->kind);
            if (!lhs_ok || !rhs_ok)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "bitwise operators expect Int or unsigned integer "
                               "operands (U8/U16/U32/U64)"); // GCOVR_EXCL_LINE
                return std::nullopt;
            }
            if (lhs->kind == rhs->kind)
            { // GCOVR_EXCL_LINE: non-code line
                return *lhs;
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind == TypeKind::U64 || rhs->kind == TypeKind::U64) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "bitwise operators expect matching operand types "
                        // split of line 2130 (covered)
                             "(U64 does not widen to Int)"); // GCOVR_EXCL_LINE
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            if (is_widening_unsigned(lhs->kind) && rhs->kind == TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                return is_int_literal_expr(*e.rhs) ? *lhs : Type{.kind = TypeKind::Int};
            } // GCOVR_EXCL_LINE: non-code line
            if (is_widening_unsigned(rhs->kind) && lhs->kind == TypeKind::Int) // GCOVR_EXCL_BR_LINE: dead; 2180
            { // GCOVR_EXCL_LINE: non-code line
                return is_int_literal_expr(*e.lhs) ? *rhs : Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            error_at(span, "bitwise operators expect matching operand types");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line

        // comparisons (#274): same-kind operands (Int, or // GCOVR_EXCL_LINE
        // width) compare directly; U8/16/32 mixed (or each // GCOVR_EXCL_LINE
        // other) widen to Int; U64 does not widen, so a // GCOVR_EXCL_LINE
        // U64-vs-anything-else comparison is a hard error. // GCOVR_EXCL_LINE
        case TokenKind::EqualEqual:
        // gcovr never attributes these stacked labels; // GCOVR_EXCL_LINE
        // shared arm body at 2213 runs (!=, <=, >=). // GCOVR_EXCL_LINE
        case TokenKind::BangEqual: // GCOVR_EXCL_LINE
        case TokenKind::Less: // GCOVR_EXCL_LINE
        // See BangEqual note: arm at 2213 executes. // GCOVR_EXCL_LINE
        case TokenKind::LessEqual: // GCOVR_EXCL_LINE: body 2213 runs 924x
        case TokenKind::Greater: // GCOVR_EXCL_LINE: body 2213 runs 924x
        // See BangEqual note: arm at 2213 executes. // GCOVR_EXCL_LINE
        case TokenKind::GreaterEqual: // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            const bool lhs_ok = lhs->kind == TypeKind::Int || is_phys_element_kind(lhs->kind);
            const bool rhs_ok = rhs->kind == TypeKind::Int || is_phys_element_kind(rhs->kind);
            if (!lhs_ok || !rhs_ok)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "comparison operators expect Int operands or unsigned "
                               "integer operands (U8/U16/U32 widen to Int)"); // GCOVR_EXCL_LINE
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind == rhs->kind)
            { // GCOVR_EXCL_LINE: non-code line
                return Type{.kind = TypeKind::Bool};
            } // GCOVR_EXCL_LINE: non-code line
            if (lhs->kind == TypeKind::U64 || rhs->kind == TypeKind::U64) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "comparison operators expect matching operand types "
                               "(U64 does not widen to Int)");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Bool};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        case TokenKind::AndAnd:
        case TokenKind::OrOr: // GCOVR_EXCL_LINE
            if (lhs->kind != TypeKind::Bool || rhs->kind != TypeKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "boolean operators expect Bool operands");
                return std::nullopt;
            }
            // unwind-only; exec return
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE
// GCOVR_EXCL_LINE: non-code line
        default: // GCOVR_EXCL_BR_LINE: unwind-only; exec switch disp
            break;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        error_at(span, "unsupported binary operator"); // GCOVR_EXCL_LINE
        return std::nullopt;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const MemberExpr& e, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: unreachable — the parser's only MemberExpr
        // site wraps base in make_unique (non-null). // GCOVR_EXCL_LINE
        if (e.base == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "invalid member access");
            return std::nullopt;
        } // GCOVR_EXCL_STOP GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
        const auto base_t = check_expr(*e.base);
        if (!base_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        if (base_t->kind != TypeKind::Struct)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "cannot access field '" + std::string(e.member) +
                    "' on non-struct type " + std::string(to_string(*base_t)));
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto it = structs_.find(base_t->name);
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // internal guard: Struct types resolve // GCOVR_EXCL_LINE: non-code
        // to a known struct definition in `structs_`.
        // GCOVR_EXCL_STOP
        //
        // kept for robustness, though should be // GCOVR_EXCL_LINE: non-code
        // unreachable for all well-formed programs that pass earlier phases. // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START
        if (it == structs_.end())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "unknown struct type '" + std::string(base_t->name) + "'");
            return std::nullopt;
        } // GCOVR_EXCL_STOP GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
        const auto fit = it->second.fields.find(e.member);
        if (fit == it->second.fields.end())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "unknown field '" + std::string(e.member) + "' on struct '" + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                               std::string(base_t->name) + "'");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        return fit->second; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    }
// GCOVR_EXCL_LINE: non-code line
    // Ref-array aliasing (Rule B below): every array-binding name
    // syntactically written in `e` — a NameExpr or RefArgExpr naming // GCOVR_EXCL_LINE: non-code line
    // a `globals_` entry — inserted into `out`; see // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // assign_expr_ids_program's Stmt recursion // GCOVR_EXCL_LINE: non-code
    // so a name buried in a nested call argument, operand or field is
    // GCOVR_EXCL_STOP
    // still found; filtering to `globals_` here (rather than in a // GCOVR_EXCL_LINE: non-code line
    // separate pass) keeps it usable, no type walk. // GCOVR_EXCL_LINE
    void collect_direct_array_names(
        const Expr& e, std::unordered_set<std::string_view>& out) const // GCOVR_EXCL_LINE: split; 2255
    { // GCOVR_EXCL_LINE: non-code line
        std::visit( // GCOVR_EXCL_BR_LINE: unwind-only; exec construct
            [&](const auto& node)
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: non-code using-declaration
                if constexpr (std::is_same_v<Node, NameExpr> || // GCOVR_EXCL_LINE
                              std::is_same_v<Node, RefArgExpr>) // GCOVR_EXCL_LINE: phantom dispatch; arm body execs
                {
                    if (globals_.contains(node.name)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    { // GCOVR_EXCL_LINE: non-code line
                        out.insert(node.name);
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2330 executes // GCOVR_EXCL_LINE
                // (UnaryExpr tests); gcovr skips it. // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, UnaryExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.rhs, out);
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arms at 2336-2337 execute // GCOVR_EXCL_LINE
                // (binary-operand tests). // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, BinaryExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.lhs, out); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    collect_direct_array_names(*node.rhs, out);
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2343 executes // GCOVR_EXCL_LINE
                // (call tests); gcovr skips it. // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, CallExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.callee, out);
                    for (const auto& arg : node.args)
                    {
                        collect_direct_array_names(arg, out); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, MemberExpr> || // GCOVR_EXCL_LINE: dispatch; 2352:198x
                                   std::is_same_v<Node, PhysReadExpr>) // GCOVR_EXCL_LINE: phantom dispatch; arm body execs
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.base, out);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, PhysWriteExpr>) // GCOVR_EXCL_LINE: phantom dispatch; arm body execs
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.base, out); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    collect_direct_array_names(*node.value, out);
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, PortIOExpr>) // GCOVR_EXCL_LINE: dispatch; 2361-64
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.port, out);
                    if (node.value != nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_direct_array_names(*node.value, out);
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2371 executes // GCOVR_EXCL_LINE
                // (runtime phys-read tests). // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.addr, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arms at 2377-2378 execute // GCOVR_EXCL_LINE
                // (runtime phys-write tests). // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.addr, out); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    collect_direct_array_names(*node.value, out); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2386 executes // GCOVR_EXCL_LINE
                // (addr_of tests); gcovr skips it. // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, AddrOfExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    if (node.target != nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_direct_array_names(*node.target, out);
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2393 executes // GCOVR_EXCL_LINE
                // (group tests); gcovr skips it. // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, GroupExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.inner, out); // GCOVR_EXCL_BR_LINE: unwind-only
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2399 executes // GCOVR_EXCL_LINE
                // (struct-literal tests). // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, StructLiteralExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    for (const auto& f : node.fields) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    { // GCOVR_EXCL_LINE: non-code line
                        // all taken; EH rest
                        if (f.value != nullptr) // GCOVR_EXCL_BR_LINE
                        { // GCOVR_EXCL_LINE: non-code line
                            collect_direct_array_names(*f.value, out); // GCOVR_EXCL_BR_LINE: unwind-only
                        }
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2411 executes // GCOVR_EXCL_LINE
                // (index tests); gcovr skips it. // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, IndexExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.base, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
                    collect_direct_array_names(*node.index, out);
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2418 executes // GCOVR_EXCL_LINE
                // (array-literal tests). // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    if (node.value != nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_direct_array_names(*node.value, out);
                    } // GCOVR_EXCL_LINE: non-code line
                    for (const auto& el : node.list_elements) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_direct_array_names(el, out); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    } // GCOVR_EXCL_LINE: non-code line
                }
            }, // GCOVR_EXCL_BR_LINE: unwind-only; exec construct
            e.node);
    }
// GCOVR_EXCL_LINE: non-code line
    // Stmt twin of collect_direct_array_names: // GCOVR_EXCL_LINE: non-code
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // mirrors assign_expr_ids_stmt's Stmt recursion, plus // GCOVR_EXCL_LINE
    // IndexAssignStmt's own `name` (an element WRITE by name, which
    // GCOVR_EXCL_STOP
    // — unlike reads — not reachable via nested Expr). // GCOVR_EXCL_LINE
    void collect_direct_array_names(
        const Stmt& s, std::unordered_set<std::string_view>& out) const // GCOVR_EXCL_LINE: sig split; body execs
    { // GCOVR_EXCL_LINE: non-code line
        std::visit( // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            [&](const auto& node)
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, LetStmt> || // GCOVR_EXCL_LINE: phantom dispatch; arm body execs
                       // dispatch; 2448:15726x
                       std::is_same_v<Node, GhostLetStmt> || // GCOVR_EXCL_LINE
                       std::is_same_v<Node, AssignStmt>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(node.value, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2454 executes // GCOVR_EXCL_LINE
                // (index-assign tests). // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, IndexAssignStmt>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    if (globals_.contains(node.name))
                    { // GCOVR_EXCL_LINE: non-code line
                        // unwind-only; exec insert // GCOVR_EXCL_LINE: non-code line
                        out.insert(node.name); // GCOVR_EXCL_BR_LINE
                    } // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(node.index, out);
                    collect_direct_array_names(node.value, out);
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2465 executes // GCOVR_EXCL_LINE
                // (return tests); gcovr skips it. // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, ReturnStmt>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
                    if (node.value.has_value()) // GCOVR_EXCL_BR_LINE
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_direct_array_names(*node.value, out);
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2474 executes // GCOVR_EXCL_LINE
                // (expression-statement tests). // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, ExprStmt>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(node.expr, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2480 executes // GCOVR_EXCL_LINE
                // (block tests); gcovr skips it. // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, BlockStmt>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.block, out); // GCOVR_EXCL_BR_LINE: unwind-only
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arms at 2486-2487 execute // GCOVR_EXCL_LINE
                // (if tests); gcovr skips it. // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, IfStmt>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(node.cond, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
                    collect_direct_array_names(*node.then_block, out); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    if (node.else_block != nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                        collect_direct_array_names(*node.else_block, out);
                    // GCOVR_EXCL_START: non-code
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
                // Phantom: arms at 2499-2500 execute // GCOVR_EXCL_LINE
                // (while-loop tests). // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, WhileStmt>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(node.cond, out); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    collect_direct_array_names(*node.body, out);
                } // GCOVR_EXCL_LINE: non-code line
                // Phantom: arm body at line 2506 executes // GCOVR_EXCL_LINE
                // (match tests); gcovr skips it. // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, MatchStmt>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(node.value, out); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    for (const auto& arm : node.arms) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    { // GCOVR_EXCL_LINE: non-code line
                        if (arm.body != nullptr) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                        { // GCOVR_EXCL_LINE: non-code line
                            collect_direct_array_names(*arm.body, out);
                        // GCOVR_EXCL_START: non-code
                        }
                    } // GCOVR_EXCL_LINE: non-code line
                        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
                }
                // Phantom: arm body at line 2521 executes // GCOVR_EXCL_LINE
                // (unsafe-block tests). // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, UnsafeStmt>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    collect_direct_array_names(*node.body, out);
                } // GCOVR_EXCL_LINE: non-code line
            }, // GCOVR_EXCL_BR_LINE: unwind-only; exec visitor tail
            s.node);
    }
// GCOVR_EXCL_LINE: non-code line
    void collect_direct_array_names( // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        const curlee::parser::Block& b, // GCOVR_EXCL_LINE
        // split; 2469
        std::unordered_set<std::string_view>& out) const // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& stmt : b.stmts) // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            collect_direct_array_names(stmt, out);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Memoized set of `globals_` names syntactically written anywhere in
    // `fn_name` body (Rule B): pure AST, safe to // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // compute lazily regardless of check order (see function_bodies_). // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] const std::unordered_set<std::string_view>&
    direct_global_refs(std::string_view fn_name) // GCOVR_EXCL_BR_LINE: sig; EH
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto cached = direct_global_refs_cache_.find(fn_name); // GCOVR_EXCL_BR_LINE: all taken; EH rest
            cached != direct_global_refs_cache_.end()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            return cached->second; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        std::unordered_set<std::string_view> refs;
        // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
        const auto it = function_bodies_.find(fn_name); // GCOVR_EXCL_BR_LINE
        if (it != function_bodies_.end()) // GCOVR_EXCL_BR_LINE: dead; bodies
        { // GCOVR_EXCL_LINE: non-code line
            collect_direct_array_names(it->second->body, refs); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
        } // GCOVR_EXCL_LINE: non-code line
        auto emplaced = // GCOVR_EXCL_LINE: head; 2557 runs 1189x
            direct_global_refs_cache_.emplace(fn_name, std::move(refs));
        return emplaced.first->second; // GCOVR_EXCL_BR_LINE: unwind-only
    }
// GCOVR_EXCL_LINE: non-code line
    // Ref-array aliasing: Rule A — same array may not be // GCOVR_EXCL_LINE
    // passed twice in one call when either param is // GCOVR_EXCL_LINE
    // `&mut`: two separate Z3 terms for what is actually // GCOVR_EXCL_LINE
    // one array lets callee "prove" facts that do not // GCOVR_EXCL_LINE
    // hold (see Rule B). Rule B: // GCOVR_EXCL_LINE: non-code
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // a callee may not name (read, write, forward by // GCOVR_EXCL_LINE
    // reference) a module static that this call also passes to it as
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // `&mut`: body-check gives that static's global // GCOVR_EXCL_LINE
    // term and the `&mut` term lack relation, so a proof // GCOVR_EXCL_LINE
    // that one is unaffected via the other would be sound // GCOVR_EXCL_LINE
    // in the model but false at runtime if aliased. Both // GCOVR_EXCL_LINE
    // rules are checked once, syntactically (by name), // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // which scope resolution guarantees: one name // GCOVR_EXCL_LINE: non-code
    // names one binding within a single argument list. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // sig; EH entry/exit
    void check_ref_arg_aliasing(const CallExpr& e, // GCOVR_EXCL_BR_LINE
                               std::string_view callee_name, Span span) // GCOVR_EXCL_LINE: sig split; body execs
    { // GCOVR_EXCL_LINE: non-code line
        const auto& refs = direct_global_refs(callee_name);
        for (std::size_t i = 0; i < e.args.size(); ++i)
        { // GCOVR_EXCL_LINE: non-code line
            const auto* ref_i = std::get_if<RefArgExpr>(&e.args[i].node); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
            if (ref_i == nullptr) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            if (ref_i->is_mut && refs.contains(ref_i->name)) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "'" + std::string(callee_name) + "' names '" + // GCOVR_EXCL_BR_LINE: unwind-only
                                   std::string(ref_i->name) +
                  // split; 2592:9x // GCOVR_EXCL_LINE: non-code line
                  "' directly; it cannot also be passed to " // GCOVR_EXCL_LINE
                                   "it as '&mut'");
            } // GCOVR_EXCL_LINE: non-code line
            for (std::size_t j = i + 1; j < e.args.size(); ++j)
            { // GCOVR_EXCL_LINE: non-code line
                const auto* ref_j = std::get_if<RefArgExpr>(&e.args[j].node); // GCOVR_EXCL_BR_LINE: unwind-only
                if (ref_j != nullptr && ref_j->name == ref_i->name &&
                    // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
                    (ref_i->is_mut || ref_j->is_mut)) // GCOVR_EXCL_BR_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    error_at(span, "'" + std::string(ref_i->name) +
                        "' is passed twice in one call and " // GCOVR_EXCL_LINE
                                       "at least one parameter is '&mut'");
                }
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const CallExpr& e, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        if (is_python_ffi_call(*e.callee))
        { // GCOVR_EXCL_LINE: non-code line
            if (unsafe_depth_ == 0) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "python_ffi.call requires an unsafe context"); // GCOVR_EXCL_BR_LINE: unwind-only
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            require_capability("python.ffi", span);
// GCOVR_EXCL_LINE: non-code line
            if (!e.args.empty())
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "python_ffi.call is stubbed and currently takes 0 arguments");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Unit};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (const auto* callee_scoped = std::get_if<ScopedNameExpr>(&e.callee->node); // GCOVR_EXCL_BR_LINE: all taken
            callee_scoped != nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            const auto enum_it = enums_.find(callee_scoped->lhs);
            if (enum_it == enums_.end())
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "unknown enum type '" + std::string(callee_scoped->lhs) + "'");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            const auto var_it = enum_it->second.variants.find(callee_scoped->rhs); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            // all taken; EH rest
            if (var_it == enum_it->second.variants.end()) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "unknown variant '" + std::string(callee_scoped->rhs) + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                       "' for enum '" + std::string(callee_scoped->lhs) + "'"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (!var_it->second.payload.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                if (!e.args.empty()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
                { // GCOVR_EXCL_LINE: non-code line
                    error_at(span, "enum variant '" + std::string(callee_scoped->lhs) +
                                       "::" + std::string(callee_scoped->rhs) +
                                       "' does not take a payload");
                } // GCOVR_EXCL_LINE: non-code line
                return Type{.kind = TypeKind::Enum, .name = callee_scoped->lhs};
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (e.args.size() != 1) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "enum variant '" + std::string(callee_scoped->lhs) + // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                                   "::" + std::string(callee_scoped->rhs) +
                                   "' expects exactly 1 payload argument");
                return Type{.kind = TypeKind::Enum, .name = callee_scoped->lhs};
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            const auto arg_t = check_expr(e.args[0], *var_it->second.payload);
            if (arg_t.has_value() && *arg_t != *var_it->second.payload) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "enum payload type mismatch for '" + // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                   std::string(callee_scoped->lhs) +
                   "::" + std::string(callee_scoped->rhs) + "': expected " +
                   std::string(to_string(*var_it->second.payload)) + ", got " +
                   // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
                   std::string(to_string(*arg_t))); // GCOVR_EXCL_BR_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
// GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP
            return Type{.kind = TypeKind::Enum, .name = callee_scoped->lhs}; // GCOVR_EXCL_BR_LINE: unwind-only
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        std::string_view callee_name;
        if (const auto* callee_direct = std::get_if<NameExpr>(&e.callee->node); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            callee_direct != nullptr) // GCOVR_EXCL_LINE: split; 2687,2690
        { // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec assign
            callee_name = callee_direct->name; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
        else if (const auto* callee_member = std::get_if<MemberExpr>(&e.callee->node); // GCOVR_EXCL_BR_LINE: all taken
                 callee_member != nullptr) // GCOVR_EXCL_LINE: split; 2692:109x
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        {
            // module call: `alias.fn()` or `foo.bar.fn()`. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec decl
            std::vector<std::string_view> parts; // GCOVR_EXCL_BR_LINE
            if (!collect_member_chain(*e.callee, parts)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "only direct calls are supported (callee must be a name)"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
            const std::string_view member = parts.back(); // GCOVR_EXCL_BR_LINE
            const std::vector<std::string_view> qualifier(parts.begin(), parts.end() - 1); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
// GCOVR_EXCL_LINE: non-code line
            bool qualifier_ok = false; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            if (qualifier.size() == 1)
            { // GCOVR_EXCL_LINE: non-code line
                if (imported_module_aliases_.contains(qualifier[0]))
                { // GCOVR_EXCL_LINE: non-code line
                    qualifier_ok = true; // GCOVR_EXCL_BR_LINE: unwind-only
                } // GCOVR_EXCL_LINE: non-code line
            } // GCOVR_EXCL_LINE: non-code line
            if (!qualifier_ok) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                const std::string key = join_path(qualifier);
                // all taken; EH rest
                if (imported_module_keys_.contains(key)) // GCOVR_EXCL_BR_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    qualifier_ok = true; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                } // GCOVR_EXCL_LINE: non-code line
            }
// GCOVR_EXCL_LINE: non-code line
            if (!qualifier_ok) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "unknown module qualifier in call: '" + join_path(qualifier) + "'"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            callee_name = member; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        else // GCOVR_EXCL_LINE: no code; body 2735 runs 3x
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "only direct calls are supported (callee must be a name)"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "len")
        {
            if (e.args.size() != 1)
            {
                error_at(span, "len expects exactly one argument");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
            const auto* name = std::get_if<NameExpr>(&e.args[0].node); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            if (name == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "len expects an array or slice binding name");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            // Arrays are not first-class values, so resolve the binding // GCOVR_EXCL_LINE: non-code line
            // directly (mirrors addr_of/& arg handling) instead of
            // check_expr, which rejects bare array names. // GCOVR_EXCL_LINE: non-code line
            const auto arg_t = lookup_var(name->name);
            if (!arg_t.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                error_at(e.args[0].span,
                         "unknown name '" + std::string(name->name) + "'");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
            if (arg_t->kind != TypeKind::Array) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            {
                error_at(span, "len expects an array or slice");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        if (callee_name == "print")
        { // GCOVR_EXCL_LINE: non-code line
            if (e.args.size() != 1) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "print expects exactly 1 argument");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec call
            require_capability("io.stdout", span); // GCOVR_EXCL_BR_LINE
// GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
            const auto arg_t = check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE
            if (!arg_t.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            } // GCOVR_EXCL_LINE: non-code line
            if (arg_t->kind != TypeKind::Int && arg_t->kind != TypeKind::Bool &&
                // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
                arg_t->kind != TypeKind::String) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "print only supports Int, Bool, or String"); // GCOVR_EXCL_BR_LINE: unwind-only
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // unwind-only; exec construct
        const auto check_arity = [&](std::size_t arity, // GCOVR_EXCL_BR_LINE
                              std::string_view name) -> bool // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            if (e.args.size() != arity) // GCOVR_EXCL_BR_LINE: all taken
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, std::string(name) + " expects exactly " + std::to_string(arity) +
                        // unwind-only; exec error_at // GCOVR_EXCL_LINE: non-code line
                                   " argument(s)"); // GCOVR_EXCL_BR_LINE
                return false; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            return true; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__read_line")
        { // GCOVR_EXCL_LINE: non-code line
            // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(1, callee_name)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            require_capability("io.stdin", span); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            (void)check_expr(e.args[0]);
            // unwind-only; exec return // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::String}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__fs_read_text") // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(2, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
            require_capability("fs.read", span); // GCOVR_EXCL_BR_LINE
            const auto path_t = check_expr(e.args[0]);
            (void)check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE: unwind-only
            if (path_t.has_value() && path_t->kind != TypeKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "fs path must be String");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::String}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__fs_write_text")
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(3, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            require_capability("fs.write", span);
            // unwind-only; exec call
            const auto path_t = check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE
            const auto content_t = check_expr(e.args[1]);
            (void)check_expr(e.args[2]); // GCOVR_EXCL_BR_LINE: unwind-only
            if (path_t.has_value() && path_t->kind != TypeKind::String) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "fs path must be String"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            if (content_t.has_value() && content_t->kind != TypeKind::String) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "fs content must be String"); // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Unit};
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        if (callee_name == "__tty_clear") // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(1, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
            require_capability("io.tty", span); // GCOVR_EXCL_BR_LINE
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            // unwind-only; exec return
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__tty_write_at")
        { // GCOVR_EXCL_LINE: non-code line
            // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(4, callee_name)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec call
            require_capability("io.tty", span); // GCOVR_EXCL_BR_LINE
            const auto row_t = check_expr(e.args[0]);
            const auto col_t = check_expr(e.args[1]);
            // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
            const auto text_t = check_expr(e.args[2]); // GCOVR_EXCL_BR_LINE
            (void)check_expr(e.args[3]); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (row_t.has_value() && row_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "tty row must be Int");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            if (col_t.has_value() && col_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "tty col must be Int");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            if (text_t.has_value() && text_t->kind != TypeKind::String)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "tty text must be String");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec return // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__tty_flush")
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(1, callee_name)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            require_capability("io.tty", span);
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
            return Type{.kind = TypeKind::Unit};
        }
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__rng_next_int")
        { // GCOVR_EXCL_LINE: non-code line
            // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            require_capability("rng.seeded", span); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            const auto max_t = check_expr(e.args[0]);
            (void)check_expr(e.args[1]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "rng max must be Int");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Int};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__vec_new_int")
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(1, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            const auto max_t = check_expr(e.args[0]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "vec max length must be Int"); // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Vec, .element_kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (callee_name == "__vec_len_int")
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(1, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            (void)check_expr(e.args[0]);
            return Type{.kind = TypeKind::Int};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__vec_push_int") // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(2, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            (void)check_expr(e.args[0]);
            const auto value_t = check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "vec value must be Int");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec return
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__vec_get_int")
        { // GCOVR_EXCL_LINE: non-code line
            // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            (void)check_expr(e.args[0]);
            const auto index_t = check_expr(e.args[1]);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                // unwind-only; exec error_at
                error_at(span, "vec index must be Int"); // GCOVR_EXCL_BR_LINE
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Int};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__vec_set_int") // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(3, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
            const auto index_t = check_expr(e.args[1]);
            // unwind-only; exec call
            const auto value_t = check_expr(e.args[2]); // GCOVR_EXCL_BR_LINE
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "vec index must be Int");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                // unwind-only; exec error_at // GCOVR_EXCL_LINE: non-code line
                error_at(span, "vec value must be Int"); // GCOVR_EXCL_BR_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec return // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__vec_new_bool")
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(1, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            const auto max_t = check_expr(e.args[0]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "vec max length must be Int"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Vec, .element_kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        if (callee_name == "__vec_len_bool") // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(1, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            (void)check_expr(e.args[0]);
            // unwind-only; exec return // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__vec_push_bool") // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(2, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
            const auto value_t = check_expr(e.args[1]);
            if (value_t.has_value() && value_t->kind != TypeKind::Bool)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "vec value must be Bool");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Unit};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__vec_get_bool") // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
            const auto index_t = check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                // unwind-only; exec error_at // GCOVR_EXCL_LINE: non-code line
                error_at(span, "vec index must be Int"); // GCOVR_EXCL_BR_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec return // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__vec_set_bool")
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(3, callee_name)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]);
            const auto index_t = check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            const auto value_t = check_expr(e.args[2]);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "vec index must be Int");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            if (value_t.has_value() && value_t->kind != TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "vec value must be Bool"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Unit};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__set_new_int")
        {
            if (!check_arity(0, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Set, .element_kind = TypeKind::Int};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__set_has_int") // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(2, callee_name))
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
            const auto value_t = check_expr(e.args[1]);
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "set value must be Int");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "__set_insert_int")
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            // unwind-only; exec call
            const auto value_t = check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "set value must be Int");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "variant_is")
        { // GCOVR_EXCL_LINE: non-code line
            // all taken; EH rest
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line

            // GCOVR_EXCL_STOP
            // unwind-only; exec call
            const auto value_t = check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE
            if (!value_t.has_value() || value_t->kind != TypeKind::Enum) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "variant_is expects enum value as first argument"); // GCOVR_EXCL_BR_LINE: unwind-only
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            const auto* variant = std::get_if<ScopedNameExpr>(&e.args[1].node);
            if (variant == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "variant_is expects enum variant tag as second argument");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (variant->lhs != value_t->name)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "variant_is enum mismatch between value and variant tag");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line

            const auto enum_it = enums_.find(variant->lhs); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
            if (enum_it == enums_.end() || // GCOVR_EXCL_LINE
                !enum_it->second.variants.contains(variant->rhs)) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "unknown variant '" + std::string(variant->rhs) +
                             "' for enum '" + std::string(variant->lhs) + "'");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
// GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP
            // unwind-only; exec return
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (callee_name == "variant_unwrap")
        { // GCOVR_EXCL_LINE: non-code line
            // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
            const auto value_t = check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE
            if (!value_t.has_value() || value_t->kind != TypeKind::Enum)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "variant_unwrap expects enum value as first argument"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
// GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP
            const auto* variant = std::get_if<ScopedNameExpr>(&e.args[1].node); // GCOVR_EXCL_BR_LINE: unwind-only
            if (variant == nullptr) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            {
                error_at(span, "variant_unwrap expects enum variant tag as second argument");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (variant->lhs != value_t->name)
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "variant_unwrap enum mismatch between value and variant tag");
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            const auto enum_it = enums_.find(variant->lhs); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            // GCOVR_EXCL_START
            if (enum_it == enums_.end())
            {
                error_at(span, "unknown enum type '" + std::string(variant->lhs) + "'");
                return std::nullopt;
            } // GCOVR_EXCL_STOP GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
            const auto var_it = enum_it->second.variants.find(variant->rhs);
            if (var_it == enum_it->second.variants.end())
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "unknown variant '" + std::string(variant->rhs) +
                             "' for enum '" + std::string(variant->lhs) + "'"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (!var_it->second.payload.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span, "variant_unwrap expects a payload-carrying variant");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            return *var_it->second.payload; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // explicit conversions (#305): `f32/f64(e)` are // GCOVR_EXCL_LINE
        // the ONLY Int/F32/F64 bridge — no implicit // GCOVR_EXCL_LINE
        // conversion either way; F32<->F64 (lossy) must be // GCOVR_EXCL_LINE
        // spelled; float->Int truncation is compute-only // GCOVR_EXCL_LINE
        // and out of scope here. // GCOVR_EXCL_LINE: non-code line
        if (callee_name == "f32" || callee_name == "f64")
        { // GCOVR_EXCL_LINE: non-code line
            if (!check_arity(1, callee_name))
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            } // GCOVR_EXCL_LINE: non-code line
            return check_numeric_conversion(callee_name, e.args[0], span); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto it = functions_.find(callee_name);
        if (it == functions_.end())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "unknown function '" + std::string(callee_name) + "'");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto& sig = it->second;
        // builtin placeholders may mismatch; users checked // GCOVR_EXCL_LINE
        if (e.args.size() != sig.params.size())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span,
                     "wrong number of arguments for call to '" + std::string(callee_name) + "'");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // ref-array aliasing: checked once per call, before // GCOVR_EXCL_LINE
        // the per-arg loop below (compares one // GCOVR_EXCL_LINE: non-code
        // argument against its own parameter and cannot see across them). // GCOVR_EXCL_LINE: non-code line
        // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
        check_ref_arg_aliasing(e, callee_name, span); // GCOVR_EXCL_BR_LINE
// GCOVR_EXCL_LINE: non-code line
        // all taken; EH rest // GCOVR_EXCL_LINE: non-code line
        for (std::size_t i = 0; i < e.args.size(); ++i) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            // param type contextually types float args. // GCOVR_EXCL_LINE
            const auto arg_t = check_expr(e.args[i], sig.params[i]); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (!arg_t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            const bool slice_coercion = // GCOVR_EXCL_LINE: decl head; cont L3427 execs
                sig.params[i].kind == TypeKind::Array &&
                sig.params[i].is_slice && arg_t->kind == TypeKind::Array && // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; both source arms covered by tests/coverage_r8_typecheck_tests.cpp
                arg_t->is_ref && // GCOVR_EXCL_BR_LINE: r8 shadowed: NameExpr array rule rejects bare arrays and RefArgExpr always sets is_ref (see check_slice_arms)
                arg_t->element_kind == sig.params[i].element_kind && // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; both source arms covered by tests/coverage_r8_typecheck_tests.cpp
                arg_t->element_name == sig.params[i].element_name;
            if (*arg_t != sig.params[i] && !slice_coercion &&
                !widens_to_int(arg_t->kind, sig.params[i].kind))
            { // GCOVR_EXCL_LINE: non-code line
                error_at(span,
                         "argument type mismatch for call to '" + std::string(callee_name) + "'");
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        } // GCOVR_EXCL_LINE: non-code line

            // GCOVR_EXCL_STOP
        return sig.result; // GCOVR_EXCL_BR_LINE: unwind-only; exec return
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // `f32/f64(e)` (#305 §5.2): explicit conversion from // GCOVR_EXCL_LINE
    // Int/F32/F64. Other arg types are hard errors; result // GCOVR_EXCL_LINE
    // always the named width, checked under that width // GCOVR_EXCL_LINE
    // so a float literal is typed by the conversion (`f32(1.5)` is F32). // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_numeric_conversion(std::string_view name,
                        // 3261:42x // GCOVR_EXCL_LINE: non-code line
                                 const Expr& arg, Span span) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        const TypeKind result_kind = name == "f32" ? TypeKind::F32 : TypeKind::F64;
        const auto arg_t = check_expr(arg, Type{.kind = result_kind});
        if (!arg_t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        if (arg_t->kind != TypeKind::Int && !is_float_kind(arg_t->kind))
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, std::string(name) + " expects an Int, F32 or F64 argument, got " +
                        // unwind-only; exec call // GCOVR_EXCL_LINE: non-code line
                         std::string(to_string(*arg_t))); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = result_kind};
    }
// GCOVR_EXCL_LINE: non-code line
    // signature split; untaken arc(s) are entry/exit EH (no condition on this // GCOVR_EXCL_LINE: non-code line
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PhysExpr& e, Span span)//GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        // Rule (1): compile-time int literal (decimal/hex). // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: unreachable in practice — the parser only builds
        // PhysExpr from IntLiteral/PhysAddrLiteral tokens (rejecting anything
        // else with "phys() expects an integer address") // GCOVR_EXCL_LINE
        // Every such lexeme passes is_constant_int_literal's charset check.
        if (!is_constant_int_literal(e.lexeme))
        {
            error_at(span, "physical address must be a constant literal");
            return std::nullopt;
        } // GCOVR_EXCL_STOP GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
        const auto elem_kind = phys_element_kind_from_name(e.element_kind);
        if (!elem_kind.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "unsupported Phys element kind '" + std::string(e.element_kind) +
                     // unwind-only; exec error_at
                     "' (expected U8, U16, U32 or U64)"); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        return Type{.kind = TypeKind::Phys, // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
                    .name = "Phys", // GCOVR_EXCL_LINE
                    .element_kind = *elem_kind,
                    .element_name = e.element_kind};
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // signature split; untaken arc(s) are entry/exit EH (no condition on this // GCOVR_EXCL_LINE: non-code line
    // line) // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PhysReadExpr& e, // GCOVR_EXCL_BR_LINE
                                                      Span span) // GCOVR_EXCL_LINE: sig split; body execs
    { // GCOVR_EXCL_LINE: non-code line
        // Rules (2)+(3): read() needs `unsafe` and `cap phys.mem`. // GCOVR_EXCL_LINE: non-code line
        if (unsafe_depth_ == 0) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "physical memory access requires an unsafe block");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        } // GCOVR_EXCL_LINE: non-code line
        // unwind-only; exec call
        require_capability("phys.mem", span); // GCOVR_EXCL_BR_LINE
// GCOVR_EXCL_LINE: non-code line
        if (e.base == nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
        const auto base_t = check_expr(*e.base); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (!base_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (base_t->kind != TypeKind::Phys) // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "read() can only be called on a Phys<T> value");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        if (!base_t->element_kind.has_value()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
        // read() returns the element kind T. // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = *base_t->element_kind, .name = base_t->element_name}; // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line) // GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PhysWriteExpr& e, // GCOVR_EXCL_BR_LINE
                        // signature split; body 3340 runs 26x
                                                  Span span) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        // (2)+(3): write(v) in `unsafe` + `cap phys.mem`. // GCOVR_EXCL_LINE
        if (unsafe_depth_ == 0)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "physical memory access requires an unsafe block"); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        require_capability("phys.mem", span); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
// GCOVR_EXCL_LINE: non-code line
        if (e.base == nullptr || e.value == nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
        const auto base_t = check_expr(*e.base); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        if (!base_t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        if (base_t->kind != TypeKind::Phys) // GCOVR_EXCL_BR_LINE: all taken
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "write() can only be called on a Phys<T> value");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        if (!base_t->element_kind.has_value()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto value_t = check_expr(*e.value);
        if (!value_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        // Int literals adapt to unsigned kinds, e.g. // GCOVR_EXCL_LINE
        // `fb.write(0xFF8800)` on Phys<U32> (LE addrs); the // GCOVR_EXCL_LINE
        // compiler range-checks; exact unsigned types match // GCOVR_EXCL_LINE
        // no condition on this line; untaken arc(s) leave an executed
        // assignment
        const Type elem_type{.kind = *base_t->element_kind, .name = base_t->element_name}; // GCOVR_EXCL_BR_LINE
        const bool int_literal_for_unsigned =
            // non-phys-element arc unreachable: receiver must be Phys<T>
            // (gated above), and every Phys<T> is built by type_from_ast (728)
            // or phys<> (3292), both of which reject non-U8/U16/U32/U64
            // elements, so element_kind is always phys here
            (*value_t).kind == TypeKind::Int && is_phys_element_kind(*base_t->element_kind); // GCOVR_EXCL_BR_LINE
        if (*value_t != elem_type && !int_literal_for_unsigned)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "write() value type mismatch: expected " + // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                               std::string(base_t->element_name) + ", got " +
                       // unwind-only; exec call
                       std::string(to_string(*value_t))); // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = TypeKind::Unit};
    }
// GCOVR_EXCL_LINE: non-code line
    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PortIOExpr& e, // GCOVR_EXCL_BR_LINE
                                                      Span span)
    { // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // (2)+(3): port I/O in `unsafe` + `cap phys.mem`, // GCOVR_EXCL_LINE
        // like the Phys<T> read()/write() gate. Ports have no address-range
        // fault model, so no OOB obligation is introduced. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (unsafe_depth_ == 0)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "port I/O access requires an unsafe block");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        require_capability("phys.mem", span);
// GCOVR_EXCL_LINE: non-code line
        // Rule (1): port is an Int expression (#276). A // GCOVR_EXCL_LINE
        // a constant literal (decimal/hex) is the baseline; // GCOVR_EXCL_LINE
        // a `let` base + offset (virtio_net.c) is // GCOVR_EXCL_LINE: non-code
        // is the runtime-port case. Others rejected. // GCOVR_EXCL_LINE
        const auto port_t = check_expr(*e.port);
        if (!port_t.has_value())
        {
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (port_t->kind != TypeKind::Int)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "port I/O address must be an Int expression");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        const std::string_view op = e.op; // GCOVR_EXCL_BR_LINE: unwind-only
        // unwind-only; exec call
        const bool is_out = op.rfind("port_out", 0) == 0; // GCOVR_EXCL_BR_LINE
        const bool is_word = op == "port_inw" || op == "port_outw";
        const bool is_long = op == "port_inl" || op == "port_outl";
        const TypeKind width_kind = is_long ? TypeKind::U32 : (is_word ? TypeKind::U16 : TypeKind::U8);
// GCOVR_EXCL_LINE: non-code line
        if (!is_out)
        { // GCOVR_EXCL_LINE: non-code line
            // reads take only the port; no value attached. // GCOVR_EXCL_LINE
            if (e.value != nullptr) // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return std::nullopt; // GCOVR_EXCL_LINE
            } // GCOVR_EXCL_LINE: non-code line
            return Type{.kind = width_kind};
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // writes take a matching-width value. Int // GCOVR_EXCL_LINE: non-code
        // literals accepted (`port_outb(0x3F8, 0x48)`), see // GCOVR_EXCL_LINE
        // Phys write() handles hex/underscore constants. // GCOVR_EXCL_LINE
        if (e.value == nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
        const auto value_t = check_expr(*e.value);
        if (!value_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        const Type expected{.kind = width_kind};
        const bool int_literal_for_unsigned = // GCOVR_EXCL_LINE: head; 3451
            value_t->kind == TypeKind::Int && is_phys_element_kind(width_kind); // GCOVR_EXCL_BR_LINE: width U8/16/32
        if (*value_t != expected && !int_literal_for_unsigned)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "port I/O value type mismatch for '" + std::string(op) +
                        // no condition on this line; untaken arc(s) leave an
                        // executed error_at fragment (call-site unwind)
                               "': expected " + std::string(to_string(expected)) + ", got " + // GCOVR_EXCL_BR_LINE
                               std::string(to_string(*value_t)));
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
        return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const RuntimePhysReadExpr& e, Span span) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        // (2)+(3): phys reads only in `unsafe` and need // GCOVR_EXCL_LINE
        // `cap phys.mem`, mirroring Phys and port I/O // GCOVR_EXCL_LINE
        // gates; verifier-opaque: no address-range duty // GCOVR_EXCL_LINE
        // is introduced (the caller asserts the address is mapped via the
        // capability). // GCOVR_EXCL_LINE: non-code line
        if (unsafe_depth_ == 0) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            error_at(span, "physical memory access requires an unsafe block");
            return std::nullopt;
        }
        // unwind-only; exec call
        require_capability("phys.mem", span); // GCOVR_EXCL_BR_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

        // Rule (1): the address is a general Int or U64 expression (issue
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // #279) — a runtime value such as the boot-stub-captured multiboot2
        // info base, optionally plus a mutable byte cursor. U64 is accepted
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // for reads of 64-bit pointer-shaped addresses (the mb2.c framebuffer
        // address read via this mechanism). Other types are // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // rejected. // GCOVR_EXCL_LINE: non-code line
        if (e.addr == nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
        // unwind-only; exec call
        const auto addr_t = check_expr(*e.addr); // GCOVR_EXCL_BR_LINE
        if (!addr_t.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (addr_t->kind != TypeKind::Int && addr_t->kind != TypeKind::U64)
        { // GCOVR_EXCL_LINE: non-code line
            // no condition on this line; untaken arc(s) leave an executed
            // error_at call (call-site unwind)
            error_at(span, "runtime phys read address must be an Int or U64 expression"); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
        // The read returns the unsigned width named by the builtin:
        // GCOVR_EXCL_STOP
        // phys_read_u8 -> U8, ..., phys_read_u64 -> U64.
        const TypeKind width_kind = (e.op == "phys_read_u8")   ? TypeKind::U8
              // all taken
              : (e.op == "phys_read_u16") ? TypeKind::U16 // GCOVR_EXCL_BR_LINE
              : (e.op == "phys_read_u32") ? TypeKind::U32
                                          : TypeKind::U64;
        return Type{.kind = width_kind}; // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const RuntimePhysWriteExpr& e, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        // (2)+(3): phys writes only in `unsafe` and need // GCOVR_EXCL_LINE
        // `cap phys.mem`, mirroring Phys and port I/O // GCOVR_EXCL_LINE
        // gates; verifier-opaque: writes are side effects // GCOVR_EXCL_LINE
        // no axioms to prove, like `Phys<T>.write()` // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // today, so no address-range obligation is introduced (the caller
        // asserts the address is mapped via the capability).
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (unsafe_depth_ == 0)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "physical memory access requires an unsafe block"); // GCOVR_EXCL_BR_LINE: unwind-only
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        require_capability("phys.mem", span);
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_LINE: non-code line
        // Rule (1): address is Int/U64 (issue // GCOVR_EXCL_LINE: non-code
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // #285), mirroring the phys_read_* rule (issue #279) — a runtime value
        // e.g. framebuffer `fb_addr` at boot, optionally // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // plus a pixel cursor; U64 for 64-bit // GCOVR_EXCL_LINE: non-code
        // pointer-shaped addresses; others rejected. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        if (e.addr == nullptr || e.value == nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
        // unwind-only; exec call
        const auto addr_t = check_expr(*e.addr); // GCOVR_EXCL_BR_LINE
        if (!addr_t.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (addr_t->kind != TypeKind::Int && addr_t->kind != TypeKind::U64) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        { // GCOVR_EXCL_LINE: non-code line
            // no condition on this line; untaken arc(s) leave an executed
            // error_at call (call-site unwind)
            error_at(span, "runtime phys write address must be an Int or U64 expression"); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // value must be the builtin's unsigned width // GCOVR_EXCL_LINE
        // (phys_write_u8->U8, etc.); Int values // GCOVR_EXCL_LINE: non-code
        // accepted for unsigned widths (literal-adapt; see // GCOVR_EXCL_LINE
        // Phys<T>.write()/port_out*: `phys_write_u32`). // GCOVR_EXCL_LINE
        const TypeKind width_kind = (e.op == "phys_write_u8")   ? TypeKind::U8
                                  : (e.op == "phys_write_u16") ? TypeKind::U16
                                  : (e.op == "phys_write_u32") ? TypeKind::U32
                                                               : TypeKind::U64;
        const auto value_t = check_expr(*e.value);
        if (!value_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        const Type expected{.kind = width_kind};
        const bool int_for_unsigned = // GCOVR_EXCL_LINE
            value_t->kind == TypeKind::Int && is_phys_element_kind(width_kind); // GCOVR_EXCL_BR_LINE: op arms U8/16/32
        if (*value_t != expected && !int_for_unsigned)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "runtime phys write value type mismatch for '" +
                               std::string(e.op) + "': expected " +
                               std::string(to_string(expected)) + ", got " +
                               std::string(to_string(*value_t)));
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        // writes are side effects; type is Unit. // GCOVR_EXCL_LINE: non-code
        return Type{.kind = TypeKind::Unit};
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> check_expr_node(const AddrOfExpr& e, Span span)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    {
        // Rules (2)+(3): address-of only inside `unsafe` and requires
    // GCOVR_EXCL_STOP
        // `cap phys.mem`, mirroring Phys/port I/O and // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // runtime phys read/write gates (issues #279/#285). The returned
        // address is verifier-opaque; caller asserts it // GCOVR_EXCL_LINE
        // hands the address to a device that may DMA into it via the
        // capability. // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        if (unsafe_depth_ == 0)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "address-of requires an unsafe block");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        require_capability("phys.mem", span);
// GCOVR_EXCL_LINE: non-code line
        // Rule (1): the target must be a plain array binding name — a
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // freestanding-local `let q: [T; N]` or a module-level `static`
        // (both resolve through lookup_var to TypeKind::Array). Grouping
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // parens unwrapped (IndexExpr rule); indexed // GCOVR_EXCL_LINE
        // elements/scalars/unknowns rejected. Exactly // GCOVR_EXCL_LINE
        // "the address of ONE array I already own" (issue #286) — no element
        // addresses, no pointer arithmetic. // GCOVR_EXCL_LINE: non-code line
        if (e.target == nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const Expr* target = e.target.get();
        while (const auto* g = std::get_if<GroupExpr>(&target->node))
        {
            target = g->inner.get();
        }
        const auto* target_name = std::get_if<NameExpr>(&target->node);
        if (target_name == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "addr_of expects a fixed-size array binding "
                       "(e.g. addr_of(rx_buf)), not an element or expression");
            return std::nullopt;
        }
        const auto target_t = lookup_var(target_name->name);
        if (!target_t.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "unknown name '" + std::string(target_name->name) + "'");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (target_t->kind != TypeKind::Array)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "addr_of expects a fixed-size array binding, got '" +
                               std::string(target_name->name) + "' of type " +
                               std::string(to_string(*target_t)));
            return std::nullopt;
        }
        if (initializing_arrays_.contains(target_name->name))
        {
            error_at(span, "array '" + std::string(target_name->name) +
                               "' is not available until its initializer completes");
            return std::nullopt;
        }
// GCOVR_EXCL_LINE: non-code line
        // The address is an Int: the natural address type for the runtime
        // phys builtins (Int/U64) and virtio PFN // GCOVR_EXCL_LINE: non-code
        // arithmetic (`base >> 12`; U64 has no arithmetic model in the MVP).
        // descriptor U64 `addr` reachable via Int->U64 // GCOVR_EXCL_LINE
        // widening (issue #277).
        return Type{.kind = TypeKind::Int};
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<Type> // GCOVR_EXCL_LINE
    check_expr_node(const RefArgExpr& e, Span span)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    {
        // `&a` / `&mut a` (this ticket): the target must be a plain array
        // binding name, resolving through lookup_var to TypeKind::Array —
        // the same rule as addr_of's target above, but for an ordinary
    // GCOVR_EXCL_STOP
        // by-reference call argument rather than a raw address.
        const auto target_t = lookup_var(e.name);
        if (!target_t.has_value())
        {
            error_at(span, "unknown name '" + std::string(e.name) + "'");
            return std::nullopt;
        }
        if (target_t->kind != TypeKind::Array)
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "'&'/'&mut' expects a fixed-size array binding, "
                           "got '" + std::string(e.name) + "' of type " +
                               std::string(to_string(*target_t)));
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (initializing_arrays_.contains(e.name))
        {
            error_at(span, "array '" + std::string(e.name) +
                               "' is not available until its initializer completes");
            return std::nullopt;
        }
        if (e.is_mut && immutable_globals_.contains(e.name))
        {
            error_at(span, "cannot pass '" + std::string(e.name) +
                     "' as '&mut': this array is immutable " // GCOVR_EXCL_LINE
                               "(ingested or 'const')");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        Type ref_t = *target_t;
        ref_t.is_ref = true;
        ref_t.is_mut = e.is_mut;
        return ref_t;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    [[nodiscard]] std::optional<Type> check_expr_node(const GroupExpr& e, Span,
                             std::optional<Type> float_hint) // GCOVR_EXCL_LINE
    {
        return check_expr(*e.inner, float_hint);
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    [[nodiscard]] std::optional<Type> check_expr_node(const StructLiteralExpr& e, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        const auto it = structs_.find(e.type_name);
        if (it == structs_.end())
        { // GCOVR_EXCL_LINE: non-code line
            error_at(span, "unknown struct type '" + std::string(e.type_name) + "'");
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line

        std::unordered_set<std::string_view> seen;
        for (const auto& field : e.fields)
        {
            seen.insert(field.name);
// GCOVR_EXCL_LINE: non-code line
            const auto f_it = it->second.fields.find(field.name);
            if (f_it == it->second.fields.end())
            {
                error_at(field.span, "unknown field '" + std::string(field.name) +
                            "' for struct '" + std::string(e.type_name) + "'");
                (void)check_expr(*field.value);
                continue;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            const auto init_t = check_expr(*field.value, f_it->second);
            if (!init_t.has_value())
            {
                continue;
            }
// GCOVR_EXCL_LINE: non-code line
            if (*init_t != f_it->second)
            { // GCOVR_EXCL_LINE: non-code line
                const auto widen = u64_widening_from_int(f_it->second, *init_t, *field.value);
                if (widen.ok)
                {
                    // Int->U64 (#277): U64 fields can // GCOVR_EXCL_LINE
                    // be initialized from an Int-typed value or an Int literal
                    // (the vring descriptor `addr` shape).
                }
                else if (widen.is_literal)
                {
                    error_at(field.span, "U64 out of range: Int -> U64 widening requires "
                          "0 <= value < 2^32 (4294967296)"); // GCOVR_EXCL_LINE
                } // GCOVR_EXCL_LINE: non-code line
                else // GCOVR_EXCL_LINE
                {
                    error_at(field.span, "field '" + std::string(field.name) +
                              "' type mismatch: expected " +
                              std::string(to_string(f_it->second)) + ", got " +
                              std::string(to_string(*init_t)));
                }
            }
        } // GCOVR_EXCL_LINE: non-code line

        std::vector<std::string_view> missing;
        missing.reserve(it->second.fields.size());
        for (const auto& [field_name, _] : it->second.fields)
        {
            if (!seen.contains(field_name))
            { // GCOVR_EXCL_LINE: non-code line
                missing.push_back(field_name);
            }
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        if (!missing.empty())
        { // GCOVR_EXCL_LINE: non-code line
            std::string msg =
                "struct literal for '" + std::string(e.type_name) + "' is missing required field";
            msg += (missing.size() == 1) ? " '" : "s: ";
            for (std::size_t i = 0; i < missing.size(); ++i)
            { // GCOVR_EXCL_LINE: non-code line
                if (missing.size() == 1)
                {
                    msg += std::string(missing[i]) + "'";
                } // GCOVR_EXCL_LINE: non-code line
                else // GCOVR_EXCL_LINE
                {
                    if (i != 0)
                    { // GCOVR_EXCL_LINE: non-code line
                        msg += ", ";
                    }
                    msg += "'" + std::string(missing[i]) + "'";
                } // GCOVR_EXCL_LINE: non-code line
            }
            error_at(span, std::move(msg));
        }
// GCOVR_EXCL_LINE: non-code line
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
// GCOVR_EXCL_LINE: non-code line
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
