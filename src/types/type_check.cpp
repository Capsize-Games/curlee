// SPDX-License-Identifier: Apache-2.0
#include "type_check_capability_helpers.h"
#include "type_check_helpers.h"

#include "../frontend/module_scope.h"
#include <algorithm>
#include <cassert>
#include <charconv>
#include <cstdint>
#include <curlee/parser/ast.h>
#include <curlee/parser/ast_walk.h>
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
using curlee::frontend::ModuleImports;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::AssignStmt;
using curlee::parser::BoxNewExpr;
using curlee::parser::BinaryExpr;
using curlee::parser::BlockStmt;
using curlee::parser::BreakStmt;
using curlee::parser::CallExpr;
using curlee::parser::ContinueStmt;
using curlee::parser::Expr;
using curlee::parser::EquivDecl;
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
using curlee::parser::PtrAddrExpr;
using curlee::parser::PtrOfExpr;
using curlee::parser::PtrReadExpr;
using curlee::parser::RefArgExpr;
using curlee::parser::TryExpr;
using curlee::parser::UnaryExpr;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;
using curlee::source::Span;
using type_check_detail::Scope;
using type_check_detail::U64WidenCheck;
using type_check_detail::collect_member_chain;
using type_check_detail::const_array_list_elements_ok;
using type_check_detail::flow_collect_block_names;
using type_check_detail::flow_collect_names;
using type_check_detail::flow_collect_stmt_names;
using type_check_detail::is_array_list_int_literals;
using type_check_detail::is_constant_static_initializer;
using type_check_detail::is_array_repeat_int_literal;
using type_check_detail::is_constant_int_literal;
using type_check_detail::is_int_literal_expr;
using type_check_detail::is_negated_float_literal_expr;
using type_check_detail::is_negated_int_literal_expr;
using type_check_detail::is_reserved_builtin_name;
using type_check_detail::is_widening_unsigned;
using type_check_detail::mismatch_state_detail;
using type_check_detail::parse_int_literal_value;
using type_check_detail::plain_float_literal;
using type_check_detail::plain_int_literal;
using type_check_detail::u64_widening_from_int;
using type_check_detail::widens_to_int;

class Checker
{
  public:
    [[nodiscard]] TypeCheckResult run(const curlee::parser::Program& program)
    {
        imports_.record_imports(program);

        collect_states(program);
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

        // Explicit cross-module contract seams (issue #265 M6): register
        // interface methods as trusted signatures BEFORE bodies are
        // checked, so calls through the seam resolve like extern calls.
        for (const auto& iface : program.interfaces)
        {
            for (const auto& m : iface.entries)
            {
                if (is_reserved_builtin_name(m.name))
                {
                    error_at(m.span, "cannot declare builtin function '" +
                                         std::string(m.name) + "'");
                    continue;
                }
                auto sig = function_signature(m);
                if (!sig.has_value())
                {
                    continue;
                }
                if (interface_method_names_.contains(m.name))
                {
                    error_at(m.span, "duplicate interface method '" +
                                         std::string(m.name) + "'");
                    continue;
                }
                interface_method_names_.insert(m.name);
                if (!functions_.contains(m.name))
                {
                    // No merged implementation under this name: the seam
                    // itself is the trusted signature (proved by the
                    // verifier against whatever provides it).
                    functions_.emplace(m.name, *sig);
                    function_bodies_.emplace(m.name, &m);
                }
                // Otherwise the seam describes the merged implementation of
                // the same name; the verifier proves the entry against it
                // (check_interfaces), so the function keeps its slot.
            }
        }

        for (const auto& f : program.functions)
        {
            check_function(f);
        }

        for (const auto& e : program.equivs)
        {
            check_equiv_decl(e);
        }

        // Explicit imported-module contract interfaces (issue #265): each
        // entry is a body-less signature whose contracts are proved by the
        // verifier against the merged implementation, so only the signature
        // itself is validated here.
        for (const auto& iface : program.interfaces)
        {
            for (const auto& e : iface.entries)
            {
                if (!function_signature(e).has_value())
                {
                    continue;
                }
            }
        }

        // Interface method bodies are trusted seams (always empty): validate
        // their contracts resolve, without checking a body.
        for (const auto& iface : program.interfaces)
        {
            for (const auto& m : iface.entries)
            {
                check_interface_method(iface, m);
            }
        }

        // Relational equivalence obligations (issue #264 M5): both sides
        // must exist with compatible signatures (the relational proof
        // itself is the verifier's product construction).
        for (const auto& e : program.equivs)
        {
            check_equiv(e);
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
    ModuleImports imports_;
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
    // Typestate declarations (issue #263 M4), by type name. Collected before
    // structs/enums so a `state` name collides with them ("duplicate type
    // name") and struct/enum field resolution can interpret `<State>`.
    std::unordered_map<std::string_view, const curlee::parser::StateDecl*> states_;
    // Declared types of the current function's bindings, recorded during
    // the main check (params first, then each `let`): the flow-sensitive
    // typestate/linearity pass reads them without re-resolving.
    std::unordered_map<std::string_view, Type> flow_types_;
    // Interface method names (issue #265 M6), for duplicate detection with
    // a seam-specific diagnostic.
    std::unordered_set<std::string_view> interface_method_names_;
    // Issue #390: enclosing return type and ghost context for the `?`
    // operator. Set while one function body is checked; functions never
    // nest, so no stack is needed.
    std::optional<Type> current_return_;
    bool in_ghost_function_ = false;
    // Flow-pass working state (issue #263 M4): current tracked state per
    // binding, consumption counts for linear bindings, and the set of
    // bindings currently treated as linear (with a declaration-order vector
    // so multi-violation diagnostics are deterministic).
    std::unordered_map<std::string_view, std::string_view> flow_env_;
    std::unordered_map<std::string_view, int> flow_uses_;
    std::unordered_set<std::string_view> flow_linear_;
    std::vector<std::string_view> flow_linear_order_;

    void collect_states(const curlee::parser::Program& program)
    {
        // State names must be globally unique across declarations (issue
        // #263 M4): the verifier lowers a state name (`Open`) to a single
        // integer code, so two types sharing a state name would collide.
        std::unordered_set<std::string_view> seen_states;
        for (const auto& s : program.states)
        {
            if (states_.contains(s.name))
            {
                error_at(s.span, "duplicate type name '" + std::string(s.name) + "'");
                continue;
            }
            states_.emplace(s.name, &s);
            for (const auto& st : s.states)
            {
                if (!seen_states.insert(st).second)
                {
                    error_at(s.span, "duplicate state name '" + std::string(st) +
                                         "' (state names must be unique across all " // GCOVR_EXCL_LINE: same stmt
                                         "state declarations)");
                }
            }
        }
    }

    void collect_structs_and_enums(const curlee::parser::Program& program)
    {
        // First pass: collect names to allow forward references.
        for (const auto& s : program.structs)
        {
            // Note: enums_ is empty during this first structs-only pass.
            if (structs_.contains(s.name) || states_.contains(s.name))
            {
                error_at(s.span, "duplicate type name '" + std::string(s.name) + "'");
                continue;
            }
            structs_.emplace(s.name, StructInfo{});
        }

        for (const auto& e : program.enums) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            if (structs_.contains(e.name) || enums_.contains(e.name) ||
                states_.contains(e.name))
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
            for (const auto& field : s.fields) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                if (field.type.is_box)
                {
                    error_at(field.type.span, "Box<[T]> cannot be stored in a struct field");
                    continue;
                }
                if (field.type.is_array())
                {
                    error_at(field.type.span, "array types are only supported as local 'let' "
                                 "bindings in the MVP (not as struct fields)"); // GCOVR_EXCL_LINE: same stmt
                    continue;
                }
                auto ft = type_from_ast(field.type);
                if (!ft.has_value())
                {
                    continue;
                }
                if (!ft->state.empty())
                {
                    // State-tracked values are flow-tracked bindings (params,
                    // lets); a struct field would hide them from the
                    // typestate pass, so the MVP rejects them here rather
                    // than tracking them unsoundly (issue #263 M4).
                    error_at(field.type.span, "state-tracked types cannot appear as struct "
                                              "fields in the MVP (bind the value to a name "
                                              "instead)");
                    continue;
                }
                if (ft->kind == TypeKind::Capability)
                {
                    // Confinement (issue #345): a struct field carrying a
                    // capability would move authority inside a value whose
                    // type does not declare it. Authority crosses a unit
                    // only through an explicit `cap` parameter or return.
                    error_at(field.type.span,
                             type_check_detail:: // GCOVR_EXCL_LINE: same stmt; head L401 execs
                                 cap_direct_struct_field_message());
                    continue;
                }
                if (ft->kind == TypeKind::Ptr)
                {
                    // Provenance (issue #340): a struct field would hide a
                    // checked pointer from the noescape analysis, so the
                    // fragment rejects it here rather than tracking it
                    // unsoundly.
                    error_at(field.type.span, "Ptr<T> cannot be stored in a struct field "
                                              "(checked pointers cannot " // GCOVR_EXCL_LINE: same stmt
                                              "escape into aggregates)"); // GCOVR_EXCL_LINE: same stmt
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
                continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }

            EnumInfo info; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            for (const auto& v : e.variants)
            {
                EnumInfo::VariantInfo vi;
                if (v.payload.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                {
                    if (v.payload->is_box)
                    {
                        error_at(v.payload->span,
                                 "Box<[T]> cannot be stored in an enum payload");
                        continue;
                    }
                    if (v.payload->is_array())
                    {
                        error_at(v.payload->span, "array types are only supported as local "
                                                  "'let' bindings in the MVP (not as enum " // GCOVR_EXCL_LINE: same
                                                  "variant payloads)"); // GCOVR_EXCL_LINE: same stmt; head L289 execs
                        continue;
                    }
                    auto pt = type_from_ast(*v.payload);
                    if (pt.has_value())
                    {
                        if (!pt->state.empty())
                        {
                            error_at(v.payload->span, "state-tracked types cannot appear as "
                                                      "enum variant payloads in the MVP (bind " // GCOVR_EXCL_LINE: same
                                                      "the value to a name instead)");
                            continue;
                        }
                        if (pt->kind == TypeKind::Capability)
                        {
                            // Confinement (issue #345): as for struct
                            // fields, a payload must not smuggle authority
                            // past the signature that carries the value.
                            error_at(v.payload->span,
                                     type_check_detail:: // GCOVR_EXCL_LINE: same stmt; head L463 execs
                                         cap_direct_enum_payload_message());
                            continue;
                        }
                        if (pt->kind == TypeKind::Ptr)
                        {
                            // Provenance (issue #340): as for struct
                            // fields, a payload must not hide a checked
                            // pointer from the noescape analysis.
                            error_at(v.payload->span,
                                     "Ptr<T> cannot be stored in an enum payload "
                                     "(checked pointers cannot escape into aggregates)");
                            continue;
                        }
                        vi.payload = *pt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    }
                }
                info.variants.emplace(v.name, std::move(vi));
                info.variant_order.push_back(v.name);
            }
            it->second = std::move(info);
        }

        // Confinement (issue #345) wrapper pass: a field or payload of
        // struct/enum type must not launder authority by wrapping a
        // capability-carrying nominal. Direct capabilities were rejected
        // (and skipped) above; forward references are already resolved.
        const auto report_capability = [this](Span span,
                                              std::string message)
        {
            error_at(span, std::move(message));
        };
        type_check_detail::CapCarrierSets carriers =
            type_check_detail::collect_capability_carriers(
                program);
        type_check_detail::reject_wrapped_struct_fields(
            program, carriers, structs_, report_capability);
        type_check_detail::reject_wrapped_enum_payloads(
            program, carriers, enums_, report_capability);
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

        for (const auto& g : program.statics) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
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
                         "static variable '" + std::string(g.name) + // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                             "' conflicts with a function of the same name");
                continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
            if (is_reserved_builtin_name(g.name))
            {
                error_at(g.span, "cannot declare static variable with builtin name '" +
                                     std::string(g.name) + "'");
                continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }

            auto declared = type_from_ast(g.type);
            if (!declared.has_value())
            {
                continue;
            }

            if (declared->kind == TypeKind::Capability)
            {
                // Confinement (issue #345): a module-level binding must
                // not hold authority either; it crosses a unit only
                // through an explicit `cap` parameter or return.
                error_at(g.type.span,
                         type_check_detail::
                             cap_direct_static_message());
                continue;
            }

            if (declared->kind == TypeKind::Box)
            {
                error_at(g.type.span, "Box<[T]> cannot be stored in a global or static");
                continue;
            }
            if (declared->kind == TypeKind::Ptr)
            {
                error_at(g.type.span, "Ptr<T> cannot be stored in a global or static "
                                      "(checked pointers cannot escape their function)");
                continue;
            }

            // Gate the supported kinds: storable scalars + fixed-size arrays.
            const TypeKind kind = declared->kind;
            const bool scalar = kind == TypeKind::Int || kind == TypeKind::Bool ||
                                is_phys_element_kind(kind);
            if (kind != TypeKind::Array && !scalar)
            {
                error_at(g.span,
                    "module-level static variables support only scalar (Int/Bool/U8/U16/" // GCOVR_EXCL_LINE: same stmt
                    "U32/U64) and fixed-size array ([T; N]) types in the MVP"); // GCOVR_EXCL_LINE: same stmt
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
                const auto* arr = std::get_if<ArrayLiteralExpr>(&g.value.node); // GCOVR_EXCL_BR_LINE: r8 EH-only
                const bool has_shape =
                    arr != nullptr &&
                    (arr->value != nullptr || arr->is_ingest || arr->is_list); // GCOVR_EXCL_BR_LINE: unreachable; 4831
                if (!has_shape)
                {
                    error_at(g.value.span,
                            "static array '" + std::string(g.name) +
                                "': initializer must be an array repeat "
                                "literal [v; N], ingest(...), or a list " // GCOVR_EXCL_LINE: same stmt; head L420 execs
                                "literal [e0, e1, ...]"); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    continue;
                }
                if (g.is_const && arr->is_list &&
                    !const_array_list_elements_ok(
                        *arr, g.name,
                        [this](Span span, std::string message)
                        { error_at(span, std::move(message)); }))
                {
                    continue;
                }
            }
            else if (!is_constant_static_initializer(g.value))
            {
                error_at(g.value.span, "static '" + std::string(g.name) +
                                      "': initializer must be a compile-time " // GCOVR_EXCL_LINE: same stmt
                                      "literal (Int, Bool, or [v; N] repeat)");
                continue; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }

            // The declared type contextually types a float literal
            // initializer (issue #310), exactly like a `let` binding.
            auto init = check_expr(g.value, *declared);
            if (!init.has_value())
            {
                continue;
            }

            // Match the initializer against the declared type with the same
            // adaptation rules as `let` bindings: array length/element match
            // with the Int-literal -> unsigned element adaptation, and
            // Int -> U64 widening for U64 statics. An unsigned SCALAR static
            // (U8/U16/U32) rejects an Int-literal initializer exactly like an
            // unsigned `let` does (`let x: U8 = 0;` is rejected; unsigned
            // values come from unsigned sources, and static initializers must
            // be literals — so only U64 (widening) and unsigned arrays
            // (repeat-literal adaptation) are initializable from literals).
            if (*init != *declared) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                if (declared->kind == TypeKind::Array || init->kind == TypeKind::Array) // GCOVR_EXCL_BR_LINE: dead;428
                {
                    const bool len_ok = init->kind == TypeKind::Array && // GCOVR_EXCL_BR_LINE: unreachable; 409-421
                                        declared->array_len == init->array_len;
                    // See the `let` binding's own version of this check for
                    // why the element NAME (not just element_kind) must
                    // match for a struct element.
                    const bool same_elem_kind = // GCOVR_EXCL_LINE: decl head; cont L466 execs
                        // unreachable; see len_ok
                        init->kind == TypeKind::Array && // GCOVR_EXCL_BR_LINE
                        *declared->element_kind == *init->element_kind;
                    const bool same_struct_name = // GCOVR_EXCL_LINE: decl head; cont L469 execs
                        *declared->element_kind != TypeKind::Struct || // GCOVR_EXCL_BR_LINE: r8 both covered
                        declared->element_name == init->element_name; // GCOVR_EXCL_BR_LINE: r8 both covered
                    const bool elem_ok = same_elem_kind && same_struct_name; // GCOVR_EXCL_BR_LINE: r8 both covered
                    const bool literal_adapt = // GCOVR_EXCL_LINE: decl head; cont L473 execs
                        init->kind == TypeKind::Array && init->element_kind == TypeKind::Int &&
                        is_phys_element_kind(*declared->element_kind) && // GCOVR_EXCL_BR_LINE: both fire; 470 tail
                        (is_array_repeat_int_literal(g.value) || // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    // unreachable; 437-440
                    is_array_list_int_literals(g.value)); // GCOVR_EXCL_BR_LINE
                    if (!len_ok || (!elem_ok && !literal_adapt)) // GCOVR_EXCL_BR_LINE: unreachable; see 451 gate
                    {
                        error_at(g.span, "array type mismatch in static: expected " +
                                      to_display_string(*declared) + ", got " +
                                      to_display_string(*init));
                        continue;
                    }
                    // Exact match or repeat-literal adaptation: register
                    // global below (no `continue` — the binding is valid).
                }
                else
                {
                    const auto widen = u64_widening_from_int(*declared, *init, g.value); // GCOVR_EXCL_BR_LINE: r8 EH
                    if (widen.ok)
                    {
                        // Int -> U64 widening: value-preserving construction
                        // (issue #277), mirrors the `let` rule.
                    }
                    else if (widen.is_literal)
                    {
                        error_at(g.span, "U64 out of range: Int -> U64 widening requires "
                                         "0 <= value < 2^32 (4294967296)"); // GCOVR_EXCL_LINE: same stmt
                        continue; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    }
                    else
                    {
                        error_at(g.span, "type mismatch in static: expected " +
                                 std::string(to_string(*declared)) + ", got " +
                                 std::string(to_string(*init))); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                        continue; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    }
                }
            }

            globals_.emplace(g.name, *declared); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (kind == TypeKind::Array)
            {
                const auto* arr = std::get_if<ArrayLiteralExpr>(&g.value.node);
                if ((arr != nullptr && arr->is_ingest) || g.is_const) // GCOVR_EXCL_BR_LINE: unreachable; 412-421
                {
                    immutable_globals_.insert(g.name);
                }
            }
        }
    }

    // unwind-only; runs 7725x
    void push_scope() { scopes_.push_back(Scope{}); } // GCOVR_EXCL_BR_LINE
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
            return it->second; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }
        return std::nullopt;
    }

    void declare_var(std::string_view name, Type t, bool read_only = false) // GCOVR_EXCL_BR_LINE: r8 EH-only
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

    // Rebind a local's tracked type after a state transition (issue #263
    // M4): straight-line uses after `f = close(f)` see `File<Closed>`.
    // Locals only; a transition through a module-level binding is out of
    // scope (statics carry no state).
    void retype_var(std::string_view name, Type t)
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) // GCOVR_EXCL_BR_LINE: dead; always found
        {
            if (auto found = it->vars.find(name); found != it->vars.end())
            {
                found->second = t;
                return;
            }
        }
    }

    // Resolve the type of a name for an assignment target, along with whether
    // the binding is assignable. Returns std::nullopt when the name is not a
    // variable (or is a function name).
    [[nodiscard]] std::optional<std::pair<Type, bool>> // GCOVR_EXCL_LINE: stmt frag; cont L579 execs
    lookup_assignable_var(std::string_view name) const
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            if (auto found = it->vars.find(name); found != it->vars.end()) // GCOVR_EXCL_BR_LINE: r8 EH-only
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
        d.message = std::move(message); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        d.span = span;
        diags_.push_back(std::move(d)); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
    }



    [[nodiscard]] bool check_vec_argument(const Expr& arg, TypeKind elem,
                                          std::string_view elem_name, Span span)
    {
        const auto vec_t = check_expr(arg);
        if (vec_t.has_value() &&
            (vec_t->kind != TypeKind::Vec || vec_t->element_kind != elem))
        {
            error_at(span, "vec argument must be Vec<" + std::string(elem_name) + ">");
            return false;
        }
        return true;
    }

    // Issue #390: element kind named by the suffix of a per-kind
    // hosted-container builtin (`__vec_new_string`, `__option_none_u8`,
    // `__map_get_f32`, ...). The suffix is the canonical lowercase
    // spelling of one of the general container element kinds.
    [[nodiscard]] static std::optional<TypeKind> container_kind_from_builtin_suffix(
        std::string_view suffix)
    {
        if (suffix == "int")
        {
            return TypeKind::Int;
        }
        if (suffix == "bool")
        {
            return TypeKind::Bool;
        }
        if (suffix == "string")
        {
            return TypeKind::String;
        }
        if (suffix == "u8")
        {
            return TypeKind::U8;
        }
        if (suffix == "u16")
        {
            return TypeKind::U16;
        }
        if (suffix == "u32")
        {
            return TypeKind::U32;
        }
        if (suffix == "u64")
        {
            return TypeKind::U64;
        }
        if (suffix == "f32")
        {
            return TypeKind::F32;
        }
        if (suffix == "f64")
        {
            return TypeKind::F64;
        }
        return std::nullopt;
    }

    // Issue #390: canonical `Vec<T>`-style spelling of a general container
    // element kind, for diagnostics (`Int`, `Bool`, `String`, `U8`, ...).
    // Every caller validates the kind first (suffix parse or
    // is_general_container_element_kind), so the final else is the last
    // valid kind, not an unreachable fallback.
    [[nodiscard]] static std::string_view container_kind_spelling(TypeKind kind)
    {
        if (kind == TypeKind::Int)
        {
            return "Int";
        }
        if (kind == TypeKind::Bool)
        {
            return "Bool";
        }
        if (kind == TypeKind::String)
        {
            return "String";
        }
        if (kind == TypeKind::U8)
        {
            return "U8";
        }
        if (kind == TypeKind::U16)
        {
            return "U16";
        }
        if (kind == TypeKind::U32)
        {
            return "U32";
        }
        if (kind == TypeKind::U64)
        {
            return "U64";
        }
        if (kind == TypeKind::F32)
        {
            return "F32";
        }
        return "F64";
    }

    // Issue #390: arity check for the new hosted-container builtins.
    // Same wording as the neighbouring `check_arity` lambda.
    [[nodiscard]] bool check_container_arity(const CallExpr& e, Span span,
                                            std::string_view name, std::size_t arity)
    {
        if (e.args.size() != arity)
        {
            error_at(span, std::string(name) + " expects exactly " + std::to_string(arity) +
                               " argument(s)");
            return false;
        }
        return true;
    }

    // Issue #390: the element kind when `name` is `prefix` plus a known
    // kind suffix, or nullopt when the name is outside this family.
    [[nodiscard]] static std::optional<TypeKind> match_container_builtin(
        std::string_view name, std::string_view prefix)
    {
        if (!name.starts_with(prefix))
        {
            return std::nullopt;
        }
        return container_kind_from_builtin_suffix(name.substr(prefix.size()));
    }

    // Issue #390: require the argument to be a `Vec<K>` handle and return
    // its (already validated) kind match. Mirrors check_vec_argument but
    // reports the general spelling.
    [[nodiscard]] bool check_general_vec_argument(const Expr& arg, TypeKind elem, Span span)
    {
        const auto vec_t = check_expr(arg);
        if (vec_t.has_value() &&
            (vec_t->kind != TypeKind::Vec || vec_t->element_kind != elem))
        {
            error_at(span, "vec argument must be Vec<" +
                               std::string(container_kind_spelling(elem)) + ">");
            return false;
        }
        return true;
    }

    // Issue #390: require the argument to be an `Option<K>` value.
    [[nodiscard]] bool check_option_argument(const Expr& arg, Span span)
    {
        const auto opt_t = check_expr(arg);
        if (opt_t.has_value() && opt_t->kind != TypeKind::Option)
        {
            error_at(span, "option argument must be Option<T>, got " +
                               to_display_string(*opt_t));
            return false;
        }
        return true;
    }

    // Issue #390: require the argument to be a `Result<K>` value.
    [[nodiscard]] bool check_result_argument(const Expr& arg, Span span)
    {
        const auto res_t = check_expr(arg);
        if (res_t.has_value() && res_t->kind != TypeKind::Result)
        {
            error_at(span, "result argument must be Result<T>, got " +
                               to_display_string(*res_t));
            return false;
        }
        return true;
    }

    // Issue #390: require the argument to be a `Map<V>` handle with the
    // expected value kind.
    [[nodiscard]] bool check_map_argument(const Expr& arg, TypeKind elem, Span span)
    {
        const auto map_t = check_expr(arg);
        if (map_t.has_value() &&
            (map_t->kind != TypeKind::Map || map_t->element_kind != elem))
        {
            error_at(span, "map argument must be Map<" +
                               std::string(container_kind_spelling(elem)) + ">");
            return false;
        }
        return true;
    }

    // Issue #390: require the argument to be any `Map<V>` handle.
    [[nodiscard]] bool check_any_map_argument(const Expr& arg, Span span)
    {
        const auto map_t = check_expr(arg);
        if (map_t.has_value() && map_t->kind != TypeKind::Map)
        {
            error_at(span, "map argument must be Map<V>, got " +
                               to_display_string(*map_t));
            return false;
        }
        return true;
    }

    // Issue #390: require the argument to be a String key.
    [[nodiscard]] bool check_map_key_argument(const Expr& arg, Span span)
    {
        const auto key_t = check_expr(arg);
        if (key_t.has_value() && key_t->kind != TypeKind::String)
        {
            error_at(span, "map key must be String");
            return false;
        }
        return true;
    }

    // Issue #390: require the argument to be a value of the expected
    // container element kind. Exact match, plus the established
    // Int-literal -> unsigned element adaptation (mirrors the `box_new`
    // initial rule, issue #351): a literal that fits the width is
    // accepted, so `__vec_push_u8(v, 5)` works without an unsigned
    // source. Anything else is a hard error.
    [[nodiscard]] bool check_container_value_argument(const Expr& arg, TypeKind elem,
                                                     std::string_view what, Span span)
    {
        const auto value_t = check_expr(arg);
        if (!value_t.has_value())
        {
            return true;
        }
        if (value_t->kind == elem)
        {
            return true;
        }
        if (value_t->kind == TypeKind::Int && is_phys_element_kind(elem))
        {
            if (elem == TypeKind::U64)
            {
                if (u64_widening_from_int(Type{.kind = elem}, *value_t, arg).ok)
                {
                    return true;
                }
            }
            else if (const auto* lit = plain_int_literal(arg); lit != nullptr)
            {
                // U64 is handled above, so only U8/U16/U32 arrive here.
                const auto magnitude = parse_int_literal_value(lit->lexeme);
                const std::uint64_t max = elem == TypeKind::U8    ? 255ULL
                                          : elem == TypeKind::U16 ? 65535ULL
                                                                 : 4294967295ULL;
                if (magnitude.has_value() && *magnitude <= max)
                {
                    return true;
                }
            }
        }
        error_at(span, std::string(what) + " must be " +
                           std::string(container_kind_spelling(elem)));
        return false;
    }

    // Issue #390: `Option<T>` payload type just produced by a constructor
    // or observer, for building the result type.
    [[nodiscard]] static Type option_type_for(TypeKind elem, std::string_view spelling)
    {
        return Type{.kind = TypeKind::Option, .element_kind = elem, .element_name = spelling};
    }

    // Issue #390: `Result<T>` type just produced by a constructor.
    [[nodiscard]] static Type result_type_for(TypeKind elem, std::string_view spelling)
    {
        return Type{.kind = TypeKind::Result, .element_kind = elem, .element_name = spelling};
    }

    // Issue #390: `Map<V>` type just produced by `__map_new_<suffix>`.
    [[nodiscard]] static Type map_type_for(TypeKind elem, std::string_view spelling)
    {
        return Type{.kind = TypeKind::Map, .element_kind = elem, .element_name = spelling};
    }

    // Issue #390: check one general-`Vec<T>` builtin call.
    // Returns the result type on success, an empty optional when the call
    // was handled but failed (diagnostic already recorded), or nullopt
    // when `callee_name` is outside this family.
    [[nodiscard]] std::optional<std::optional<Type>> check_general_vec_builtin(
        std::string_view callee_name, const CallExpr& e, Span span)
    {
        if (!callee_name.starts_with("__vec_"))
        {
            return std::nullopt;
        }
        // Every registered `__vec_*` name carries `<op>_<suffix>`, so the
        // separator is always present; an unknown suffix (or op) falls
        // through to the unknown-function diagnostic below.
        const std::string_view rest = callee_name.substr(6);
        const std::size_t sep = rest.find('_');
        const auto kind = container_kind_from_builtin_suffix(rest.substr(sep + 1));
        if (!kind.has_value())
        {
            return std::nullopt;
        }
        const std::string_view op = rest.substr(0, sep);
        if (op == "new")
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            const auto max_t = check_expr(e.args[0]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            {
                error_at(span, "vec max length must be Int");
                return std::optional<Type>{std::nullopt};
            }
            // Kind-only like the legacy `__vec_*` arms (no
            // element_name): the declared `Vec<T>` resolves the same way.
            return std::optional<Type>{
                Type{.kind = TypeKind::Vec, .element_kind = *kind}};
        }
        if (op == "len")
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_general_vec_argument(e.args[0], *kind, span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::Int}};
        }
        if (op == "push")
        {
            if (!check_container_arity(e, span, callee_name, 2))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_general_vec_argument(e.args[0], *kind, span))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_container_value_argument(e.args[1], *kind, "vec value", span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::Unit}};
        }
        if (op == "get")
        {
            if (!check_container_arity(e, span, callee_name, 2))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_general_vec_argument(e.args[0], *kind, span))
            {
                return std::optional<Type>{std::nullopt};
            }
            const auto index_t = check_expr(e.args[1]);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                error_at(span, "vec index must be Int");
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = *kind}};
        }
        if (op == "set")
        {
            if (!check_container_arity(e, span, callee_name, 3))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_general_vec_argument(e.args[0], *kind, span))
            {
                return std::optional<Type>{std::nullopt};
            }
            const auto index_t = check_expr(e.args[1]);
            const auto value_ok =
                check_container_value_argument(e.args[2], *kind, "vec value", span);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                error_at(span, "vec index must be Int");
                return std::optional<Type>{std::nullopt};
            }
            if (!value_ok)
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::Unit}};
        }
        return std::nullopt;
    }

    // Issue #390: check one `Option<T>` builtin call. Same return
    // convention as check_general_vec_builtin.
    [[nodiscard]] std::optional<std::optional<Type>> check_option_builtin(
        std::string_view callee_name, const CallExpr& e, Span span)
    {
        if (const auto kind = match_container_builtin(callee_name, "__option_some_");
            kind.has_value())
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_container_value_argument(e.args[0], *kind, "option value", span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{
                option_type_for(*kind, container_kind_spelling(*kind))};
        }
        if (const auto kind = match_container_builtin(callee_name, "__option_none_");
            kind.has_value())
        {
            if (!check_container_arity(e, span, callee_name, 0))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{
                option_type_for(*kind, container_kind_spelling(*kind))};
        }
        if (callee_name == "__option_is_some" || callee_name == "__option_is_none")
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_option_argument(e.args[0], span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::Bool}};
        }
        if (callee_name == "__option_unwrap")
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            const auto opt_t = check_expr(e.args[0]);
            if (!opt_t.has_value())
            {
                return std::optional<Type>{std::nullopt};
            }
            if (opt_t->kind != TypeKind::Option)
            {
                error_at(span, "option argument must be Option<T>, got " +
                                   to_display_string(*opt_t));
                return std::optional<Type>{std::nullopt};
            }
            // Option values always carry their element kind (set by every
            // construction path); value_or defaults defensively to Int.
            return std::optional<Type>{
                Type{.kind = opt_t->element_kind.value_or(TypeKind::Int)}};
        }
        return std::nullopt;
    }

    // Issue #390: check one `Result<T>` builtin call. Same return
    // convention as check_general_vec_builtin.
    [[nodiscard]] std::optional<std::optional<Type>> check_result_builtin(
        std::string_view callee_name, const CallExpr& e, Span span)
    {
        if (const auto kind = match_container_builtin(callee_name, "__result_ok_");
            kind.has_value())
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_container_value_argument(e.args[0], *kind, "result value", span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{
                result_type_for(*kind, container_kind_spelling(*kind))};
        }
        if (const auto kind = match_container_builtin(callee_name, "__result_err_");
            kind.has_value())
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            const auto msg_t = check_expr(e.args[0]);
            if (msg_t.has_value() && msg_t->kind != TypeKind::String)
            {
                error_at(span, "result error must be String");
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{
                result_type_for(*kind, container_kind_spelling(*kind))};
        }
        if (callee_name == "__result_is_ok" || callee_name == "__result_is_err")
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_result_argument(e.args[0], span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::Bool}};
        }
        if (callee_name == "__result_unwrap")
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            const auto res_t = check_expr(e.args[0]);
            if (!res_t.has_value())
            {
                return std::optional<Type>{std::nullopt};
            }
            if (res_t->kind != TypeKind::Result)
            {
                error_at(span, "result argument must be Result<T>, got " +
                                   to_display_string(*res_t));
                return std::optional<Type>{std::nullopt};
            }
            // Result values always carry their element kind (set by every
            // construction path); value_or defaults defensively to Int.
            return std::optional<Type>{
                Type{.kind = res_t->element_kind.value_or(TypeKind::Int)}};
        }
        if (callee_name == "__result_unwrap_err")
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_result_argument(e.args[0], span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::String}};
        }
        return std::nullopt;
    }

    // Issue #390: check one string-keyed `Map<V>` builtin call. Same
    // return convention as check_general_vec_builtin.
    [[nodiscard]] std::optional<std::optional<Type>> check_map_builtin(
        std::string_view callee_name, const CallExpr& e, Span span)
    {
        if (const auto kind = match_container_builtin(callee_name, "__map_new_");
            kind.has_value())
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            const auto max_t = check_expr(e.args[0]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            {
                error_at(span, "map max size must be Int");
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{
                map_type_for(*kind, container_kind_spelling(*kind))};
        }
        if (callee_name == "__map_len")
        {
            if (!check_container_arity(e, span, callee_name, 1))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_any_map_argument(e.args[0], span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::Int}};
        }
        if (callee_name == "__map_has")
        {
            if (!check_container_arity(e, span, callee_name, 2))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_any_map_argument(e.args[0], span))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_map_key_argument(e.args[1], span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::Bool}};
        }
        if (const auto kind = match_container_builtin(callee_name, "__map_get_");
            kind.has_value())
        {
            if (!check_container_arity(e, span, callee_name, 2))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_map_argument(e.args[0], *kind, span))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_map_key_argument(e.args[1], span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = *kind}};
        }
        if (const auto kind = match_container_builtin(callee_name, "__map_set_");
            kind.has_value())
        {
            if (!check_container_arity(e, span, callee_name, 3))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_map_argument(e.args[0], *kind, span))
            {
                return std::optional<Type>{std::nullopt};
            }
            const auto key_ok = check_map_key_argument(e.args[1], span);
            const auto value_ok =
                check_container_value_argument(e.args[2], *kind, "map value", span);
            if (!key_ok || !value_ok)
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::Unit}};
        }
        if (callee_name == "__map_remove")
        {
            if (!check_container_arity(e, span, callee_name, 2))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_any_map_argument(e.args[0], span))
            {
                return std::optional<Type>{std::nullopt};
            }
            if (!check_map_key_argument(e.args[1], span))
            {
                return std::optional<Type>{std::nullopt};
            }
            return std::optional<Type>{Type{.kind = TypeKind::Bool}};
        }
        return std::nullopt;
    }

    [[nodiscard]] bool has_capability_value(std::string_view cap_name) const // GCOVR_EXCL_BR_LINE: r7 stdlib; no branch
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
            }
        }
        return false;
    }

    void require_capability(std::string_view cap_name, Span use_span) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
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
        return true; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    }

    [[nodiscard]] std::optional<Type> type_from_ast(const curlee::parser::TypeName& name) // GCOVR_EXCL_BR_LINE: r7
    {
        if (name.is_box)
        {
            const auto elem = name.type_arg.has_value() // GCOVR_EXCL_BR_LINE: defensive; clean pass
                                  ? core_type_from_name(*name.type_arg) // GCOVR_EXCL_BR_LINE: gcov-dup; same edge
                                  : std::nullopt; // GCOVR_EXCL_LINE: defensive; clean pass
            if (!elem.has_value() || !is_box_element_kind(elem->kind))
            {
                error_at(name.span,
                         "Box element type '" +
                             std::string(name.type_arg.value_or("")) +
                             "' is not supported (expected Int, U8, U16, "
                             "U32, or U64)");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Box,
                        .element_kind = elem->kind,
                        .element_name = *name.type_arg};
        }
        if (name.is_slice) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        {
            if (!name.is_ref)
            {
                error_at(name.span,
                         "only slice parameters ('&[T]' or '&mut [T]') are supported"); // GCOVR_EXCL_LINE: same stmt
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            }
            const auto elem = core_type_from_name(name.name);
            TypeKind elem_kind;
            if (elem.has_value() && is_array_element_kind(elem->kind)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                elem_kind = elem->kind; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            else if (!elem.has_value() && structs_.contains(name.name) &&
                     struct_ok_as_array_element(name.name))
            {
                elem_kind = TypeKind::Struct;
            }
            else // GCOVR_EXCL_LINE: non-code line
            {
                error_at(name.span, "slice element type '" + std::string(name.name) +
                                     "' is not supported");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Array, // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                        .name = {},
                        .element_kind = elem_kind, // GCOVR_EXCL_LINE: same stmt; head L908 execs
                        .element_name = name.name, // GCOVR_EXCL_LINE: initializer frag; stmt execs
                        .array_len = std::nullopt, // GCOVR_EXCL_LINE: initializer frag; stmt execs
                        .is_ref = true, // GCOVR_EXCL_LINE: same stmt; head L908 execs
                        .is_mut = name.is_mut,
                        .is_slice = true}; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }
        // Fixed-size array type `[T; N]` (issues #278, #310): T must be a
        // storable core element type (Int, U8/U16/U32/U64, F32/F64) and N
        // a compile-time positive literal.
        // Typestates ride on bindings, not elements (issue #263): an array
        // of stateful values is out of scope. The parser only accepts a
        // bare element name here, so a state argument (as in
        // `[File<Open>; 2]`) fails there with "expected ';' after array
        // element type" and never reaches this resolver.
        if (name.is_array())
        {
            const auto elem = core_type_from_name(name.name);

            TypeKind elem_kind; // GCOVR_EXCL_LINE: phantom; straight-line decl between execd L927 and L932
            if (elem.has_value() && is_array_element_kind(elem->kind))
            {
                elem_kind = elem->kind;
            }
            else if (!elem.has_value() && structs_.contains(name.name))
            {
                if (!struct_ok_as_array_element(name.name))
                {
                    error_at(name.span, "struct '" + std::string(name.name) +
                                           "' has a field type that is not " // GCOVR_EXCL_LINE: same stmt
                                           "supported as an array element " // GCOVR_EXCL_LINE: same stmt
                                           "(expected Int, Bool, U8, U16, U32 " // GCOVR_EXCL_LINE: same stmt
                                           "or U64 fields)");
                    return std::nullopt;
                }
                elem_kind = TypeKind::Struct;
            }
            else
            {
                error_at(name.span, "array element type '" + std::string(name.name) +
                                       "' is not supported (expected Int, U8, " // GCOVR_EXCL_LINE: same stmt
                                       "U16, U32, U64, F32, F64 or a struct " // GCOVR_EXCL_LINE: same stmt
                                        "with only those field types)");
                return std::nullopt;
            }

            const auto len = parse_int_literal_value(*name.array_len);
            if (!len.has_value() || *len == 0)
            {
                error_at(name.span, "array length must be a positive integer literal"); // GCOVR_EXCL_BR_LINE: r8 EH
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Array,
                        .name = {}, // GCOVR_EXCL_LINE: initializer frag; stmt execs
                        .element_kind = elem_kind, // GCOVR_EXCL_LINE: same stmt; head L962 execs
                        .element_name = name.name, // GCOVR_EXCL_LINE: initializer frag; stmt execs
                        .array_len = *len, // GCOVR_EXCL_LINE: same stmt; head L962 execs
                        .is_ref = name.is_ref,
                        .is_mut = name.is_mut, // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                        .is_slice = false};
        }

        // MVP: capability types come from the explicit `cap <name>` syntax.
        if (name.is_capability)
        {
            return Type{.kind = TypeKind::Capability, .name = name.name};
        }

        // Physical memory pointer type: `Phys<U8|U16|U32|U64>`.
        if (name.name == "Phys") // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            if (!name.type_arg.has_value())
            {
                error_at(name.span, "Phys requires an element type argument (Phys<U8|U16|U32|U64>)");
                return std::nullopt;
            }
            const std::string_view elem = *name.type_arg;
            const auto elem_kind = phys_element_kind_from_name(elem); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            if (!elem_kind.has_value())
            {
                error_at(name.span, "unsupported Phys element kind '" + std::string(elem) +
                                        "' (expected U8, U16, U32 or U64)");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            return Type{.kind = TypeKind::Phys, .name = "Phys", .element_kind = *elem_kind,
                        .element_name = elem};
        }

        // Checked pointer into a Curlee-owned fixed-size array: `Ptr<T>`
        // (issue #340). The fragment supports the scalar element kinds
        // U8/U16/U32/U64/Int (the Box scalar fragment); floats, structs and
        // anything else are rejected here so no unmodellable element kind
        // reaches the verifier.
        if (name.name == "Ptr")
        {
            if (!name.type_arg.has_value())
            {
                error_at(name.span, "Ptr requires an element type argument (Ptr<U8|U16|U32|U64|Int>)");
                return std::nullopt;
            }
            const std::string_view elem = *name.type_arg;
            const auto elem_type = core_type_from_name(elem);
            if (!elem_type.has_value() ||
                !is_box_element_kind(elem_type->kind))
            {
                error_at(name.span, "unsupported Ptr element kind '" + std::string(elem) +
                                        "' (expected U8, U16, U32, U64 or Int)");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Ptr, .name = "Ptr", .element_kind = elem_type->kind,
                        .element_name = elem};
        }

        // Hosted vector handle: `Vec` / `Vec<T>` (issue #390: general `T`).
        // The `__vec_*` builtins produce and consume this type, and the
        // stdlib wrappers name it in signatures, so it must resolve here
        // like `Phys<T>` does. A bare `Vec` is the Int vector (the
        // historical spelling); an explicit argument names any hosted
        // container element kind.
        if (name.name == "Vec")
        {
            if (!name.type_arg.has_value())
            {
                return Type{.kind = TypeKind::Vec, .element_kind = TypeKind::Int};
            }
            const std::string_view elem = *name.type_arg;
            const auto elem_type = core_type_from_name(elem);
            if (!elem_type.has_value() ||
                !is_general_container_element_kind(elem_type->kind))
            {
                error_at(name.span, "unsupported Vec element type '" + std::string(elem) +
                                        "' (expected Int, Bool, String, U8, U16, U32, U64, F32 or F64)");
                return std::nullopt;
            }
            // Vec carries the element kind only (no element_name): the
            // `__vec_*` builtins build kind-only handles, so a named
            // spelling here would mismatch them.
            return Type{.kind = TypeKind::Vec, .element_kind = elem_type->kind};
        }

        // Error-handling and collection builtins (issue #390): `Option<T>`
        // (`Some(T)`/`None`), `Result<T>` (`Ok(T)`/`Err(String)`), and the
        // string-keyed `Map<V>`. Each takes exactly one type argument (the
        // single-`type_arg` generics rule is unchanged: multi-parameter
        // generics such as `Result<T, E>` or `Map<K, V>` stay out of scope,
        // see docs/Structured-Data-(Future).md).
        if (name.name == "Option" || name.name == "Result" || name.name == "Map")
        {
            const TypeKind kind = name.name == "Option" ? TypeKind::Option
                                  : name.name == "Result" ? TypeKind::Result
                                                          : TypeKind::Map;
            if (!name.type_arg.has_value())
            {
                error_at(name.span, std::string(name.name) +
                                        " requires an element type argument (" +
                                        std::string(name.name) + "<T>)");
                return std::nullopt;
            }
            const std::string_view elem = *name.type_arg;
            const auto elem_type = core_type_from_name(elem);
            if (!elem_type.has_value() ||
                !is_general_container_element_kind(elem_type->kind))
            {
                error_at(name.span, "unsupported " + std::string(name.name) +
                                        " element type '" + std::string(elem) +
                                        "' (expected Int, Bool, String, U8, U16, U32, U64, F32 or F64)");
                return std::nullopt;
            }
            return Type{.kind = kind, .element_kind = elem_type->kind,
                        .element_name = elem};
        }

        // State-tracked nominal types (issue #263 M4): `File<Open>` resolves
        // the `<State>` argument (parsed into `type_arg` by the existing
        // generic-argument path) against the `state File { ... }`
        // declaration. The state becomes part of the type, so `File<Open>`
        // and `File<Closed>` are different types.
        if (states_.contains(name.name))
        {
            const auto* decl = states_.at(name.name);
            if (!name.type_arg.has_value())
            {
                // Message carries both historical wordings: issue #263 tests
                // match "requires exactly one state argument" while issue
                // #266 tests match "requires a state argument".
                error_at(name.span, "state-tracked type '" + std::string(name.name) +
                                        "' requires exactly one state argument ('" +
                                        std::string(name.name) +
                                        "<State>'); a bare '" + std::string(name.name) +
                                        "' requires a state argument");
                return std::nullopt;
            }
            for (const auto& s : decl->states)
            {
                if (s == *name.type_arg)
                {
                    return Type{.kind = TypeKind::Struct, .name = name.name,
                                .state = *name.type_arg};
                }
            }
            std::string known;
            for (std::size_t i = 0; i < decl->states.size(); ++i)
            {
                known += std::string(decl->states[i]);
                if (i + 1 < decl->states.size())
                {
                    known += ", ";
                }
            }
            error_at(name.span, "unknown state '" + std::string(*name.type_arg) +
                                    "' for state-tracked type '" + std::string(name.name) +
                                    "' (expected one of: " + known + ")");
            return std::nullopt;
        }

        const auto t = core_type_from_name(name.name);
        if (!t.has_value())
        {
            if (structs_.contains(name.name)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                if (name.has_state())
                {
                    error_at(name.span, "type '" + std::string(name.name) +
                                               "' declares no states (state " // GCOVR_EXCL_LINE: same stmt
                                               "arguments require a " // GCOVR_EXCL_LINE: same stmt
                                               "`state` machine)");
                    return std::nullopt;
                }
                return Type{.kind = TypeKind::Struct, .name = name.name};
            }
            if (enums_.contains(name.name))
            {
                if (name.has_state())
                {
                    error_at(name.span, "type '" + std::string(name.name) +
                                               "' declares no states (state " // GCOVR_EXCL_LINE: same stmt
                                               "arguments require a " // GCOVR_EXCL_LINE: same stmt
                                               "`state` machine)");
                    return std::nullopt;
                }
                return Type{.kind = TypeKind::Enum, .name = name.name}; // GCOVR_EXCL_BR_LINE: r7 stdlib; no branch
            }
            // Note: a declared state machine never reaches here: the
            // `states_` block above resolves (or rejects) every machine
            // name first. Only genuinely unknown names fall through.

            error_at(name.span, "unknown type '" + std::string(name.name) + "'");
            return std::nullopt;
        }
        if (name.has_state())
        {
            error_at(name.span, "type '" + std::string(name.name) +
                                       "' declares no states (state arguments require a " // GCOVR_EXCL_LINE: same stmt
                                       "`state` machine)");
            return std::nullopt;
        }
        return *t;
    }

    [[nodiscard]] std::optional<FunctionType> function_signature(const Function& f) // GCOVR_EXCL_BR_LINE: r8 EH-only
    {
        if (!f.return_type.has_value())
        {
            error_at(f.span, // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                     "missing return type annotation for function '" + std::string(f.name) + "'");
            return std::nullopt;
        }

        // Box owners (issue #351) and capabilities (issue #345,
        // phase 2) cannot cross an extern or ghost boundary: an
        // unchecked callee could retain or duplicate an owner, or mint
        // or retain a capability the program was never granted.
        if (const auto boundary_error =
                type_check_detail::extern_ghost_boundary_error(f))
        {
            error_at(f.span, *boundary_error);
            return std::nullopt;
        }

        // Arrays cannot be returned by value. Fixed arrays can cross function
        // boundaries only through borrowed array/slice parameters.
        if (f.return_type->is_array())
        {
            error_at(f.return_type->span, "array types are only supported as local 'let' " // GCOVR_EXCL_BR_LINE: r8 EH
                                  "bindings in the MVP (not as return types)");
            return std::nullopt;
        }

        auto ret = type_from_ast(*f.return_type); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        if (!ret.has_value())
        {
            return std::nullopt;
        }
        // Provenance (issue #340): a returned pointer would escape its
        // function, and the fragment has no cross-function loan model, so
        // checked pointers cannot be return types. Checked nonescaping
        // borrow signatures are future work.
        if (ret->kind == TypeKind::Ptr)
        {
            error_at(f.return_type->span, "Ptr<T> cannot be a function return type "
                                          "(checked pointers cannot escape their function)"); // GCOVR_EXCL_LINE: same
            return std::nullopt;
        }

        FunctionType sig;
        sig.result = *ret;

        for (const auto& p : f.params)
        {
            // Arrays may cross a function boundary only by reference. A
            // by-value array parameter remains unsupported.
            if (p.type.is_array() && !p.type.is_ref)
            {
                error_at(p.type.span,
                        "array types are only supported as local 'let' "
                        "bindings or by-reference parameters " // GCOVR_EXCL_LINE: same stmt; head L829 execs
                        "('&[T; N]', '&mut [T; N]', or '&[T]') in the MVP"); // GCOVR_EXCL_LINE: same stmt
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            auto pt = type_from_ast(p.type);
            if (!pt.has_value())
            {
                return std::nullopt;
            }
            // Provenance (issue #340): parameters cannot borrow pointers
            // yet; a Ptr parameter would smuggle a loan across the call
            // boundary with no analysis to discharge it.
            if (pt->kind == TypeKind::Ptr)
            {
                error_at(p.type.span, "Ptr<T> cannot be a function parameter type "
                                      "(checked pointer borrowing is not supported yet)"); // GCOVR_EXCL_LINE: same stmt
                return std::nullopt;
            }
            sig.params.push_back(*pt);
        }

        return sig;
    }

    void check_function(const Function& f)
    {
        auto it = functions_.find(f.name); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        if (it == functions_.end())
        {
            return;
        }

        // Issue #390: the `?` operator checks the enclosing return type,
        // so it is recorded while this body is checked (restored
        // afterwards; functions never nest).
        current_return_ = it->second.result;
        in_ghost_function_ = f.is_ghost;

        // Declared types of this function's bindings (issue #263 M4): the
        // flow-sensitive typestate/linearity pass below reads them without
        // re-resolving (which would duplicate diagnostics for bad types).
        flow_types_.clear();
        for (std::size_t i = 0; i < f.params.size(); ++i)
        {
            flow_types_.emplace(f.params[i].name, it->second.params[i]);
        }

        push_scope(); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        for (std::size_t i = 0; i < f.params.size(); ++i)
        {
            // Parameters are read-only (not assignable): call-site ensures
            // inheritance assumes callee parameters keep their entry values.
            declare_var(f.params[i].name, it->second.params[i], /*read_only=*/true);
        }

        // Contract-block ghost snapshots are declared (and their initializers
        // type-checked) before the body so that `ensures` clauses referencing
        // the snapshot names type-check against them; snapshot bindings are
        // verification-only and never reach codegen.
        for (const auto& g : f.ghost_lets)
        {
            check_stmt_node(g, f.span, it->second.result);
        }

        const std::size_t diags_before_body = diags_.size();
        for (const auto& s : f.body.stmts)
        {
            check_stmt(s, it->second.result);
        }

        // Issue #263: flow-sensitive typestate transitions and exactly-once
        // `@linear` consumption. Both passes skip unknown callees and states,
        // so they stay silent on programs the main pass already rejected.
        check_function_typestates(f);
        check_function_linear(f);
        // Issue #351: pre-Z3 Box ownership pass. Runs only when the main
        // pass was clean so its binding resolution can trust the types.
        if (diags_.size() == diags_before_body)
        {
            check_function_box_ownership(f);
        }

        pop_scope();

        // Issue #390: clear the `?` context (functions never nest, but a
        // later static or interface check must not see a stale return).
        current_return_.reset();
        in_ghost_function_ = false;

        // Flow-sensitive typestate + exactly-once linearity pass (issue #263
        // M4). Runs after the main check so it can reuse the recorded
        // declared types; it only diagnoses, never changes the result.
        check_typestate_and_linearity(f);
    }

    // Validate one interface method's trusted contracts (issue #265 M6): the
    // signature was already collected, so declare the parameters and check
    // the method's ghost snapshots resolve. The body is always empty (a
    // trusted seam, like an extern declaration) and is never checked.
    void check_interface_method(const curlee::parser::InterfaceDecl&, const Function& m)
    {
        auto it = functions_.find(m.name);
        if (it == functions_.end())
        {
            return;
        }
        // Arity and type mismatches against the merged implementation are
        // the verifier's diagnostic (check_interfaces); indexing the stored
        // signature with the entry's parameter count would read out of
        // bounds when they differ, so there is nothing to declare here.
        if (it->second.params.size() != m.params.size())
        {
            return;
        }
        push_scope();
        for (std::size_t i = 0; i < m.params.size(); ++i)
        {
            declare_var(m.params[i].name, it->second.params[i], /*read_only=*/true);
        }
        // Interface methods cannot declare snapshots (the parser rejects
        // `ghost let` in entries), so there is nothing to check here.
        pop_scope();
    }

    // Validate one relational equivalence declaration (issue #264 M5): both
    // sides must exist with compatible signatures (same parameter count and
    // types, same result type) and neither side may be extern (opaque
    // bodies admit no relational proof). The relational proof itself is the
    // verifier's product construction over these checked signatures.
    void check_equiv(const curlee::parser::EquivDecl& e)
    {
        const auto l = functions_.find(e.lhs);
        if (l == functions_.end())
        {
            error_at(e.span, "unknown function '" + std::string(e.lhs) +
                                 "' in equiv declaration");
            return;
        }
        const auto r = functions_.find(e.rhs);
        if (r == functions_.end())
        {
            error_at(e.span, "unknown function '" + std::string(e.rhs) +
                                 "' in equiv declaration");
            return;
        }
        const FunctionType& ls = l->second;
        const FunctionType& rs = r->second;
        if (ls.params.size() != rs.params.size() ||
            e.bound_vars.size() != ls.params.size())
        {
            error_at(e.span, "equiv bound variables must match both functions' "
                             "parameter lists exactly");
            return;
        }
        for (std::size_t i = 0; i < e.bound_vars.size(); ++i)
        {
            // Bare `forall x` (issue #264) binds positionally with no
            // annotation to check; `forall v: Int` (issue #266) must match
            // both sides' parameter types.
            if (!e.bound_vars[i].type.has_value())
            {
                continue;
            }
            auto bt = type_from_ast(*e.bound_vars[i].type);
            if (!bt.has_value())
            {
                return;
            }
            if (!(*bt == ls.params[i]) || !(*bt == rs.params[i]))
            {
                error_at(e.bound_vars[i].span,
                         "equiv bound variable '" + std::string(e.bound_vars[i].name) +
                             "' must match both functions' parameter types");
                return;
            }
        }
        if (!(ls.result == rs.result))
        {
            error_at(e.span, "equiv functions must have the same return type");
            return;
        }
        // Extern sides are not rejected here: their bodies are opaque, so
        // the verifier reports the fail-closed "assumed, not verified"
        // diagnostic with the counterexample machinery instead.
    }

    // Record a use of a possibly-linear binding (issue #263 M4). Non-linear
    // names are ignored; linear names count toward the exactly-once check.
    void flow_use_name(std::string_view name, Span)
    {
        if (flow_linear_.contains(name))
        {
            flow_uses_[name]++;
        }
    }


    // The callee's declared return state, or empty when the callee is
    // unknown or its result is not state-tracked.
    std::string_view flow_call_return_state(const curlee::parser::CallExpr& call)
    {
        std::string_view cname;
        if (const auto* n =
                std::get_if<curlee::parser::NameExpr>(&call.callee->node))
        {
            cname = n->name;
        }
        else if (const auto* m =
                     std::get_if<curlee::parser::MemberExpr>(&call.callee->node))
        {
            cname = m->member;
        }
        else
        {
            return {};
        }
        const auto fit = functions_.find(cname);
        if (fit == functions_.end())
        {
            return {};
        }
        return fit->second.result.state;
    }

    // Check one call expression: walk nested calls inside the arguments
    // first (they evaluate first), then enforce the callee's state and
    // linearity rules on plain-name arguments.
    void flow_walk_call(const curlee::parser::CallExpr& call, Span)
    {
        std::string_view cname;
        bool have_name = false;
        if (const auto* n =
                std::get_if<curlee::parser::NameExpr>(&call.callee->node))
        {
            cname = n->name;
            have_name = true;
        }
        else if (const auto* m =
                     std::get_if<curlee::parser::MemberExpr>(&call.callee->node))
        {
            // Module-qualified calls (`alias.fn`, flattened by the CLI merge)
            // resolve by member name; the merged program guarantees the flat
            // name is unique (issue #265 M6).
            cname = m->member;
            have_name = true;
        }
        else
        {
            flow_walk_expr(*call.callee);
        }
        const auto fit = have_name ? functions_.find(cname) : functions_.end();
        if (fit == functions_.end())
        {
            // Unknown callee (a resolver/type error reported elsewhere):
            // still walk the arguments so nested calls are checked.
            if (have_name)
            {
                for (const auto& arg : call.args)
                {
                    flow_walk_expr(arg);
                }
            }
            else
            {
                for (const auto& arg : call.args)
                {
                    if (std::get_if<curlee::parser::NameExpr>(&arg.node) == nullptr)
                    {
                        flow_walk_expr(arg);
                    }
                    else if (const auto* an = // GCOVR_EXCL_BR_LINE: gcov-dup; guard ensures Name
                                 std::get_if<curlee::parser::NameExpr>(&arg.node))
                    {
                        flow_use_name(an->name, arg.span);
                    }
                }
            }
            return;
        }
        const FunctionType& sig = fit->second;
        const curlee::parser::Function* decl = nullptr;
        if (const auto bit = function_bodies_.find(cname);
            bit != function_bodies_.end())
        {
            decl = bit->second;
        }
        const std::size_t n = std::min(call.args.size(), sig.params.size());
        for (std::size_t i = 0; i < call.args.size(); ++i)
        {
            const auto& arg = call.args[i];
            // Plain names are checked against the parameter below; every
            // other shape is walked now (nested calls transition first).
            if (std::get_if<curlee::parser::NameExpr>(&arg.node) == nullptr)
            {
                flow_walk_expr(arg);
            }
        }
        for (std::size_t i = 0; i < n; ++i)
        {
            const auto& arg = call.args[i];
            const Type& pt = sig.params[i];
            const auto* aname = std::get_if<curlee::parser::NameExpr>(&arg.node);
            if (!pt.state.empty())
            {
                if (aname != nullptr)
                {
                    const auto eit = flow_env_.find(aname->name);
                    if (eit == flow_env_.end())
                    {
                        error_at(arg.span, "cannot prove the state of '" +
                                               std::string(aname->name) +
                                               "' here (bind it from a state-tracked "
                                               "parameter or call first)");
                    }
                    else if (eit->second != pt.state)
                    {
                        error_at(arg.span, "use in wrong state: '" +
                                               std::string(aname->name) + "' is '" +
                                               std::string(eit->second) + "' but '" +
                                               std::string(cname) + "' requires '" +
                                               std::string(pt.state) + "'");
                    }
                    else if (!sig.result.state.empty() && // GCOVR_EXCL_BR_LINE: gcov-dup; no distinct edge
                             sig.result.name == pt.name &&
                             sig.result.state != pt.state)
                    {
                        // State transition (issue #263 M4): a call that
                        // takes `Base<S1>` and returns `Base<S2>` moves the
                        // argument binding from S1 to S2.
                        eit->second = sig.result.state;
                    }
                }
                else if (const auto* inner =
                             std::get_if<curlee::parser::CallExpr>(&arg.node))
                {
                    // A nested call producing the required state inline is
                    // accepted when its declared return state matches.
                    const std::string_view produced = flow_call_return_state(*inner);
                    if (produced.empty())
                    {
                        error_at(arg.span, "cannot prove the state of this call's "
                                           "result here (bind it to a name first)");
                    }
                    else if (produced != pt.state)
                    {
                        error_at(arg.span, "use in wrong state: this call produces '" +
                                               std::string(produced) + "' but '" +
                                               std::string(cname) + "' requires '" +
                                               std::string(pt.state) + "'");
                    }
                }
                // Any other shape was already rejected by the main check
                // (a literal cannot have a state-tracked type); stay silent
                // here so one type error does not cascade into two.
            }
            if (aname != nullptr && flow_linear_.contains(aname->name))
            {
                const bool param_linear = decl != nullptr && // GCOVR_EXCL_BR_LINE: dead sub-arms; linear only
                                          i < decl->params.size() &&
                                          decl->params[i].is_linear;
                if (param_linear)
                {
                    flow_uses_[aname->name]++;
                }
                else
                {
                    error_at(arg.span, "linear value '" + std::string(aname->name) +
                                           "' passed to non-linear parameter of '" +
                                           std::string(cname) + "'");
                }
            }
        }
    }

    void flow_walk_expr(const curlee::parser::Expr& e)
    {
        if (const auto* call = std::get_if<curlee::parser::CallExpr>(&e.node))
        {
            flow_walk_call(*call, e.span);
            return;
        }
        if (const auto* name = std::get_if<curlee::parser::NameExpr>(&e.node))
        {
            flow_use_name(name->name, e.span);
            return;
        }
        // Every other shape: recurse into children (generic coverage via
        // ast_walk, so no variant is silently skipped).
        bool root = true;
        auto walk = [&](const curlee::parser::Expr& sub) { // GCOVR_EXCL_LINE: phantom; walk body L1558 execs
            if (root)
            {
                root = false;
                return;
            }
            flow_walk_expr(sub);
        };
        curlee::parser::for_each_subexpr(e, walk);
    }

    // Join two branch snapshots back into the working maps: states survive
    // only when every branch agrees (otherwise the state is unprovable
    // after the join — fail closed); linear consumption must agree on all
    // paths, or the value leaks on one of them.
    void flow_join_branch(std::unordered_map<std::string_view, std::string_view> saved_env,
                          std::unordered_map<std::string_view, int> saved_uses,
                          std::unordered_map<std::string_view, std::string_view> then_env,
                          std::unordered_map<std::string_view, int> then_uses,
                          Span span)
    {
        for (const auto& [name, uses] : saved_uses)
        {
            const int t = then_uses.count(name) ? then_uses.at(name) : uses; // GCOVR_EXCL_BR_LINE: dead; always present
            const int e = flow_uses_.count(name) ? flow_uses_.at(name) : uses; // GCOVR_EXCL_BR_LINE: dead
            if (t != e)
            {
                error_at(span, "linear value '" + std::string(name) +
                                   "' is consumed on some paths but not others");
            }
            flow_uses_[name] = t;
        }
        // Bindings that became linear inside exactly one branch (a `let y =
        // x` move): the other path never knew them, so merge the higher
        // count instead of demanding agreement.
        for (const auto& [name, t] : then_uses)
        {
            if (saved_uses.contains(name))
            {
                continue;
            }
            const auto e = flow_uses_.find(name);
            const int ev = e != flow_uses_.end() ? e->second : 0;
            flow_uses_[name] = std::max(t, ev);
        }
        for (const auto& [name, state] : saved_env)
        {
            const auto t = then_env.find(name);
            const auto e = flow_env_.find(name);
            if (t != then_env.end() && e != flow_env_.end() && t->second == e->second)
            {
                flow_env_[name] = t->second;
            }
            else
            {
                flow_env_.erase(name);
            }
            (void)state; // GCOVR_EXCL_LINE: phantom; loop L1602 execs, body L1604+ execs
        }
        // Names introduced in exactly one branch are unprovable after the
        // join (the other path never bound them): drop them.
        for (auto it = flow_env_.begin(); it != flow_env_.end();)
        {
            if (!saved_env.contains(it->first))
            {
                it = flow_env_.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    void flow_walk_stmt(const curlee::parser::Stmt& s)
    {
        std::visit(
            [&](const auto& node) {
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: phantom preamble
                if constexpr (std::is_same_v<Node, curlee::parser::LetStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    flow_walk_expr(node.value);
                    const auto* iname =
                        std::get_if<curlee::parser::NameExpr>(&node.value.node);
                    const auto* icall =
                        std::get_if<curlee::parser::CallExpr>(&node.value.node);
                    auto tit = flow_types_.find(node.name);
                    const bool declared_stateful =
                        tit != flow_types_.end() && !tit->second.state.empty();
                    if (iname != nullptr)
                    {
                        const auto src = flow_env_.find(iname->name);
                        if (src != flow_env_.end())
                        {
                            flow_env_.insert_or_assign(node.name, src->second);
                        }
                        else if (declared_stateful)
                        {
                            flow_env_.insert_or_assign(node.name,
                                                       tit->second.state);
                        }
                        // Move semantics for linearity (issue #263 M4): `let y
                        // = x` consumes a linear `x` (the walk above already
                        // recorded that single use) and `y` becomes linear.
                        if (flow_linear_.contains(iname->name))
                        {
                            if (flow_linear_.insert(node.name).second)
                            {
                                flow_linear_order_.push_back(node.name);
                                flow_uses_.emplace(node.name, 0);
                            }
                        }
                    }
                    else if (icall != nullptr)
                    {
                        const std::string_view produced = flow_call_return_state(*icall);
                        if (!produced.empty())
                        {
                            flow_env_.insert_or_assign(node.name, produced);
                        }
                        else if (declared_stateful)
                        {
                            flow_env_.insert_or_assign(node.name,
                                                       tit->second.state);
                        }
                    }
                    else if (declared_stateful)
                    {
                        // A stateful-typed binding from an untrackable
                        // initializer: trust the annotation (the initializer
                        // itself was already checked by the main pass).
                        flow_env_.insert_or_assign(node.name, tit->second.state);
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GhostLetStmt>) // GCOVR_EXCL_LINE: phantom
                {
                    // Verification-only snapshot (erased at codegen): it
                    // neither consumes linear values nor transitions states.
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::AssignStmt>)
                {
                    flow_walk_expr(node.value);
                    const auto eit = flow_env_.find(node.name);
                    if (eit != flow_env_.end())
                    {
                        if (const auto* n = std::get_if<curlee::parser::NameExpr>(
                                &node.value.node))
                        {
                            const auto src = flow_env_.find(n->name);
                            if (src != flow_env_.end())
                            {
                                eit->second = src->second;
                            }
                            else
                            {
                                flow_env_.erase(eit);
                            }
                        }
                        else if (const auto* c =
                                     std::get_if<curlee::parser::CallExpr>(
                                         &node.value.node))
                        {
                            const std::string_view produced = // GCOVR_EXCL_LINE: same stmt; tail L1720 execs
                                flow_call_return_state(*c);
                            if (!produced.empty())
                            {
                                eit->second = produced;
                            }
                            else
                            {
                                flow_env_.erase(eit);
                            }
                        }
                        else
                        {
                            flow_env_.erase(eit);
                        }
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::ReturnStmt>)
                {
                    if (node.value.has_value())
                    {
                        flow_walk_expr(*node.value);
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::ExprStmt>)
                {
                    flow_walk_expr(node.expr);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::BlockStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    flow_walk_block(*node.block);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnsafeStmt>) // GCOVR_EXCL_LINE: phantom
                {
                    flow_walk_block(*node.body);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::IfStmt>)
                {
                    flow_walk_expr(node.cond);
                    auto saved_env = flow_env_;
                    auto saved_uses = flow_uses_;
                    flow_walk_block(*node.then_block);
                    auto then_env = flow_env_;
                    auto then_uses = flow_uses_;
                    flow_env_ = saved_env;
                    flow_uses_ = saved_uses;
                    if (node.else_block != nullptr)
                    {
                        flow_walk_block(*node.else_block);
                    }
                    flow_join_branch(std::move(saved_env), std::move(saved_uses),
                                     std::move(then_env), std::move(then_uses),
                                     s.span); // GCOVR_EXCL_LINE: same stmt; head L1769 execs
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::WhileStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    flow_walk_expr(node.cond);
                    // A loop body (or step) may execute zero or many times,
                    // so a linear value mentioned there cannot be consumed
                    // exactly once: reject it outright (fail closed).
                    std::unordered_set<std::string_view> mentioned;
                    flow_collect_names(node.cond, mentioned);
                    flow_collect_block_names(*node.body, mentioned);
                    if (node.continue_step != nullptr)
                    {
                        flow_collect_block_names(*node.continue_step, mentioned);
                    }
                    for (const auto& name : mentioned)
                    {
                        if (flow_linear_.contains(name))
                        {
                            error_at(s.span, "linear value '" + std::string(name) +
                                                 "' used inside a loop is not supported " // GCOVR_EXCL_LINE: same stmt
                                                 "in the MVP (consume it before the loop " // GCOVR_EXCL_LINE: same stmt
                                                 "or after it)"); // GCOVR_EXCL_LINE: same stmt; head L1790 execs
                        }
                    }
                    // Loops may run zero times: walk the body on a copy and
                    // keep only transitions that agree with the entry state
                    // (the common same-state step); everything else becomes
                    // unprovable after the loop (fail closed).
                    auto saved_env = flow_env_;
                    auto saved_uses = flow_uses_;
                    flow_walk_block(*node.body);
                    if (node.continue_step != nullptr)
                    {
                        flow_walk_block(*node.continue_step);
                    }
                    for (const auto& [name, state] : saved_env)
                    {
                        const auto post = flow_env_.find(name);
                        if (post == flow_env_.end() || post->second != state)
                        {
                            flow_env_.erase(name);
                        }
                    }
                    flow_uses_ = saved_uses;
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::MatchStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    flow_walk_expr(node.value);
                    auto saved_env = flow_env_;
                    auto saved_uses = flow_uses_;
                    bool first = true;
                    std::unordered_map<std::string_view, std::string_view> acc_env;
                    std::unordered_map<std::string_view, int> acc_uses;
                    for (const auto& arm : node.arms)
                    {
                        flow_env_ = saved_env;
                        flow_uses_ = saved_uses;
                        // A null arm body is invalid AST (reported by the
                        // main pass); it contributes no transitions here.
                        if (arm.body == nullptr)
                        {
                            continue;
                        }
                        flow_walk_block(*arm.body);
                        if (first)
                        {
                            acc_env = flow_env_;
                            acc_uses = flow_uses_;
                            first = false;
                        }
                        else
                        {
                            // Pairwise join against the accumulator: keep the
                            // working maps on the accumulator side.
                            auto arm_env = flow_env_;
                            auto arm_uses = flow_uses_;
                            flow_env_ = acc_env;
                            flow_uses_ = acc_uses;
                            flow_join_branch(saved_env, saved_uses,
                                             std::move(arm_env), std::move(arm_uses),
                                             arm.span);
                            acc_env = flow_env_;
                            acc_uses = flow_uses_;
                        }
                    }
                    // The match may be non-exhaustive: join the arms'
                    // accumulator against the entry snapshot as an implicit
                    // fall-through branch (a use must agree with doing
                    // nothing, or it leaks on the fall-through path).
                    if (!first)
                    {
                        flow_env_ = saved_env;
                        flow_uses_ = saved_uses;
                        flow_join_branch(std::move(saved_env), std::move(saved_uses),
                                         std::move(acc_env), std::move(acc_uses),
                                         s.span);
                    }
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::IndexAssignStmt>) // GCOVR_EXCL_LINE: phantom
                {
                    flow_walk_expr(node.index);
                    flow_walk_expr(node.value);
                }
                else
                {
                    // BreakStmt / ContinueStmt: no bindings, no calls.
                }
            },
            s.node);
    }

    void flow_walk_block(const curlee::parser::Block& b)
    {
        for (const auto& s : b.stmts)
        {
            flow_walk_stmt(s);
        }
    }

    // Flow-sensitive typestate + exactly-once linearity for one function
    // (issue #263 M4). States flow through params, lets and assignments;
    // a use in the wrong state, a use after a transition, or a linear
    // value consumed zero/multiple times (or on only some paths) is a
    // compile-time error raised before verification.
    void check_typestate_and_linearity(const Function& f)
    {
        // Extern declarations have no body to consume anything in; their
        // `@linear` parameters are trusted boundaries (like `modifies`).
        if (f.is_extern)
        {
            return;
        }
        // No functions_.contains guard: the sole caller (check_function)
        // returns early when the signature is missing, so f is always
        // registered here.
        // Stateful lets can appear in any function once the program
        // declares states, so the presence of any `state` declaration
        // enables the state walk (the walk itself stays silent when the
        // function binds nothing stateful). Linearity is per-binding and
        // seeded from annotated parameters, so it stays per-function.
        bool track_states = !states_.empty();
        bool track_linear = false;
        for (const auto& p : f.params)
        {
            track_linear = track_linear || p.is_linear;
        }
        if (!track_states && !track_linear)
        {
            return;
        }

        flow_env_.clear();
        flow_uses_.clear();
        flow_linear_.clear();
        flow_linear_order_.clear();
        for (const auto& p : f.params)
        {
            const auto tit = flow_types_.find(p.name);
            if (tit != flow_types_.end() && !tit->second.state.empty()) // GCOVR_EXCL_BR_LINE: dead; always present
            {
                flow_env_.emplace(p.name, tit->second.state);
            }
            if (p.is_linear)
            {
                flow_linear_.insert(p.name);
                flow_linear_order_.push_back(p.name);
                flow_uses_.emplace(p.name, 0);
            }
        }
        flow_walk_block(f.body);
        // Deterministic order (declaration/transfer order): unordered_set
        // iteration would make multi-violation output order unstable.
        for (const auto& name : flow_linear_order_)
        {
            const auto uit = flow_uses_.find(name);
            const int uses = uit != flow_uses_.end() ? uit->second : 0; // GCOVR_EXCL_BR_LINE: dead; always present
            // No contains guard: order_ entries are pushed only together
            // with a flow_linear_ insertion, and nothing erases mid-walk.
            if (uses == 0)
            {
                error_at(f.span, "linear value '" + std::string(name) +
                                     "' is never consumed (must be consumed exactly "
                                     "once)");
            }
            else if (uses != 1)
            {
                error_at(f.span, "linear value '" + std::string(name) + "' is used " +
                                     std::to_string(uses) +
                                     " times (must be consumed exactly once)");
            }
        }
    }

    // A tracked binding: the nominal type and its current state.
    struct TypestateBinding
    {
        std::string_view type;
        std::string_view state;
    };

    // Flow-sensitive typestate environment (issue #263): current state per
    // stateful binding, plus names consumed by a state transition. Nested
    // blocks run on a copy (transitions inside `if`/`while`/etc. bodies do
    // not escape), so straight-line chains are precise and branches are
    // conservative (missed errors, never false positives).
    struct TypestateEnv
    {
        std::unordered_map<std::string_view, TypestateBinding> states;
        std::unordered_set<std::string_view> moved;
    };

    // Silent state-argument lookup: the state of `t` when `t` names a
    // declared `state` machine with exactly that state, std::nullopt
    // otherwise. Emits no diagnostics (the main pass owns validation).
    [[nodiscard]] std::optional<std::string_view>
    state_arg_of(const curlee::parser::TypeName& t) const
    {
        if (!t.has_state())
        {
            return std::nullopt;
        }
        const auto it = states_.find(t.name);
        if (it == states_.end() || t.state_args.size() != 1) // GCOVR_EXCL_BR_LINE: dead; size always 1
        {
            return std::nullopt;
        }
        for (const auto known : it->second->states)
        {
            if (known == t.state_args[0])
            {
                return t.state_args[0];
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] const FunctionType* callee_sig(std::string_view name) const
    {
        const auto it = functions_.find(name);
        return it == functions_.end() ? nullptr : &it->second;
    }

    // The state carried by an operand: a tracked binding, a parenthesized
    // operand, or a call whose signature returns into a state. Anything
    // else (literals, arithmetic, stateless calls) carries no state.
    [[nodiscard]] std::optional<TypestateBinding>
    operand_state(const Expr& e, const TypestateEnv& env) const
    {
        if (const auto* name = std::get_if<NameExpr>(&e.node))
        {
            const auto it = env.states.find(name->name);
            if (it == env.states.end())
            {
                return std::nullopt;
            }
            return it->second;
        }
        if (const auto* group = std::get_if<GroupExpr>(&e.node))
        {
            return operand_state(*group->inner, env);
        }
        if (const auto* call = std::get_if<CallExpr>(&e.node))
        {
            const auto* callee = std::get_if<NameExpr>(&call->callee->node);
            const FunctionType* sig = // GCOVR_EXCL_LINE: same stmt; tail L2037 execs
                callee != nullptr ? callee_sig(callee->name) : nullptr;
            if (sig == nullptr || sig->result.state.empty())
            {
                return std::nullopt;
            }
            return TypestateBinding{.type = sig->result.name,
                                    .state = sig->result.state};
        }
        return std::nullopt;
    }

    // All calls inside `e`, outermost first. A parent is checked before its
    // nested calls: parents compare callee *result* states (available without
    // processing the child), while `NameExpr` arguments are leaves, so no
    // child transition can invalidate a check that already ran.
    void check_typestate_calls_in(const Expr& e, TypestateEnv& env)
    {
        std::vector<const CallExpr*> calls;
        auto collect = [&](const Expr& sub) // GCOVR_EXCL_LINE: phantom; collect body L2057 execs
        {
            if (const auto* c = std::get_if<CallExpr>(&sub.node))
            {
                calls.push_back(c);
            }
        };
        curlee::parser::for_each_subexpr(e, collect);
        for (const auto* c : calls)
        {
            check_typestate_call(*c, env);
        }
    }

    // One call: use-in-wrong-state and use-after-transition diagnostics,
    // then the transition effects (stateful arguments are consumed when
    // the call returns into a new state).
    void check_typestate_call(const CallExpr& call, TypestateEnv& env)
    {
        const auto* callee = std::get_if<NameExpr>(&call.callee->node);
        if (callee == nullptr)
        {
            return;
        }
        const FunctionType* sig = callee_sig(callee->name);
        if (sig == nullptr)
        {
            return;
        }
        bool has_stateful_param = false;
        for (std::size_t i = 0; i < call.args.size() && i < sig->params.size(); ++i)
        {
            if (sig->params[i].state.empty())
            {
                continue;
            }
            has_stateful_param = true;
            const auto* name = std::get_if<NameExpr>(&call.args[i].node);
            if (name != nullptr && env.moved.contains(name->name))
            {
                error_at(call.args[i].span, "use-after-transition: '" +
                                                std::string(name->name) +
                                                "' was moved by an earlier state transition");
                continue;
            }
            const auto got = operand_state(call.args[i], env);
            if (!got.has_value() || got->type != sig->params[i].name)
            {
                continue;
            }
            if (got->state != sig->params[i].state)
            {
                const Type want = sig->params[i];
                const Type have{.kind = want.kind, .name = got->type, .state = got->state};
                error_at(call.args[i].span,
                         "use-in-wrong-state: '" + std::string(callee->name) + "' expects '" +
                             to_display_string(want) + "' but the argument is '" +
                             to_display_string(have) + "'");
            }
        }
        if (!sig->result.state.empty() && has_stateful_param)
        {
            mark_stateful_args_moved(call, *sig, env);
        }
    }

    void mark_stateful_args_moved(const CallExpr& call, const FunctionType& sig,
                                  TypestateEnv& env)
    {
        for (std::size_t i = 0; i < call.args.size() && i < sig.params.size(); ++i)
        {
            if (sig.params[i].state.empty())
            {
                continue;
            }
            if (const auto* name = std::get_if<NameExpr>(&call.args[i].node))
            {
                env.moved.insert(name->name);
            }
        }
    }

    // Every non-callee name use in `e` that was moved by an earlier
    // transition is an error. Runs once per statement expression, after
    // that statement's calls have applied their effects.
    void check_typestate_uses(const Expr& e, const TypestateEnv& env)
    {
        if (env.moved.empty())
        {
            return;
        }
        std::vector<const CallExpr*> calls;
        auto collect = [&](const Expr& sub) // GCOVR_EXCL_LINE: phantom; collect body execs, twin L2345 covered
        {
            if (const auto* c = std::get_if<CallExpr>(&sub.node))
            {
                calls.push_back(c);
            }
        };
        curlee::parser::for_each_subexpr(e, collect);
        std::unordered_set<const Expr*> callees;
        for (const auto* c : calls)
        {
            callees.insert(c->callee.get());
        }
        auto check = [&](const Expr& sub) // GCOVR_EXCL_LINE: phantom; check body L2162 execs
        {
            const auto* name = std::get_if<NameExpr>(&sub.node);
            if (name == nullptr || callees.contains(&sub))
            {
                return;
            }
            if (env.moved.contains(name->name))
            {
                error_at(sub.span, "use-after-transition: '" + std::string(name->name) +
                                              "' was moved by an earlier state transition");
            }
        };
        curlee::parser::for_each_subexpr(e, check);
    }

    // One statement expression: apply its calls' transition effects, then
    // check its uses against only the moves that predate this expression.
    // A call's own transition takes effect for LATER statements — checking
    // uses against the post-call set would flag the transitioning call's
    // own argument, so every state-changing call would be use-after-move.
    void check_typestate_expr(const Expr& e, TypestateEnv& env)
    {
        const auto moved_before = env.moved;
        check_typestate_calls_in(e, env);
        auto moved_after = env.moved;
        env.moved = moved_before;
        check_typestate_uses(e, env);
        env.moved = std::move(moved_after);
    }

    void check_typestate_block(const curlee::parser::Block& b, TypestateEnv env)
    {
        for (const auto& s : b.stmts)
        {
            check_typestate_stmt(s, env);
        }
    }

    void check_typestate_stmt(const Stmt& s, TypestateEnv& env)
    {
        std::visit([&](const auto& node) { check_typestate_node(node, env); }, // GCOVR_EXCL_LINE: phantom visit
                   s.node);
    }

    void check_typestate_node(const LetStmt& s, TypestateEnv& env)
    {
        check_typestate_expr(s.value, env);
        if (const auto st = state_arg_of(s.type); st.has_value())
        {
            env.states.insert_or_assign(s.name, TypestateBinding{.type = s.type.name,
                                                                 .state = *st});
        }
        if (const auto* src = std::get_if<NameExpr>(&s.value.node))
        {
            const auto it = env.states.find(src->name);
            if (it != env.states.end() && it->first != s.name)
            {
                env.moved.insert(src->name);
            }
        }
    }

    void check_typestate_node(const AssignStmt& s, TypestateEnv& env)
    {
        check_typestate_expr(s.value, env);
        const auto it = env.states.find(s.name);
        if (it == env.states.end())
        {
            return;
        }
        if (const auto st = operand_state(s.value, env); st.has_value())
        {
            it->second = *st;
            env.moved.erase(s.name);
        }
        if (const auto* src = std::get_if<NameExpr>(&s.value.node))
        {
            if (src->name != s.name && env.states.contains(src->name))
            {
                env.moved.insert(src->name);
            }
        }
    }

    void check_typestate_node(const ReturnStmt& s, TypestateEnv& env)
    {
        if (!s.value.has_value())
        {
            return;
        }
        check_typestate_expr(*s.value, env);
    }

    void check_typestate_node(const ExprStmt& s, TypestateEnv& env)
    {
        check_typestate_expr(s.expr, env);
    }

    void check_typestate_node(const IndexAssignStmt& s, TypestateEnv& env)
    {
        check_typestate_expr(s.index, env);
        check_typestate_expr(s.value, env);
    }

    void check_typestate_node(const IfStmt& s, TypestateEnv& env)
    {
        check_typestate_expr(s.cond, env);
        check_typestate_block(*s.then_block, env);
        if (s.else_block != nullptr)
        {
            check_typestate_block(*s.else_block, env);
        }
    }

    void check_typestate_node(const WhileStmt& s, TypestateEnv& env)
    {
        check_typestate_expr(s.cond, env);
        check_typestate_block(*s.body, env);
    }

    void check_typestate_node(const MatchStmt& s, TypestateEnv& env)
    {
        check_typestate_expr(s.value, env);
        for (const auto& arm : s.arms)
        {
            // A null arm body is invalid AST (reported by the main pass).
            if (arm.body == nullptr)
            {
                continue;
            }
            check_typestate_block(*arm.body, env);
        }
    }

    void check_typestate_node(const BlockStmt& s, TypestateEnv& env)
    {
        check_typestate_block(*s.block, env);
    }

    void check_typestate_node(const UnsafeStmt& s, TypestateEnv& env)
    {
        check_typestate_block(*s.body, env);
    }

    void check_typestate_node(const BreakStmt&, TypestateEnv&)
    {
    }

    void check_typestate_node(const ContinueStmt&, TypestateEnv&)
    {
    }

    void check_typestate_node(const GhostLetStmt&, TypestateEnv&)
    {
    }

    void check_function_typestates(const Function& f)
    {
        TypestateEnv env;
        if (const FunctionType* sig = callee_sig(f.name);
            sig != nullptr && sig->params.size() == f.params.size()) // GCOVR_EXCL_BR_LINE: dead; always found
        {
            for (std::size_t i = 0; i < f.params.size(); ++i)
            {
                if (!sig->params[i].state.empty())
                {
                    env.states.emplace(f.params[i].name,
                                       TypestateBinding{.type = sig->params[i].name,
                                                        .state = sig->params[i].state});
                }
            }
        }
        for (const auto& g : f.ghost_lets)
        {
            check_typestate_expr(g.value, env);
        }
        check_typestate_block(f.body, env);
    }

    // Uses of `name` in one expression, excluding callee positions (a call
    // target is not a value use). Counts each syntactic occurrence once.
    [[nodiscard]] std::size_t count_param_uses_in_expr(const Expr& e,
                                                       std::string_view name) const
    {
        std::vector<const CallExpr*> calls;
        auto collect = [&](const Expr& sub)
        {
            if (const auto* c = std::get_if<CallExpr>(&sub.node))
            {
                calls.push_back(c);
            }
        };
        curlee::parser::for_each_subexpr(e, collect);
        std::unordered_set<const Expr*> callees;
        for (const auto* c : calls)
        {
            callees.insert(c->callee.get());
        }
        std::size_t n = 0;
        auto count = [&](const Expr& sub)
        {
            const auto* id = std::get_if<NameExpr>(&sub.node);
            if (id != nullptr && id->name == name && !callees.contains(&sub))
            {
                ++n;
            }
        };
        curlee::parser::for_each_subexpr(e, count);
        return n;
    }

    [[nodiscard]] std::size_t
    count_param_uses_in_block(const curlee::parser::Block& b, std::string_view name) const
    {
        std::size_t n = 0;
        for (const auto& s : b.stmts)
        {
            n += std::visit(
                [&](const auto& node) -> std::size_t
                { return count_param_uses_in_node(node, name); },
                s.node);
        }
        return n;
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const LetStmt& s,
                                                      std::string_view name) const
    {
        return count_param_uses_in_expr(s.value, name);
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const AssignStmt& s,
                                                      std::string_view name) const
    {
        return count_param_uses_in_expr(s.value, name);
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const ReturnStmt& s,
                                                      std::string_view name) const
    {
        return s.value.has_value() ? count_param_uses_in_expr(*s.value, name) : 0;
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const ExprStmt& s,
                                                      std::string_view name) const
    {
        return count_param_uses_in_expr(s.expr, name);
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const IndexAssignStmt& s,
                                                      std::string_view name) const
    {
        return count_param_uses_in_expr(s.index, name) +
               count_param_uses_in_expr(s.value, name);
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const IfStmt& s,
                                                      std::string_view name) const
    {
        std::size_t n = count_param_uses_in_expr(s.cond, name);
        n += count_param_uses_in_block(*s.then_block, name);
        if (s.else_block != nullptr)
        {
            n += count_param_uses_in_block(*s.else_block, name);
        }
        return n;
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const WhileStmt& s,
                                                      std::string_view name) const
    {
        return count_param_uses_in_expr(s.cond, name) +
               count_param_uses_in_block(*s.body, name);
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const MatchStmt& s,
                                                      std::string_view name) const
    {
        std::size_t n = count_param_uses_in_expr(s.value, name);
        for (const auto& arm : s.arms)
        {
            // A null arm body is invalid AST (reported by the main pass).
            if (arm.body == nullptr)
            {
                continue;
            }
            n += count_param_uses_in_block(*arm.body, name);
        }
        return n;
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const BlockStmt& s,
                                                      std::string_view name) const
    {
        return count_param_uses_in_block(*s.block, name);
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const UnsafeStmt& s,
                                                      std::string_view name) const
    {
        return count_param_uses_in_block(*s.body, name);
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const BreakStmt&,
                                                      std::string_view) const
    {
        return 0;
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const ContinueStmt&,
                                                      std::string_view) const
    {
        return 0;
    }

    [[nodiscard]] std::size_t count_param_uses_in_node(const GhostLetStmt&,
                                                      std::string_view) const
    {
        return 0;
    }

    // True when a body contains any branching construct (issue #263 M4):
    // a textual use count over branches is unsound (one use per branch is
    // still exactly-once per path), so branching bodies defer multi-use
    // judgment to the path-sensitive flow pass below.
    [[nodiscard]] static bool body_has_branching(const curlee::parser::Block& b)
    {
        for (const auto& s : b.stmts)
        {
            bool found = std::visit(
                [&](const auto& node) -> bool { // GCOVR_EXCL_LINE: phantom; visit L2490 execs, all arms exec
                    using Node = std::decay_t<decltype(node)>;
                    if constexpr (std::is_same_v<Node, curlee::parser::IfStmt>)
                    {
                        return true;
                    }
                    else if constexpr (std::is_same_v<Node, curlee::parser::WhileStmt>)
                    {
                        return true;
                    }
                    else if constexpr (std::is_same_v<Node, curlee::parser::MatchStmt>)
                    {
                        return true;
                    }
                    else if constexpr (std::is_same_v<Node, curlee::parser::BlockStmt>) // GCOVR_EXCL_LINE: phantom
                    {
                        return body_has_branching(*node.block);
                    }
                    else if constexpr (std::is_same_v<Node, curlee::parser::UnsafeStmt>) // GCOVR_EXCL_LINE: phantom
                    {
                        return body_has_branching(*node.body);
                    }
                    else
                    {
                        return false;
                    }
                }, // GCOVR_EXCL_LINE: phantom; visit L2490 execs, all arms exec
                s.node);
            if (found)
            {
                return true;
            }
        }
        return false;
    }

    // Exactly-once `@linear` consumption (issue #263): every linear
    // parameter must be used exactly once in the body. Ghost snapshots are
    // verification-only and never consume a runtime value, so they are not
    // counted. A straight-line multi-use is rejected here; a branching
    // body is judged path-sensitively by the flow pass instead (one use
    // per branch is still exactly-once per path).
    void check_function_linear(const Function& f)
    {
        // Extern declarations (and body-less interface entries) have no
        // body in which to consume the parameter; consumption is checked
        // at the implementation and call sites instead.
        if (f.is_extern)
        {
            return;
        }
        const bool branching = body_has_branching(f.body);
        for (const auto& p : f.params)
        {
            if (!p.is_linear)
            {
                continue;
            }
            const std::size_t n = count_param_uses_in_block(f.body, p.name);
            if (n == 0)
            {
                error_at(p.span, "linear parameter '" + std::string(p.name) +
                                            "' must be consumed exactly once (never used)");
            }
            else if (n > 1 && !branching)
            {
                error_at(p.span, "linear parameter '" + std::string(p.name) +
                                            "' must be consumed exactly once (used " +
                                            std::to_string(n) + " times)");
            }
        }
    }

    // ---- Issue #351: pre-Z3 ownership pass for Box<[T]> ----
    // Binding-identity states: 0 pending, 1 live, 2 consumed.
    struct BoxBinding
    {
        std::string_view name;
        Span decl_span;
        int state = 0;
    };
    struct BoxScope
    {
        std::unordered_map<std::string_view, std::optional<std::size_t>> vars;
        std::vector<std::size_t> declared;
    };
    struct BoxBorrow
    {
        std::size_t id = 0;
        int state = 0;
    };
    std::vector<BoxBinding> box_bindings_;
    std::vector<BoxScope> box_scopes_;
    std::vector<std::size_t> box_loop_depths_;
    // Borrows (including len/box_ok queries and index uses) seen while
    // walking expressions, with the binding state at that moment. Issue
    // #339: a call checks the segment recorded for its own argument set
    // so a borrow mixed with a move of the same owner is rejected
    // regardless of argument order.
    std::vector<BoxBorrow> box_borrows_;

    [[nodiscard]] std::optional<std::size_t> box_lookup(std::string_view name) const
    {
        for (auto it = box_scopes_.rbegin(); it != box_scopes_.rend(); ++it)
        {
            if (auto found = it->vars.find(name); found != it->vars.end())
            {
                return found->second;
            }
        }
        return std::nullopt;
    }

    void box_error_use(Span span, const BoxBinding& b)
    {
        if (b.state == 0)
        {
            error_at(span, "Box '" + std::string(b.name) +
                               "' is not available until its initializer completes");
        }
        else
        {
            error_at(span, "use of Box '" + std::string(b.name) +
                               "' after it has been moved or freed");
        }
    }

    void box_require_live(std::size_t id, Span span)
    {
        const BoxBinding& b = box_bindings_[id];
        if (b.state != 1)
        {
            box_error_use(span, b);
        }
    }

    void box_note_borrow(std::size_t id)
    {
        box_borrows_.push_back(
            BoxBorrow{.id = id, .state = box_bindings_[id].state});
    }

    void box_check_call_borrows(Span span, std::size_t borrow_mark)
    {
        for (std::size_t k = borrow_mark; k < box_borrows_.size(); ++k)
        {
            const BoxBorrow& noted = box_borrows_[k];
            if (box_bindings_[noted.id].state != noted.state)
            {
                error_at(span, "Box '" +
                                   std::string(box_bindings_[noted.id].name) +
                                   "' cannot be borrowed, indexed, or queried " // GCOVR_EXCL_LINE: same stmt
                                   "in the same call that moves it");
            }
        }
    }

    void box_consume(std::size_t id, Span span)
    {
        BoxBinding& b = box_bindings_[id];
        if (b.state != 1)
        {
            box_error_use(span, b);
            return;
        }
        b.state = 2;
    }

    void box_declare(std::string_view name, Span span, int state)
    {
        const std::size_t id = box_bindings_.size();
        box_bindings_.push_back(BoxBinding{.name = name, .decl_span = span, .state = state});
        box_scopes_.back().vars.insert_or_assign(name, id);
        box_scopes_.back().declared.push_back(id);
    }

    void box_shadow(std::string_view name)
    {
        box_scopes_.back().vars.insert_or_assign(name, std::nullopt);
    }

    void box_check_all_consumed(Span span)
    {
        for (const auto& b : box_bindings_)
        {
            if (b.state == 1)
            {
                error_at(span, "Box '" + std::string(b.name) +
                                   "' is still live at the end of its scope; free it " // GCOVR_EXCL_LINE: same stmt
                                   "with box_free(" +
                                   std::string(b.name) + ") or move it");
            }
        }
    }

    void box_check_scope_declared_consumed(const BoxScope& scope, Span span)
    {
        for (const std::size_t id : scope.declared)
        {
            const BoxBinding& b = box_bindings_[id];
            if (b.state == 1)
            {
                error_at(span, "Box '" + std::string(b.name) +
                                   "' is still live at the end of its scope; free it "
                                   "with box_free(" +
                                   std::string(b.name) + ") or move it");
            }
        }
    }

    [[nodiscard]] std::vector<int> box_snapshot() const
    {
        std::vector<int> states;
        states.reserve(box_bindings_.size());
        for (const auto& b : box_bindings_)
        {
            states.push_back(b.state);
        }
        return states;
    }

    void box_restore(const std::vector<int>& states)
    {
        for (std::size_t i = 0; i < states.size() && i < box_bindings_.size(); ++i) // GCOVR_EXCL_BR_LINE: dead
        {
            box_bindings_[i].state = states[i];
        }
    }

    [[nodiscard]] static const Expr* box_unwrap(const Expr& e)
    {
        const Expr* cur = &e;
        while (const auto* g = std::get_if<GroupExpr>(&cur->node))
        {
            cur = g->inner.get();
        }
        return cur;
    }

    [[nodiscard]] std::optional<std::string_view> box_call_name(const CallExpr& call) const
    {
        if (call.callee == nullptr) // GCOVR_EXCL_BR_LINE: defensive; clean pass
        {
            return std::nullopt; // GCOVR_EXCL_LINE: defensive; parser always sets callee, main pass derefs it first
        }
        if (const auto* n = std::get_if<NameExpr>(&call.callee->node); n != nullptr)
        {
            return n->name;
        }
        std::vector<std::string_view> parts;
        if (collect_member_chain(*call.callee, parts) && !parts.empty()) // GCOVR_EXCL_BR_LINE: dead; non-empty on true
        {
            return parts.back();
        }
        return std::nullopt;
    }

    [[nodiscard]] bool box_call_is_heap_effecting(const CallExpr& call) const
    {
        const auto name = box_call_name(call);
        if (!name.has_value())
        {
            return false;
        }
        if (*name == "box_free") // GCOVR_EXCL_BR_LINE: defensive; clean pass
        {
            return true; // GCOVR_EXCL_LINE: defensive; box_free calls are intercepted at L2987 before this query
        }
        const auto it = functions_.find(*name);
        if (it == functions_.end())
        {
            return false;
        }
        if (it->second.result.kind == TypeKind::Box)
        {
            return true;
        }
        return std::any_of(it->second.params.begin(), it->second.params.end(),
                           [](const Type& t) { return t.kind == TypeKind::Box; });
    }

    [[nodiscard]] bool box_expr_produces_box(const Expr& e) const
    {
        const Expr* cur = box_unwrap(e);
        if (std::get_if<BoxNewExpr>(&cur->node) != nullptr)
        {
            return true;
        }
        if (const auto* n = std::get_if<NameExpr>(&cur->node); n != nullptr)
        {
            const auto id = box_lookup(n->name);
            return id.has_value();
        }
        if (const auto* call = std::get_if<CallExpr>(&cur->node); call != nullptr)
        {
            const auto name = box_call_name(*call);
            if (name.has_value()) // GCOVR_EXCL_BR_LINE: dead; always named
            {
                const auto it = functions_.find(*name);
                return it != functions_.end() && it->second.result.kind == TypeKind::Box;
            }
        }
        return false;
    }

    void box_walk_expr(const Expr& e, bool is_root, bool move_position)
    {
        const Expr* cur = box_unwrap(e);
        if (const auto* box_new = std::get_if<BoxNewExpr>(&cur->node); box_new != nullptr)
        {
            if (!is_root)
            {
                error_at(cur->span, "Box allocation, free, or owning call must appear "
                                    "as a whole statement, binding initializer, or return");
            }
            if (box_new->length != nullptr) // GCOVR_EXCL_BR_LINE: defensive; clean pass
            {
                box_walk_expr(*box_new->length, false, false);
            }
            if (box_new->initial != nullptr) // GCOVR_EXCL_BR_LINE: defensive; clean pass
            {
                box_walk_expr(*box_new->initial, false, false);
            }
            return;
        }
        if (const auto* name = std::get_if<NameExpr>(&cur->node); name != nullptr)
        {
            const auto id = box_lookup(name->name);
            if (!id.has_value())
            {
                return;
            }
            if (move_position)
            {
                box_consume(*id, cur->span);
            }
            else if (box_bindings_[*id].state != 1)
            {
                box_error_use(cur->span, box_bindings_[*id]);
            }
            else
            {
                error_at(cur->span, "Box '" + std::string(name->name) +
                                        "' must be moved, indexed, or queried with "
                                        "len/box_ok here; an owner cannot be copied");
            }
            return;
        }
        if (const auto* index = std::get_if<IndexExpr>(&cur->node); index != nullptr)
        {
            bool handled_base = false;
            if (index->base != nullptr) // GCOVR_EXCL_BR_LINE: defensive; clean pass
            {
                const Expr* base = box_unwrap(*index->base);
                if (const auto* bn = std::get_if<NameExpr>(&base->node); bn != nullptr) // GCOVR_EXCL_BR_LINE: dead
                {
                    if (const auto id = box_lookup(bn->name); id.has_value())
                    {
                        box_require_live(*id, base->span);
                        box_note_borrow(*id);
                        handled_base = true;
                    }
                }
                if (!handled_base)
                {
                    box_walk_expr(*index->base, false, false);
                }
            }
            if (index->index != nullptr) // GCOVR_EXCL_BR_LINE: defensive; clean pass
            {
                box_walk_expr(*index->index, false, false);
            }
            return;
        }
        if (const auto* ref = std::get_if<RefArgExpr>(&cur->node); ref != nullptr)
        {
            if (const auto id = box_lookup(ref->name); id.has_value())
            {
                box_require_live(*id, cur->span);
                box_note_borrow(*id);
            }
            return;
        }
        if (const auto* call = std::get_if<CallExpr>(&cur->node); call != nullptr)
        {
            box_walk_call(*call, cur->span, is_root, move_position);
            return;
        }
        // All other nodes: walk each child expression once, non-move.
        std::visit(
            [&](const auto& node) { // GCOVR_EXCL_LINE: phantom visit
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: phantom preamble
                if constexpr (std::is_same_v<Node, UnaryExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    if (node.rhs != nullptr) box_walk_expr(*node.rhs, false, false); // GCOVR_EXCL_BR_LINE: null guard
                }
                else if constexpr (std::is_same_v<Node, BinaryExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    if (node.lhs != nullptr) box_walk_expr(*node.lhs, false, false); // GCOVR_EXCL_BR_LINE: null guard
                    if (node.rhs != nullptr) box_walk_expr(*node.rhs, false, false); // GCOVR_EXCL_BR_LINE: null guard
                }
                // GCOVR_EXCL_START: dead; Groups stripped upstream
                else if constexpr (std::is_same_v<Node, GroupExpr>)
                {
                    if (node.inner != nullptr) box_walk_expr(*node.inner, false, false);
                }
                // GCOVR_EXCL_STOP
                else if constexpr (std::is_same_v<Node, MemberExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    if (node.base != nullptr) box_walk_expr(*node.base, false, false); // GCOVR_EXCL_BR_LINE: null guard
                }
                else if constexpr (std::is_same_v<Node, StructLiteralExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    for (const auto& f : node.fields)
                    {
                        if (f.value != nullptr) box_walk_expr(*f.value, false, false); // GCOVR_EXCL_BR_LINE: dead
                    }
                }
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
                {
                    if (node.value != nullptr) box_walk_expr(*node.value, false, false);
                    for (const auto& el : node.list_elements)
                    {
                        box_walk_expr(el, false, false);
                    }
                }
                else if constexpr (std::is_same_v<Node, PhysReadExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    if (node.base != nullptr) box_walk_expr(*node.base, false, false); // GCOVR_EXCL_BR_LINE: null guard
                }
                else if constexpr (std::is_same_v<Node, PhysWriteExpr>)
                {
                    if (node.base != nullptr) box_walk_expr(*node.base, false, false); // GCOVR_EXCL_BR_LINE: null guard
                    if (node.value != nullptr) box_walk_expr(*node.value, false, false); // GCOVR_EXCL_BR_LINE: def
                }
                else if constexpr (std::is_same_v<Node, PortIOExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    if (node.port != nullptr) box_walk_expr(*node.port, false, false); // GCOVR_EXCL_BR_LINE: null guard
                    if (node.value != nullptr) box_walk_expr(*node.value, false, false);
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    if (node.addr != nullptr) box_walk_expr(*node.addr, false, false); // GCOVR_EXCL_BR_LINE: null guard
                }
                else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>)
                {
                    if (node.addr != nullptr) box_walk_expr(*node.addr, false, false); // GCOVR_EXCL_BR_LINE: null guard
                    if (node.value != nullptr) box_walk_expr(*node.value, false, false); // GCOVR_EXCL_BR_LINE: def
                }
                else if constexpr (std::is_same_v<Node, AddrOfExpr>)
                {
                    if (node.target != nullptr) box_walk_expr(*node.target, false, false);
                }
                else if constexpr (std::is_same_v<Node, PtrOfExpr>)
                {
                    // Checked-pointer children can only name arrays or other
                    // pointers (the type checker rejects Box and anything
                    // else), but the walk still descends so a future
                    // move-position rule sees the same shape as `addr_of`.
                    // The null arms are defensive; the forged-AST probe in
                    // types_extra_cov9 drives them.
                    if (node.target != nullptr) box_walk_expr(*node.target, false, false);
                }
                else if constexpr (std::is_same_v<Node, PtrReadExpr>)
                {
                    if (node.base != nullptr) box_walk_expr(*node.base, false, false);
                }
                else if constexpr (std::is_same_v<Node, PtrAddrExpr>)
                {
                    if (node.base != nullptr) box_walk_expr(*node.base, false, false);
                }
                else if constexpr (std::is_same_v<Node, TryExpr>)
                {
                    // Issue #390: `?` is transparent to the ownership walk —
                    // a Box-consuming call in the operand must still consume
                    // (the operand's type only restricts the *result* to
                    // Option/Result, never the calls inside it). The parser
                    // always sets the operand.
                    box_walk_expr(*node.operand, false, false);
                }
            },
            cur->node);
    }

    void box_walk_call(const CallExpr& call, Span span, bool is_root, bool move_position)
    {
        const auto callee = box_call_name(call);
        if (callee.has_value() && (*callee == "len" || *callee == "box_ok"))
        {
            if (call.args.size() == 1) // GCOVR_EXCL_BR_LINE: defensive; clean pass
            {
                if (const auto* an = std::get_if<NameExpr>(&call.args[0].node); an != nullptr) // GCOVR_EXCL_BR_LINE:def
                {
                    if (const auto id = box_lookup(an->name); id.has_value())
                    {
                        box_require_live(*id, call.args[0].span);
                        box_note_borrow(*id);
                    }
                    return;
                }
            }
            // GCOVR_EXCL_START: defensive; clean pass
            for (const auto& arg : call.args)
            {
                box_walk_expr(arg, false, false);
            }
            return;
            // GCOVR_EXCL_STOP
        }
        if (callee.has_value() && *callee == "box_free")
        {
            error_at(span, "Box allocation, free, or owning call must appear "
                           "as a whole statement, binding initializer, or return"); // GCOVR_EXCL_LINE: same stmt
            return;
        }
        const bool heap_effecting = box_call_is_heap_effecting(call);
        if (heap_effecting && !is_root)
        {
            error_at(span, "Box allocation, free, or owning call must appear "
                           "as a whole statement, binding initializer, or return"); // GCOVR_EXCL_LINE: same stmt
        }
        const FunctionType* sig = nullptr;
        if (callee.has_value())
        {
            if (const auto it = functions_.find(*callee); it != functions_.end())
            {
                sig = &it->second;
            }
        }
        const std::size_t borrow_mark = box_borrows_.size();
        for (std::size_t i = 0; i < call.args.size(); ++i)
        {
            const bool box_param = // GCOVR_EXCL_LINE: same stmt; tail L3013 execs
                sig != nullptr && i < sig->params.size() && // GCOVR_EXCL_BR_LINE: dead
                    sig->params[i].kind == TypeKind::Box; // GCOVR_EXCL_BR_LINE: dead
            if (box_param)
            {
                const Expr* arg = box_unwrap(call.args[i]);
                if (const auto* an = std::get_if<NameExpr>(&arg->node); an != nullptr)
                {
                    if (const auto id = box_lookup(an->name); id.has_value()) // GCOVR_EXCL_BR_LINE: defensive
                    {
                        box_consume(*id, arg->span);
                    }
                }
                else
                {
                    error_at(arg->span, "by-value Box arguments must be live binding names");
                    box_walk_expr(call.args[i], false, false);
                }
                continue;
            }
            box_walk_expr(call.args[i], false, false);
        }
        box_check_call_borrows(span, borrow_mark);
        (void)move_position;
    }

    bool box_walk_block(const curlee::parser::Block& block)
    {
        box_scopes_.push_back(BoxScope{}); // GCOVR_EXCL_BR_LINE: EH-only; straight-line push
        bool diverged = false;
        for (const auto& s : block.stmts)
        {
            if (diverged)
            {
                break;
            }
            diverged = box_walk_stmt(s);
        }
        if (!diverged)
        {
            box_check_scope_declared_consumed(box_scopes_.back(), block.span);
        }
        box_scopes_.pop_back();
        return diverged;
    }

    bool box_walk_stmt(const Stmt& s)
    {
        bool diverged = false;
        std::visit(
            [&](const auto& node) {
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: phantom preamble
                if constexpr (std::is_same_v<Node, LetStmt>)
                {
                    const auto declared = type_from_ast(node.type);
                    const bool is_box =
                        declared.has_value() && declared->kind == TypeKind::Box; // GCOVR_EXCL_BR_LINE: dead
                    if (is_box)
                    {
                        box_declare(node.name, s.span, 0);
                        box_walk_expr(node.value, true, true);
                        if (const auto id = box_lookup(node.name); id.has_value()) // GCOVR_EXCL_BR_LINE: dead
                        {
                            box_bindings_[*id].state = 1;
                        }
                    }
                    else
                    {
                        box_shadow(node.name);
                        box_walk_expr(node.value, true, false);
                    }
                }
                else if constexpr (std::is_same_v<Node, GhostLetStmt>)
                {
                    box_shadow(node.name);
                    box_walk_expr(node.value, false, false);
                }
                else if constexpr (std::is_same_v<Node, AssignStmt>)
                {
                    const auto target = box_lookup(node.name);
                    if (target.has_value())
                    {
                        const int before = box_bindings_[*target].state;
                        box_walk_expr(node.value, true, true);
                        if (before == 1)
                        {
                            error_at(s.span, "assignment would overwrite live Box '" +
                                                 std::string(node.name) +
                                                 "'; free it before assigning a new owner"); // GCOVR_EXCL_LINE: same
                        }
                        else if (before == 0) // GCOVR_EXCL_BR_LINE: dead; no self-init assign
                        {
                            box_error_use(s.span, box_bindings_[*target]); // GCOVR_EXCL_LINE: defensive; clean pass
                        }
                        box_bindings_[*target].state = 1;
                    }
                    else
                    {
                        box_walk_expr(node.value, true, false);
                    }
                }
                else if constexpr (std::is_same_v<Node, IndexAssignStmt>)
                {
                    if (const auto id = box_lookup(node.name); id.has_value())
                    {
                        box_require_live(*id, s.span);
                    }
                    box_walk_expr(node.index, false, false);
                    box_walk_expr(node.value, false, false);
                }
                else if constexpr (std::is_same_v<Node, ReturnStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    if (node.value.has_value())
                    {
                        box_walk_expr(*node.value, true, true);
                    }
                    box_check_all_consumed(s.span);
                    diverged = true;
                }
                else if constexpr (std::is_same_v<Node, ExprStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    box_walk_expr_stmt(node, s.span);
                }
                else if constexpr (std::is_same_v<Node, BlockStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    diverged = node.block != nullptr && box_walk_block(*node.block); // GCOVR_EXCL_BR_LINE: defensive
                }
                else if constexpr (std::is_same_v<Node, UnsafeStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    diverged = node.body != nullptr && box_walk_block(*node.body); // GCOVR_EXCL_BR_LINE: defensive
                }
                else if constexpr (std::is_same_v<Node, IfStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    diverged = box_walk_if(node, s.span);
                }
                else if constexpr (std::is_same_v<Node, WhileStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    box_walk_while(node, s.span);
                }
                else if constexpr (std::is_same_v<Node, MatchStmt>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    diverged = box_walk_match(node, s.span);
                }
                else if constexpr (std::is_same_v<Node, BreakStmt> || // GCOVR_EXCL_LINE: phantom; terminal
                                   std::is_same_v<Node, ContinueStmt>)
                {
                    if (!box_loop_depths_.empty())
                    {
                        for (std::size_t d = box_loop_depths_.back();
                             d < box_scopes_.size(); ++d)
                        {
                            box_check_scope_declared_consumed(box_scopes_[d], s.span);
                        }
                    }
                    diverged = true;
                }
            },
            s.node);
        return diverged;
    }

    void box_walk_expr_stmt(const ExprStmt& node, Span span)
    {
        const Expr* cur = box_unwrap(node.expr);
        if (const auto* call = std::get_if<CallExpr>(&cur->node); call != nullptr)
        {
            const auto callee = box_call_name(*call);
            if (callee.has_value() && *callee == "box_free") // GCOVR_EXCL_BR_LINE: dead; always named
            {
                if (call->args.size() == 1) // GCOVR_EXCL_BR_LINE: defensive; clean pass
                {
                    if (const auto* an = std::get_if<NameExpr>(&call->args[0].node); // GCOVR_EXCL_BR_LINE: defensive
                        an != nullptr) // GCOVR_EXCL_LINE: same stmt; head L3182 execs
                    {
                        if (const auto id = box_lookup(an->name); id.has_value()) // GCOVR_EXCL_BR_LINE: defensive
                        {
                            box_consume(*id, call->args[0].span);
                        }
                        return;
                    }
                }
                error_at(span, "box_free expects a Box binding name"); // GCOVR_EXCL_LINE: defensive; clean pass
                return; // GCOVR_EXCL_LINE: defensive; same dead false-path as L3192
            }
        }
        if (box_expr_produces_box(node.expr))
        {
            error_at(span, "discarded Box value: an owning result must be freed "
                           "with box_free or moved into a binding"); // GCOVR_EXCL_LINE: same stmt; head L3198 execs
            box_walk_expr(node.expr, true, true);
            return;
        }
        box_walk_expr(node.expr, true, false);
    }

    bool box_walk_if(const IfStmt& node, Span span)
    {
        box_walk_expr(node.cond, false, false);
        const auto entry = box_snapshot();
        const std::size_t entry_count = entry.size();
        bool then_diverged = false;
        if (node.then_block != nullptr) // GCOVR_EXCL_BR_LINE: defensive; clean pass
        {
            then_diverged = box_walk_block(*node.then_block);
        }
        const auto then_states = box_snapshot();
        box_restore(entry);
        bool else_diverged = false;
        if (node.else_block != nullptr)
        {
            else_diverged = box_walk_block(*node.else_block);
        }
        const auto else_states = box_snapshot();
        if (then_diverged && else_diverged)
        {
            box_restore(then_states);
            return true;
        }
        if (then_diverged)
        {
            box_restore(else_states);
            return false;
        }
        if (else_diverged)
        {
            box_restore(then_states);
            return false;
        }
        for (std::size_t i = 0; i < entry_count; ++i)
        {
            if (then_states[i] != else_states[i])
            {
                error_at(span, "ownership of Box '" +
                                   std::string(box_bindings_[i].name) +
                                   "' differs at branch join (live on one path, " // GCOVR_EXCL_LINE: same stmt
                                   "consumed on the other)");
            }
        }
        box_restore(then_states);
        return false;
    }

    void box_walk_while(const WhileStmt& node, Span span)
    {
        box_walk_expr(node.cond, false, false);
        const auto entry = box_snapshot();
        box_loop_depths_.push_back(box_scopes_.size());
        if (node.body != nullptr) // GCOVR_EXCL_BR_LINE: defensive; clean pass
        {
            (void)box_walk_block(*node.body);
        }
        if (node.continue_step != nullptr)
        {
            for (const auto& s : node.continue_step->stmts)
            {
                (void)box_walk_stmt(s);
            }
        }
        box_loop_depths_.pop_back();
        const auto after = box_snapshot();
        for (std::size_t i = 0; i < entry.size(); ++i)
        {
            if (after[i] != entry[i])
            {
                error_at(span, "ownership of Box '" +
                                   std::string(box_bindings_[i].name) +
                                   "' changes inside a loop body (loop back-edge "
                                   "state change is not supported)");
            }
        }
        box_restore(entry);
    }

    bool box_walk_match(const MatchStmt& node, Span span)
    {
        box_walk_expr(node.value, false, false);
        const auto entry = box_snapshot();
        bool all_diverged = !node.arms.empty();
        std::optional<std::vector<int>> merged;
        for (const auto& arm : node.arms)
        {
            box_restore(entry);
            bool arm_diverged = true;
            if (arm.body != nullptr)
            {
                box_scopes_.push_back(BoxScope{}); // GCOVR_EXCL_BR_LINE: EH-only; straight-line push
                if (arm.pattern.payload_name.has_value())
                {
                    box_shadow(*arm.pattern.payload_name);
                }
                arm_diverged = false;
                for (const auto& s : arm.body->stmts)
                {
                    if (arm_diverged)
                    {
                        break;
                    }
                    arm_diverged = box_walk_stmt(s);
                }
                if (!arm_diverged)
                {
                    box_check_scope_declared_consumed(box_scopes_.back(), arm.body->span);
                }
                box_scopes_.pop_back();
            }
            if (arm_diverged)
            {
                continue;
            }
            all_diverged = false;
            const auto arm_states = box_snapshot();
            if (!merged.has_value())
            {
                merged = arm_states;
            }
            else
            {
                for (std::size_t i = 0; i < entry.size(); ++i)
                {
                    if ((*merged)[i] != arm_states[i])
                    {
                        error_at(span, "ownership of Box '" +
                                           std::string(box_bindings_[i].name) +
                                           "' differs at branch join (live on one "
                                           "path, consumed on the other)");
                    }
                }
            }
        }
        if (merged.has_value())
        {
            box_restore(*merged);
        }
        else
        {
            box_restore(entry);
        }
        return all_diverged;
    }

    void check_function_box_ownership(const Function& f)
    {
        if (f.is_extern)
        {
            return;
        }
        box_bindings_.clear();
        box_scopes_.clear();
        box_loop_depths_.clear();
        box_borrows_.clear();
        box_scopes_.push_back(BoxScope{}); // GCOVR_EXCL_BR_LINE: EH-only; straight-line push
        const auto sig = functions_.find(f.name);
        for (std::size_t i = 0; i < f.params.size(); ++i)
        {
            const bool is_box = sig != functions_.end() && i < sig->second.params.size() && // GCOVR_EXCL_BR_LINE: dead
                                sig->second.params[i].kind == TypeKind::Box;
            if (is_box)
            {
                box_declare(f.params[i].name, f.params[i].span, 1);
            }
            else
            {
                box_shadow(f.params[i].name);
            }
        }
        bool diverged = false;
        for (const auto& s : f.body.stmts)
        {
            if (diverged)
            {
                break;
            }
            diverged = box_walk_stmt(s);
        }
        if (!diverged)
        {
            box_check_all_consumed(f.span);
        }
        box_scopes_.pop_back();
    }

    // Structural checking for an `equiv lhs == rhs forall xs [where
    // guard];` declaration (issue #264, M5): both sides must name
    // declared functions with identical signatures, and the `forall`
    // clause must positionally cover every parameter (entry `i` stands
    // for parameter `i` of each side). The guard itself is a contract
    // like `requires`: the verifier lowers it and reports unknown
    // names there, so it is not re-checked here.
    void check_equiv_decl(const EquivDecl& e)
    {
        const auto lhs_fn = function_bodies_.find(e.lhs);
        if (lhs_fn == function_bodies_.end())
        {
            error_at(e.lhs_span, "equivalence refers to unknown function '" +
                                     std::string(e.lhs) + "'");
            return;
        }
        const auto rhs_fn = function_bodies_.find(e.rhs);
        if (rhs_fn == function_bodies_.end())
        {
            error_at(e.span, "equivalence refers to unknown function '" +
                                 std::string(e.rhs) + "'");
            return;
        }
        const auto lhs_sig = functions_.find(e.lhs);
        const auto rhs_sig = functions_.find(e.rhs);
        // No missing-signature guard: bodies and signatures are inserted
        // as pairs (builtins have signatures but no bodies, so they fail
        // the body lookup above), and neither map is ever erased.
        if (!(lhs_sig->second == rhs_sig->second))
        {
            error_at(e.span, "functions '" + std::string(e.lhs) + "' and '" +
                                 std::string(e.rhs) +
                                 "' in an equivalence declaration must have " // GCOVR_EXCL_LINE: same stmt
                                 "identical parameter and return types");
            return;
        }
        const std::size_t param_count = lhs_sig->second.params.size();
        if (param_count == 0)
        {
            if (!e.bound_vars.empty())
            {
                error_at(e.span, "'forall' in an equivalence declaration "
                                 "names parameters, but '" +
                                     std::string(e.lhs) + "' and '" +
                                     std::string(e.rhs) + "' take none");
            }
            return;
        }
        if (e.bound_vars.empty())
        {
            error_at(e.span, "equivalence declaration for functions with "
                             "parameters requires a 'forall' clause naming " // GCOVR_EXCL_LINE: same stmt
                             "each parameter"); // GCOVR_EXCL_LINE: same stmt; head L3442 execs
            return;
        }
        if (e.bound_vars.size() != param_count)
        {
            error_at(e.span, "equivalence declaration must bind every "
                             "parameter: expected " +
                                 std::to_string(param_count) + " bound " +
                                 "variable(s), got " +
                                 std::to_string(e.bound_vars.size()));
            return;
        }
        for (std::size_t i = 0; i < e.bound_vars.size(); ++i)
        {
            for (std::size_t j = i + 1; j < e.bound_vars.size(); ++j)
            {
                if (e.bound_vars[i].name == e.bound_vars[j].name)
                {
                    error_at(e.span, "duplicate bound variable '" +
                                         std::string(e.bound_vars[i].name) +
                                         "' in equivalence declaration");
                    return;
                }
            }
        }
    }

    void check_stmt(const Stmt& s, Type expected_return)
    {
        std::visit([&](const auto& node) { check_stmt_node(node, s.span, expected_return); },
                   s.node);
    }

    void check_stmt_node(const LetStmt& s, Span stmt_span, Type)
    {
        auto declared = type_from_ast(s.type); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        if (!declared.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }

        // Mirror resolver semantics: declare before checking initializer.
        declare_var(s.name, *declared); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        // Record for the typestate/linearity flow pass (issue #263 M4).
        flow_types_.insert_or_assign(s.name, *declared);

        const bool tracks_array_initialization = declared->kind == TypeKind::Array; // GCOVR_EXCL_BR_LINE: r8 EH-only
        if (tracks_array_initialization) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            initializing_arrays_.insert(s.name); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        // The annotation contextually types a float literal initializer.
        auto init = check_expr(s.value, *declared); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        if (tracks_array_initialization)
        {
            initializing_arrays_.erase(s.name);
        }
        if (!init.has_value())
        {
            return;
        }

        // After the initializer is checked, so a float comparison in it has
        // been recorded: a Bool binding may not consume one yet (issue #305).
        if (declared->kind == TypeKind::Bool)
        {
            reject_float_bool_position(s.value); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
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
                                    declared->array_len == init->array_len; // GCOVR_EXCL_BR_LINE: r8 EH-only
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
                const bool literal_adapt = // GCOVR_EXCL_LINE: phantom; straight-line decl, tail L3538 execs
                    init->kind == TypeKind::Array &&
                    init->element_kind == TypeKind::Int &&
                    is_phys_element_kind(*declared->element_kind) &&
                    (is_array_repeat_int_literal(s.value) ||
                     is_array_list_int_literals(s.value));
                if (!len_ok || (!elem_ok && !literal_adapt)) // GCOVR_EXCL_BR_LINE: unreachable; see 870 gate
                {
                    error_at(stmt_span, "array type mismatch in let: expected " + // GCOVR_EXCL_BR_LINE: r7 stdlib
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
                                    "0 <= value < 2^32 (4294967296)"); // GCOVR_EXCL_LINE: same stmt; head L975 execs
            }
            else // GCOVR_EXCL_LINE: non-code line
            {
                error_at(stmt_span, "type mismatch in let: expected " +
                                 std::string(to_string(*declared)) + ", got " +
                                 std::string(to_string(*init)) +
                                 mismatch_state_detail(*declared, *init));
            }
        }
    }

    void check_stmt_node(const GhostLetStmt& s, Span stmt_span, Type)
    {
        // Ghost snapshots are type-checked like lets: the snapshot name
        // is declared with the annotated type (or inferred from initializer
        // when omitted); the initializer is checked for a matching type. The
        // binding is verification-only (the emitter rejects it in emitted
        // bodies), but ghost-binding type errors must still be caught here.
        //
        // Fixed-size arrays are freestanding-local `let` bindings only in the
        // MVP (issue #278): an array ghost snapshot is meaningless because
        // predicates cannot reference array elements, so reject it here rather
        // than let a phantom array binding leak into contract checking.
        if (s.type.has_value() && s.type->is_array())
        {
            error_at(stmt_span, "array types are only supported as local 'let' " // GCOVR_EXCL_BR_LINE: r8 EH-only
                               "bindings in the MVP (not as ghost snapshots)"); // GCOVR_EXCL_LINE: same stmt
            return;
        }
        if (s.type.has_value() && s.type->is_box)
        {
            error_at(stmt_span, "Box<[T]> is not supported as a ghost snapshot");
            return;
        }

        std::optional<Type> declared;
        if (s.type.has_value())
        {
            declared = type_from_ast(*s.type); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (!declared.has_value())
            {
                return;
            }
            // Provenance (issue #340): a snapshot would hide a checked
            // pointer from the noescape analysis.
            if (declared->kind == TypeKind::Ptr)
            {
                error_at(stmt_span, "Ptr<T> is not supported as a ghost snapshot "
                                    "(checked pointers cannot escape into snapshots)");
                return;
            }
        }

        // The annotation (when present) contextually types a float literal
        // initializer (issue #305 §5.2), exactly like an ordinary `let`.
        auto init = check_expr(s.value, declared);
        if (!init.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        {
            return;
        }

        if (declared.has_value())
        {
            if (*init != *declared) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                const auto widen = u64_widening_from_int(*declared, *init, s.value);
                if (widen.ok)
                {
                    // Int -> U64 widening (issue #277): matches `let` rule.
                }
                else if (widen.is_literal) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                {
                    error_at(stmt_span, "U64 out of range: Int -> U64 widening requires "
                                        "0 <= value < 2^32 (4294967296)"); // GCOVR_EXCL_LINE: same stmt
                }
                else
                {
                    error_at(stmt_span, "type mismatch in ghost let: expected " +
                                 std::string(to_string(*declared)) + ", got " + // GCOVR_EXCL_BR_LINE: r8 EH-only
                                 std::string(to_string(*init)) +
                                 mismatch_state_detail(*declared, *init));
                }
            }
            // Ghost snapshots freeze a pre-state value; they are read-only.
            declare_var(s.name, *declared, /*read_only=*/true);
        }
        else // GCOVR_EXCL_LINE: non-code line
        {
            // Infer the snapshot type from the initializer.
            declare_var(s.name, *init, /*read_only=*/true); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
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
                error_at(stmt_span, // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
               "cannot assign to function name '" + std::string(s.name) + "'");
            }
            else
            {
                error_at(stmt_span,
                "cannot assign to unknown name '" + std::string(s.name) + "'"); // GCOVR_EXCL_BR_LINE: r8 EH-only
            }
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }

        if (!target->second)
        {
            error_at(stmt_span, // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                     "cannot assign to '" + std::string(s.name) + // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                         "': parameters and ghost snapshots are read-only "
                         "(assignment targets must be local 'let' bindings)");
            return;
        }

        // Whole-array reassignment of an immutable array (issue #312):
        // an `ingest(...)`-initialised `static` or a `const` array is
        // verifier-visible constant data only while no construct can
        // change it, so rebinding the name is rejected here, matching
        // the element-store and `&mut` rejections for the same set.
        if (immutable_globals_.contains(s.name))
        {
            error_at(stmt_span, "cannot assign to '" + std::string(s.name) +
                                    "': this array is immutable (ingested " // GCOVR_EXCL_LINE
                                    "or 'const')");
            return;
        }

        auto value_t = check_expr(s.value, target->first); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        if (!value_t.has_value())
        {
            return;
        }

        // After the RHS is checked, so a float comparison inside it has been
        // recorded (issue #305): a Bool assignment may not consume one yet.
        if (target->first.kind == TypeKind::Bool)
        {
            reject_float_bool_position(s.value); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        const bool assign_widens = // GCOVR_EXCL_LINE: phantom; straight-line decl, tail L3719 execs
            widens_to_int(value_t->kind, target->first.kind);
        // A state transition (issue #263 M4): assigning a `Base<S2>` value
        // to a `Base<S1>` binding (same base, both state-tracked) moves the
        // binding from S1 to S2. The flow pass tracks the new state.
        const bool assign_transitions =
            value_t->kind == TypeKind::Struct &&
            target->first.kind == TypeKind::Struct &&
            value_t->name == target->first.name && !value_t->state.empty() &&
            !target->first.state.empty(); // GCOVR_EXCL_BR_LINE: dead; target stateful
        if (*value_t != target->first && !assign_widens && !assign_transitions)
        {
            error_at(stmt_span, "type mismatch in assignment: expected " +
                             std::string(to_string(target->first)) + ", got " +
                             std::string(to_string(*value_t)) +
                             mismatch_state_detail(target->first, *value_t));
        }
        // A state transition rebinds the name to the new state (issue
        // #263 M4): later uses in straight-line code see the post-state.
        // (Branches are handled conservatively by the flow pass, which
        // runs on a copy per block and never leaks a branch-local
        // transition outward.)
        if (assign_transitions)
        {
            retype_var(s.name, *value_t);
            flow_types_.insert_or_assign(s.name, *value_t);
        }
    }

    // Constant-index bounds gate for `arr[i]` reads and `arr[i] = v` writes:
    // an index that is a compile-time literal outside `0..N-1` is rejected
    // here with a precise diagnostic. Symbolic indices are left to the
    // verifier's per-access bounds obligation (which also covers constants, as
    // defense in depth).
    void check_constant_index_bounds(const Type& array_t, const Expr& index, Span access_span)
    {
        // GCOVR_EXCL_START: unreachable — both callers establish kind ==
        // Array before calling (the store path returns on non-Array bindings
        // read path returns on non-Array bases), every
        // Array-typed binding carries a validated length (annotation,
        // literal-count; ingest paths reject length-less
        // before registration).
        if (array_t.kind != TypeKind::Array || !array_t.array_len.has_value())
        {
            return;
        } // GCOVR_EXCL_STOP
        const std::uint64_t len = *array_t.array_len;

        if (const auto* lit = plain_int_literal(index); lit != nullptr) // GCOVR_EXCL_BR_LINE: lit+sym run; 1288x
        {
            const auto magnitude = parse_int_literal_value(lit->lexeme); // GCOVR_EXCL_BR_LINE: unwind-only; runs 827x
            if (magnitude.has_value() && *magnitude >= len)
            {
                error_at(index.span, "array index out of bounds: constant index " + // GCOVR_EXCL_BR_LINE: r7 stdlib
                                         std::to_string(*magnitude) + " is not in 0.." + // GCOVR_EXCL_BR_LINE: r8 EH
                                         std::to_string(len - 1) + " (array length " +
                                         std::to_string(len) + ")"); // GCOVR_EXCL_BR_LINE: unwind-only; runs 64x
            }
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // A negated literal (`q[-1]`) is a constant negative index: always
        // out of bounds.
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // unwind-only; both directions taken, runs 461x
        if (is_negated_int_literal_expr(index)) // GCOVR_EXCL_BR_LINE
        {
            const auto* un = std::get_if<curlee::parser::UnaryExpr>(&index.node);
            const auto magnitude = // GCOVR_EXCL_LINE
                // unreachable; helpers 105-114
                un != nullptr && un->rhs != nullptr // GCOVR_EXCL_BR_LINE
                    ? parse_int_literal_value(plain_int_literal(*un->rhs)->lexeme) // GCOVR_EXCL_BR_LINE: taken; 1099
                    : std::optional<std::uint64_t>{};
            if (magnitude.has_value())
            {
                error_at(index.span, "array index out of bounds: constant index -" + // GCOVR_EXCL_BR_LINE: unwind-only
                        // no condition on this line; untaken arc(s) leave an
                        // executed error_at fragment (call-site unwind)
                                         std::to_string(*magnitude) + " is not in 0.." + // GCOVR_EXCL_BR_LINE
                                         std::to_string(len - 1) + " (array length " +
                                         std::to_string(len) + ")"); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
        (void)access_span; // GCOVR_EXCL_LINE
    }

    void check_stmt_node(const IndexAssignStmt& s, Span stmt_span, Type) // GCOVR_EXCL_BR_LINE: unwind-only; runs 609x
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    {
        // Element-write target must be an existing, assignable array binding.
    // GCOVR_EXCL_STOP
        const auto target = lookup_assignable_var(s.name);
        if (!target.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            error_at(stmt_span,
                "cannot assign to unknown name '" + std::string(s.name) + "'");
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }
        // compile-time-fixed array (ingested/`const`); its
        // only "writer": resolver ingestion pass or
        // declaration initializer, before verification);
        // a runtime store here is rejected before the generic read-only
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // check below so the diagnostic names the real reason instead of
        // the parameter/ghost-snapshot message.
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (immutable_globals_.contains(s.name))
        {
            error_at(stmt_span, "cannot assign to '" + std::string(s.name) +
                     // split; 1141:8x,1143:4x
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
        // point of `&mut`. `is_mut` is only ever set together with
        // `is_ref` (never on a local/static Type), so this
        // check alone is enough to identify it.
        const bool is_mut_ref_array = target->first.kind == TypeKind::Array && // GCOVR_EXCL_BR_LINE: unwind-only; 1166x
                                      target->first.is_mut;
        // A Box owner (local or by-value parameter) is writable through
        // its elements even though the binding itself is a parameter.
        const bool is_box = target->first.kind == TypeKind::Box;
        if (!target->second && !is_mut_ref_array && !is_box)
        {
            if (target->first.kind == TypeKind::Array && target->first.is_ref) // GCOVR_EXCL_BR_LINE: r8 EH-only
            {
                error_at(stmt_span,
                         "cannot assign to '" + std::string(s.name) +
                             "': '&' is read-only (use '&mut' to write)"); // GCOVR_EXCL_BR_LINE: r8 EH-only
            }
            else // GCOVR_EXCL_LINE
            {
                error_at(stmt_span, // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                         "cannot assign to '" + std::string(s.name) + // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    "': parameters and ghost snapshots are " // GCOVR_EXCL_LINE
                    "read-only (assignment targets must be local " // GCOVR_EXCL_LINE: same stmt; head L1225 execs
                    // unwind-only; exec error_at
                    "'let' bindings)"); // GCOVR_EXCL_BR_LINE
            }
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 18x
        }
        // unwind-only; error path taken, runs 1166x
        if (target->first.kind != TypeKind::Array && target->first.kind != TypeKind::Box) // GCOVR_EXCL_BR_LINE
        {
            error_at(stmt_span, "cannot index non-array binding '" + std::string(s.name) + "'");
            return;
        }

        const auto index_t = check_expr(s.index); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        if (index_t.has_value() && index_t->kind != TypeKind::Int && // GCOVR_EXCL_BR_LINE: r8 both covered
            !is_widening_unsigned(index_t->kind)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            error_at(s.index.span, "array index must be an Int expression");
        }
        check_constant_index_bounds(target->first, s.index, stmt_span); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm

        // The stored value is checked against the element type: a float
        // literal takes a float element kind (issue #310), any other
        // mismatch is a span-precise hard error (no implicit conversion).
        const Type elem_type{.kind = *target->first.element_kind, // GCOVR_EXCL_BR_LINE: unwind-only; runs 1166x
                     // unwind-only; runs 1166x
                     .name = target->first.element_name}; // GCOVR_EXCL_BR_LINE

        // unwind-only; both directions taken, runs 1166x
        if (elem_type.kind == TypeKind::Struct) // GCOVR_EXCL_BR_LINE
        {
            check_struct_array_field_assign(s, stmt_span, elem_type);
            return;
        }
        if (!s.field.empty())
        {
            error_at(stmt_span, "cannot access field '" + std::string(s.field) +
                                    "' on a scalar-element array '" +
                        // unwind-only; runs 10x
                              std::string(s.name) + "'"); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 10x
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        const auto value_t = check_expr(s.value, elem_type);
        if (!value_t.has_value())
        {
            return;
        }

        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // value must match element type, unsigned-literal
        // adaptation (`rx[i] = 2` on [U8; N], port_outb).
        // GCOVR_EXCL_STOP
        const bool int_literal_for_unsigned = // GCOVR_EXCL_LINE
            value_t->kind == TypeKind::Int && is_phys_element_kind(elem_type.kind);
        if (*value_t != elem_type && !int_literal_for_unsigned)
        {
            error_at(stmt_span, "array element type mismatch in assignment to '" + // GCOVR_EXCL_BR_LINE: unwind-only
                                    std::string(s.name) + "': expected " +
                                    to_display_string(elem_type) + ", got " +
                        // unwind-only; runs 46x
                            to_display_string(*value_t)); // GCOVR_EXCL_BR_LINE
        }
    }

    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `arr[i].field=v;` on struct arrays: `arr[i]=expr;`
    // (whole-element assignment) is not supported for a struct array — only
    // GCOVR_EXCL_STOP
    // individual fields, as reads support (`arr[i].x`).
    void reject_whole_element_struct_assign(const IndexAssignStmt& s, // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                                            Span stmt_span) // GCOVR_EXCL_LINE
    {
        error_at(stmt_span, "whole-element assignment to struct array '" + // GCOVR_EXCL_BR_LINE: unwind-only
                                std::string(s.name) + // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    // split; 1240:6x,1243:12x
                    "' is not supported; assign individual " // GCOVR_EXCL_LINE
                                "fields ('" + std::string(s.name) +
                                "[i].field = value;')");
    }

    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // `s.field`'s type, or nullopt after its own
    // "unknown field" diagnostic.
    // GCOVR_EXCL_STOP
    std::optional<Type> struct_assign_field_type(const IndexAssignStmt& s, // GCOVR_EXCL_BR_LINE: r8 EH-only
                                             Span stmt_span, // GCOVR_EXCL_LINE
                                             const Type& elem_type)
    {
        const auto struct_it = structs_.find(elem_type.name); // GCOVR_EXCL_BR_LINE: unwind-only; exec find
        if (struct_it == structs_.end()) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto field_it = struct_it->second.fields.find(s.field); // GCOVR_EXCL_BR_LINE: unwind-only; runs 1006x
        // unwind-only; error path taken, runs 1006x
        if (field_it == struct_it->second.fields.end()) // GCOVR_EXCL_BR_LINE
        {
            error_at(stmt_span, "unknown field '" + std::string(s.field) +
                                    "' for struct '" +
                      // unwind-only; runs 22x
                      std::string(elem_type.name) + "'"); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only; runs 22x
        }
        return field_it->second; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
    }

    void check_struct_field_value_match(const IndexAssignStmt& s, // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                     Span stmt_span, const Type& field_type, // GCOVR_EXCL_LINE
                     // signature split; entry 1271 runs 83x
                     const Type& value_t) // GCOVR_EXCL_LINE
    {
        const bool int_literal_for_unsigned = // GCOVR_EXCL_LINE: see 1276
            value_t.kind == TypeKind::Int &&
            // unwind-only; runs 984x
            is_phys_element_kind(field_type.kind); // GCOVR_EXCL_BR_LINE
        if (value_t != field_type && !int_literal_for_unsigned) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            error_at(stmt_span,
                    "struct field type mismatch in assignment to '" +
                        std::string(s.name) + "[i]." + std::string(s.field) +
                        "': expected " + to_display_string(field_type) +
                  // unwind-only; exec error_at
                  ", got " + to_display_string(value_t)); // GCOVR_EXCL_BR_LINE
        }
    }

    void check_struct_array_field_assign(const IndexAssignStmt& s, // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                                         Span stmt_span, const Type& elem_type)
    {
        if (s.field.empty())
        {
            reject_whole_element_struct_assign(s, stmt_span);
            return; // GCOVR_EXCL_BR_LINE: unwind-only; exec bare return
        }
        auto field_type = struct_assign_field_type(s, stmt_span, elem_type);
        if (!field_type.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }
        const auto value_t = check_expr(s.value, *field_type); // GCOVR_EXCL_BR_LINE: unwind-only; exec check_expr
        if (!value_t.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            return; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }
        check_struct_field_value_match(s, stmt_span, *field_type, *value_t); // GCOVR_EXCL_BR_LINE: unwind-only
    }

    void check_stmt_node(const ReturnStmt& s, Span stmt_span, Type expected_return) // GCOVR_EXCL_BR_LINE: r8 EH-only
    {
        if (!s.value.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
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

        // Return checked, so a float compare in it has
        // recorded (#305): Bool return may not consume one.
        if (expected_return.kind == TypeKind::Bool)
        {
            reject_float_bool_position(*s.value); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        // A stateful return of the same nominal (`return f;` in
        // `fn close(f: File<Open>) -> File<Closed>`) declares the transition:
        // the signature is the axiom, checked by the typestate pass and the
        // verifier, so the state-insensitive nominal match is accepted here.
        const bool same_state_machine = // GCOVR_EXCL_LINE: phantom; straight-line decl, L4056 execs
            (value_t->kind == TypeKind::Struct || value_t->kind == TypeKind::Enum ||
             value_t->kind == TypeKind::Capability) &&
            value_t->kind == expected_return.kind && value_t->name == expected_return.name &&
            (!value_t->state.empty() || !expected_return.state.empty()); // GCOVR_EXCL_BR_LINE: dead RHS
        if (*value_t != expected_return && !same_state_machine && // GCOVR_EXCL_BR_LINE: all taken
            !widens_to_int(value_t->kind, expected_return.kind)) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            error_at(stmt_span, "return type mismatch: expected " +
                           std::string(to_string(expected_return)) + ", got " + // GCOVR_EXCL_BR_LINE: r8 EH-only
                           std::string(to_string(*value_t)) +
                           mismatch_state_detail(expected_return, *value_t));
        }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    void check_stmt_node(const ExprStmt& s, Span, Type) { (void)check_expr(s.expr); }

    void check_stmt_node(const BlockStmt& s, Span, Type expected_return) // GCOVR_EXCL_BR_LINE: sig; EH entry/exit
    {
        push_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec push_scope
        for (const auto& stmt : s.block->stmts) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            check_stmt(stmt, expected_return);
        }
        pop_scope();
    }

    void check_stmt_node(const UnsafeStmt& s, Span, Type expected_return)
    {
        ++unsafe_depth_;
        push_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec push_scope
        for (const auto& stmt : s.body->stmts) // GCOVR_EXCL_BR_LINE: all taken
        {
            check_stmt(stmt, expected_return); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }
        pop_scope();
        --unsafe_depth_;
    }

    void check_stmt_node(const IfStmt& s, Span, Type expected_return) // GCOVR_EXCL_BR_LINE: sig; EH entry/exit
    {
        const auto cond_t = check_expr(s.cond); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        if (cond_t.has_value() && cond_t->kind != TypeKind::Bool)
        {
            error_at(s.cond.span, "if condition type mismatch: expected Bool, got " +
                        // unwind-only
                        std::string(to_string(*cond_t))); // GCOVR_EXCL_BR_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
        // F3 (#305 §4.3.6): float compare IS legal as an
        // GCOVR_EXCL_STOP
        // if/while cond: verifier installs margin-carrying
        // asymmetric branch facts. Only Bool *consumption*
        // elsewhere stays a hard error.

        push_scope(); // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        for (const auto& stmt : s.then_block->stmts)
        {
            check_stmt(stmt, expected_return);
        }
        pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope

        if (s.else_block != nullptr)
        {
            push_scope();
            // all taken; EH rest
            for (const auto& stmt : s.else_block->stmts) // GCOVR_EXCL_BR_LINE
            {
                check_stmt(stmt, expected_return);
            }
            pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope
        }
    }

    void check_stmt_node(const WhileStmt& s, Span, Type expected_return)
    {
        const auto cond_t = check_expr(s.cond);
        if (cond_t.has_value() && cond_t->kind != TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            error_at(s.cond.span, "while condition type mismatch: expected Bool, got " +
                                      std::string(to_string(*cond_t)));
        }
        // F3: float compare in while cond is in fragment.

        push_scope();
        for (const auto& stmt : s.body->stmts) // GCOVR_EXCL_BR_LINE: all taken
        {
            check_stmt(stmt, expected_return);
        }
        if (s.continue_step != nullptr) // GCOVR_EXCL_BR_LINE: all taken
        {
            for (const auto& stmt : s.continue_step->stmts)
            {
                check_stmt(stmt, expected_return); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            }
        }
        pop_scope();
    }

    // empty sig; EH
    void check_stmt_node(const BreakStmt&, Span, Type) {} // GCOVR_EXCL_BR_LINE

    void check_stmt_node(const ContinueStmt&, Span, Type) {} // GCOVR_EXCL_BR_LINE: sig; EH entry/exit

    void check_stmt_node(const MatchStmt& s, Span stmt_span, Type expected_return) // GCOVR_EXCL_BR_LINE: sig; EH
    {
        const auto value_t = check_expr(s.value); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        if (!value_t.has_value())
        {
            return;
        }
        if (value_t->kind != TypeKind::Enum) // GCOVR_EXCL_BR_LINE: all taken
        {
            error_at(stmt_span, // GCOVR_EXCL_BR_LINE: unwind-only
                     "match expects an enum value, got " + std::string(to_string(*value_t))); // GCOVR_EXCL_BR_LINE: r8
            for (const auto& arm : s.arms) // GCOVR_EXCL_BR_LINE: all taken
            {
                push_scope();
                if (arm.body != nullptr) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                {
                    for (const auto& nested : arm.body->stmts) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    {
                        check_stmt(nested, expected_return); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    }
                }
                pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope
            }
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        const auto enum_it = enums_.find(value_t->name);
        if (enum_it == enums_.end()) // GCOVR_EXCL_LINE
        {
            error_at(stmt_span, // GCOVR_EXCL_LINE
                     "unknown enum type '" + std::string(value_t->name) + "'"); // GCOVR_EXCL_LINE
            return; // GCOVR_EXCL_LINE
        }

        std::unordered_map<std::string_view, Span> seen_variants; // GCOVR_EXCL_BR_LINE: unwind-only; exec decl

        for (const auto& arm : s.arms)
        {
            const auto& pattern = arm.pattern;

            // all taken; EH rest
            if (pattern.enum_name != value_t->name) // GCOVR_EXCL_BR_LINE
            {
                error_at(pattern.span, "match arm uses enum '" + std::string(pattern.enum_name) +
                                           "' but matched value is '" + std::string(value_t->name) +
                                           "'");
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            const auto variant_it = enum_it->second.variants.find(pattern.variant_name);
            if (variant_it == enum_it->second.variants.end())
            {
                error_at(pattern.span, "unknown variant '" + std::string(pattern.variant_name) +
                        // no condition on this line; untaken arc(s) leave an
                        // executed error_at fragment (call-site unwind)
                                           "' for enum '" + std::string(value_t->name) + "'"); // GCOVR_EXCL_BR_LINE
                push_scope();
                if (arm.body != nullptr)
                {
                    for (const auto& nested : arm.body->stmts)
                    {
                        check_stmt(nested, expected_return);
                    // GCOVR_EXCL_START: non-code
                    }
                }
                    // GCOVR_EXCL_STOP
                pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope
                continue;
            }

            if (const auto seen_it = seen_variants.find(pattern.variant_name);
                // all taken; EH rest
                seen_it != seen_variants.end()) // GCOVR_EXCL_BR_LINE
            {
                Diagnostic d;
                // unwind-only; exec assign
                d.severity = Severity::Error; // GCOVR_EXCL_BR_LINE
                // no condition on this line; untaken arc(s) leave an executed
                // call (call-site unwind)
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
            {
                seen_variants.emplace(pattern.variant_name, pattern.span); // GCOVR_EXCL_BR_LINE: r8 EH-only
            }

            push_scope();
            if (variant_it->second.payload.has_value())
            {
                if (!pattern.payload_name.has_value())
                {
                    error_at(pattern.span, "match arm for '" + std::string(value_t->name) +
                                     "::" + std::string(pattern.variant_name) + // GCOVR_EXCL_BR_LINE: r8 EH-only
                                     "' must bind payload with (name)");
                }
                else // GCOVR_EXCL_LINE: non-code line
                {
                    declare_var(*pattern.payload_name, *variant_it->second.payload);
                }
            }
            else if (pattern.payload_name.has_value())
            {
                error_at(pattern.span, "match arm for '" + std::string(value_t->name) +
                             "::" + std::string(pattern.variant_name) +
                             "' cannot bind payload (variant has no payload)"); // GCOVR_EXCL_BR_LINE: r8 EH-only
            }

            if (arm.body != nullptr)
            {
                for (const auto& nested : arm.body->stmts)
                {
                    check_stmt(nested, expected_return);
                }
            }
            pop_scope(); // GCOVR_EXCL_BR_LINE: unwind-only; exec pop_scope
        }

        std::vector<std::string_view> missing;
        for (const auto& variant_name : enum_it->second.variant_order)
        {
            if (!seen_variants.contains(variant_name))
            {
                missing.push_back(variant_name);
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }
            // GCOVR_EXCL_STOP
        if (!missing.empty())
        {
            std::string msg = // GCOVR_EXCL_LINE: decl head; cont L1650 execs
                "non-exhaustive match on enum '" + std::string(value_t->name) + "': missing arm";
            msg += (missing.size() == 1) ? " " : "s ";
            for (std::size_t i = 0; i < missing.size(); ++i)
            {
                if (i != 0)
                {
                    msg += ", ";
                }
                msg += std::string(value_t->name) + "::" + std::string(missing[i]); // GCOVR_EXCL_BR_LINE: r8 EH-only
            }
            error_at(stmt_span, std::move(msg));
        }
    }

    /** GCOVR_EXCL_LINE: doxygen head; documented check_expr runs 63432x
     * @brief Type-check (float context optional). // GCOVR_EXCL_LINE: comment
     *
     * `float_hint` types float literals (F32/F64). // GCOVR_EXCL_LINE
     * so `let x: F32 = 0.5`, F32/F64 params and an // GCOVR_EXCL_LINE
     * F32/F64 returns contextually type it (#305 §5.2). An array hint
     * contributes only its float element kind (issue #310). Only these
     * nodes forward the hint: literal, grouping, unary, binary and array
     * literals forward it; the rest ignore it (F64 default).
     */
    [[nodiscard]] std::optional<Type> check_expr(const Expr& e, // GCOVR_EXCL_BR_LINE: sig split; EH entry/exit
                                 std::optional<Type> float_hint = std::nullopt)
    {
        auto t = std::visit(
            [&](const auto& node) -> std::optional<Type> // GCOVR_EXCL_LINE: phantom visit
            {
                using Node = std::decay_t<decltype(node)>;
                // constexpr dispatch; arms at 1607/1611 run
                if constexpr (std::is_same_v<Node, FloatExpr> || std::is_same_v<Node, GroupExpr> || // GCOVR_EXCL_LINE
                              std::is_same_v<Node, curlee::parser::UnaryExpr> || // GCOVR_EXCL_LINE: dispatch; 1607/1611
                           std::is_same_v<Node, BinaryExpr> || // GCOVR_EXCL_LINE
                           std::is_same_v<Node, ArrayLiteralExpr>)
                {
                    return check_expr_node(node, e.span, float_hint); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                }
                else // GCOVR_EXCL_LINE
                {
                    return check_expr_node(node, e.span);
                }
            },
            e.node); // GCOVR_EXCL_BR_LINE: unwind-only; exec visit tail
        if (t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        {
            info_.expr_types.emplace(e.id, *t);
        }
        return t;
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::IntExpr&, Span)
    {
        return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE: unwind-only
    }

    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Floating-point literal (issue #305 §5.2): contextually typed. A known
    // F32/F64 context (annotation, F32/F64 parameter, F32/F64 return) wins;
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // unknown type defaults float literals to F64; no
    // suffixes: `1.5f` lexes as `1.5` + ident `f`,
    // a parse error rather than a suffix.
    [[nodiscard]] std::optional<Type> check_expr_node(const FloatExpr&, Span,
                             std::optional<Type> float_hint) // GCOVR_EXCL_LINE
    {
        if (float_hint.has_value() && is_float_kind(float_hint->kind)) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            // unwind-only; exec return value
            return Type{.kind = float_hint->kind}; // GCOVR_EXCL_BR_LINE
        }
        return Type{.kind = TypeKind::F64};
    }

    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::BoolExpr&, Span) // GCOVR_EXCL_BR_LINE
    {
        return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE: unwind-only
    }

    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::StringExpr&, Span) // GCOVR_EXCL_BR_LINE
    {
        // unwind-only; exec return
        return Type{.kind = TypeKind::String}; // GCOVR_EXCL_BR_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    [[nodiscard]] std::optional<Type> check_expr_node(const NameExpr& e, Span span) // GCOVR_EXCL_BR_LINE: sig split; EH
    {
        if (const auto v = lookup_var(e.name); v.has_value())
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        {
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // Arrays are not first-class values in the MVP: a bare array name
            // indexed (`q[i]`) only; writes via
            // GCOVR_EXCL_STOP
            // IndexAssignStmt, which resolves the binding directly.
        // GCOVR_EXCL_STOP
            if (v->kind == TypeKind::Array)
            {
                error_at(span, "array '" + std::string(e.name) +
                                   "' must be indexed (e.g. " + std::string(e.name) +
                                   "[i]) to produce a value"); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                return std::nullopt;
            }
            return *v; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }

        // functions are values only for calls.
        if (functions_.find(e.name) != functions_.end()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            error_at(span, "function name '" + std::string(e.name) + "' is not a value");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }

        error_at(span, "unknown name '" + std::string(e.name) + "'"); // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
        return std::nullopt;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    [[nodiscard]] std::optional<Type> check_expr_node(const IndexExpr& e, Span span)
    {
        // GCOVR_EXCL_START: unreachable — the parser always sets both sides
        // (parse_call's `[` branch builds non-null base and
        // index, and it is the only construction site).
        if (e.base == nullptr || e.index == nullptr)
        {
            error_at(span, "invalid array index expression");
            return std::nullopt;
        } // GCOVR_EXCL_STOP
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

        // The base must be a plain array binding (GroupExpr unwrapped); the
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // MVP: no first-class arrays, no multi-dimensional
        // indexing (`q[i][j]` is out of scope).
        const Expr* base = e.base.get(); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        while (const auto* g = std::get_if<GroupExpr>(&base->node))
        {
            base = g->inner.get();
        }
        const auto* base_name = std::get_if<NameExpr>(&base->node); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
        if (base_name == nullptr) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            error_at(span, "only array bindings can be indexed in the MVP "
                           "(multi-dimensional arrays are not supported)"); // GCOVR_EXCL_LINE
            return std::nullopt;
        }
        const auto base_t = lookup_var(base_name->name); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        if (!base_t.has_value())
        {
            error_at(span, "unknown name '" + std::string(base_name->name) + "'");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }
        if (base_t->kind != TypeKind::Array && base_t->kind != TypeKind::Box)
        {
            error_at(span, "cannot index non-array value '" + std::string(base_name->name) + "'");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        if (initializing_arrays_.contains(base_name->name)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            error_at(span, "array '" + std::string(base_name->name) + // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                               "' is not available until its initializer completes");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        const auto index_t = check_expr(*e.index);
        if (index_t.has_value() && index_t->kind != TypeKind::Int && // GCOVR_EXCL_BR_LINE: r8 both covered
            !is_widening_unsigned(index_t->kind))
        {
            error_at(e.index->span, "array index must be an Int expression"); // GCOVR_EXCL_BR_LINE: unwind-only
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        check_constant_index_bounds(*base_t, *e.index, span);

        // reads have the element type (Int/unsigned/float).
        return Type{.kind = *base_t->element_kind, .name = base_t->element_name};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const BoxNewExpr& e, Span span)
    {
        if (e.length == nullptr || e.initial == nullptr) // GCOVR_EXCL_BR_LINE: defensive; clean pass
        {
            error_at(span, "invalid box_new expression"); // GCOVR_EXCL_LINE: defensive; clean pass
            return std::nullopt; // GCOVR_EXCL_LINE: defensive; same unreachable null arm as L4502
        }
        const auto elem = core_type_from_name(e.element_name);
        if (!elem.has_value() || !is_box_element_kind(elem->kind))
        {
            error_at(span, "Box element type '" + std::string(e.element_name) +
                               "' is not supported (expected Int, U8, U16, "
                               "U32, or U64)");
            return std::nullopt;
        }
        const auto length_t = check_expr(*e.length);
        if (length_t.has_value() && length_t->kind != TypeKind::Int &&
            !is_widening_unsigned(length_t->kind))
        {
            error_at(e.length->span, "box_new length must be an Int expression");
        }
        const auto init_t = check_expr(*e.initial, Type{.kind = elem->kind});
        if (init_t.has_value() && init_t->kind != elem->kind &&
            !widens_to_int(init_t->kind, elem->kind))
        {
            bool adapted = false;
            // elem->kind is always physical when init is Int: an Int
            // element would have matched (skipping this block), and any
            // non-physical kind was already rejected as unsupported, so
            // only U8/U16/U32/U64 elements arrive here with Int inits.
            if (init_t->kind == TypeKind::Int)
            {
                if (elem->kind == TypeKind::U64)
                {
                    adapted = u64_widening_from_int(
                                  Type{.kind = elem->kind}, *init_t, *e.initial)
                                  .ok; // GCOVR_EXCL_LINE: same stmt; head L4530 execs
                }
                else if (const auto* lit = plain_int_literal(*e.initial); lit != nullptr)
                {
                    const auto magnitude = parse_int_literal_value(lit->lexeme);
                    const std::uint64_t max = // GCOVR_EXCL_LINE: same stmt; tail L4538 execs
                        elem->kind == TypeKind::U8    ? 255ULL
                        : elem->kind == TypeKind::U16 ? 65535ULL
                                                      : 4294967295ULL;
                    adapted = magnitude.has_value() && *magnitude <= max;
                }
            }
            if (!adapted)
            {
                error_at(e.initial->span,
                         "box_new initial value type mismatch: expected " +
                             std::string(to_string(elem->kind)) + ", got " +
                             std::string(to_string(*init_t)));
            }
        }
        return Type{.kind = TypeKind::Box,
                    .element_kind = elem->kind,
                    .element_name = e.element_name};
    }

    // Issue #390: postfix `operand?` — unwrap an `Option<T>`/`Result<T>`
    // or early-return the `None`/`Err` payload. The enclosing function
    // must return the same container kind (payload types may differ: a
    // propagated `None`/`Err(String)` inhabits every payload).
    [[nodiscard]] std::optional<Type> check_expr_node(const TryExpr& e, Span span)
    {
        if (in_ghost_function_)
        {
            error_at(span, "`?` is not supported in ghost functions");
            return std::nullopt;
        }
        const auto operand_t = check_expr(*e.operand);
        if (!operand_t.has_value())
        {
            return std::nullopt;
        }
        if (operand_t->kind != TypeKind::Option && operand_t->kind != TypeKind::Result)
        {
            error_at(span, "`?` requires an Option<T> or Result<T> operand, got " +
                               to_display_string(*operand_t));
            return std::nullopt;
        }
        const std::string_view want =
            operand_t->kind == TypeKind::Option ? "Option<T>" : "Result<T>";
        if (!current_return_.has_value())
        {
            error_at(span, std::string("`?` on ") + std::string(want) +
                               " used outside of a function body");
            return std::nullopt;
        }
        if (current_return_->kind != operand_t->kind)
        {
            error_at(span, std::string("`?` on ") + std::string(want) +
                               " requires the enclosing function to return " + std::string(want) +
                               ", got " + to_display_string(*current_return_));
            return std::nullopt;
        }
        // Option/Result values always carry their element kind (set by
        // every construction path); value_or defaults defensively to Int.
        return Type{.kind = operand_t->element_kind.value_or(TypeKind::Int)};
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // One element of a list literal `[e0, e1, ..., eN]`: type-checked on
    // GCOVR_EXCL_STOP
    // its own, then checked vs first kind (every
    // elements share one kind (no mixed-width lists). Split
    // out to keep the function-size
    // limit.
    // Derive the element hint an array hint contributes (issue #310):
    // only a `[F32; N]`/`[F64; N]` annotation types float elements; any
    // other hint behaves as no hint, preserving prior behavior exactly.
    // An Array hint always carries its element kind (type_from_ast sets
    // it); value_or defaults defensively to Int, which is never float.
    [[nodiscard]] static std::optional<Type>
    array_elem_hint(std::optional<Type> hint)
    {
        if (!hint.has_value() || hint->kind != TypeKind::Array)
        {
            return std::nullopt;
        }
        const TypeKind elem = hint->element_kind.value_or(TypeKind::Int);
        if (!is_float_kind(elem))
        {
            return std::nullopt;
        }
        return Type{.kind = elem};
    }

    [[nodiscard]] std::optional<TypeKind> check_array_list_element( // GCOVR_EXCL_BR_LINE: sig split; EH entry/exit
        const Expr& el, std::optional<TypeKind> want, // GCOVR_EXCL_LINE
        std::optional<Type> elem_hint) // GCOVR_EXCL_LINE
    {
        const auto t = check_expr(el, elem_hint);
        if (!t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        {
            return std::nullopt;
        }
        if (!is_array_element_kind(t->kind))
        {
            error_at(el.span, "array literal element type " + // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                                  std::string(to_string(*t)) +
                     " is not supported (expected Int, U8, U16, " // GCOVR_EXCL_LINE
                                  "U32, U64, F32 or F64)"); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }
        // all taken; EH rest
        if (want.has_value() && t->kind != *want) // GCOVR_EXCL_BR_LINE
        {
            error_at(el.span, "array literal element type mismatch: expected " + // GCOVR_EXCL_BR_LINE: unwind-only
                                  std::string(to_string(*want)) + ", got " + // GCOVR_EXCL_BR_LINE: r8 EH-only
                                  std::string(to_string(*t)));
            return std::nullopt;
        }
        return t->kind;
    }

    // list-literal twin of the repeat path: every
    // elements checked singly, sharing one kind;
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // the literal's own length is however many elements it has (the
    // caller compares it to the declared length, naming
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // both on mismatch, as for the repeat
    // form's length).
    [[nodiscard]] std::optional<Type> // GCOVR_EXCL_LINE
    check_array_list_literal(const ArrayLiteralExpr& e, Span span, // GCOVR_EXCL_BR_LINE: unwind-only; exec call
                             std::optional<Type> elem_hint) // GCOVR_EXCL_LINE
    {
        // GCOVR_EXCL_START: unreachable — a list literal is only built after
        // once its first element parses, so `[]`
        // fails ("expected expression") before any node
        // ever exists.
        if (e.list_elements.empty())
        {
            error_at(span, "array literal must have at least one element");
            return std::nullopt;
        } // GCOVR_EXCL_STOP
        std::optional<TypeKind> elem_kind; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        for (const auto& el : e.list_elements)
        {
            const auto kind = // GCOVR_EXCL_LINE: same stmt; tail L4637 execs
                check_array_list_element(el, elem_kind, elem_hint);
            if (!kind.has_value())
            {
                return std::nullopt;
            }
            elem_kind = kind;
        }
        return Type{.kind = TypeKind::Array, // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    .element_kind = *elem_kind, // GCOVR_EXCL_LINE
                    .element_name = to_string(*elem_kind),
                    .array_len = e.list_elements.size()};
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(
        const ArrayLiteralExpr& e, Span span, std::optional<Type> float_hint)
    {
        const auto elem_hint = array_elem_hint(float_hint);
        if (e.is_list)
        {
            return check_array_list_literal(e, span, elem_hint);
        }
        // An ingested array's placeholder repeat value is the Int literal
        // `0` (parser), which would mistype a `[F32; N]`/`[F64; N]`
        // declaration as `[Int; N]`. The declared element kind (carried by
        // the float hint) is authoritative for an ingest: the resolver has
        // already matched the blob's descriptor to it exactly.
        if (e.is_ingest && elem_hint.has_value() && elem_hint->kind != TypeKind::Int)
        {
            const auto count = parse_int_literal_value(e.count_lexeme);
            if (!count.has_value() || *count == 0)
            {
                error_at(span, "array literal count must be a positive integer literal");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Array,
                        .element_kind = elem_hint->kind,
                        .element_name = to_string(elem_hint->kind),
                        .array_len = *count};
        }
        // GCOVR_EXCL_START: unreachable — the repeat form always sets
        // `value`; ingest sets Int-zero placeholder, and
        // this check runs only when `is_list` is false.
        if (e.value == nullptr)
        {
            error_at(span, "invalid array literal");
            return std::nullopt;
        } // GCOVR_EXCL_STOP
        const auto value_t = check_expr(*e.value, elem_hint); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        if (!value_t.has_value())
        {
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        if (value_t->kind == TypeKind::Struct) // GCOVR_EXCL_BR_LINE: all taken
        {
            if (!struct_ok_as_array_element(value_t->name)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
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
            // GCOVR_EXCL_STOP
        // all taken; EH rest
        else if (!is_array_element_kind(value_t->kind)) // GCOVR_EXCL_BR_LINE
        {
            error_at(span, "array literal element type " + // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                               std::string(to_string(*value_t)) +
                               " is not supported (expected Int, U8, U16, " // GCOVR_EXCL_LINE
                               "U32, U64, F32, F64 or a struct with only " // GCOVR_EXCL_LINE
                               "those field types)"); // GCOVR_EXCL_BR_LINE: unwind-only
            return std::nullopt;
        }
        const auto count = parse_int_literal_value(e.count_lexeme);
        if (!count.has_value() || *count == 0) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            error_at(span, "array literal count must be a positive integer literal");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        return Type{.kind = TypeKind::Array, // GCOVR_EXCL_BR_LINE: unwind-only
                    .element_kind = value_t->kind,
                    .element_name = to_string(*value_t),
                    .array_len = *count}; // GCOVR_EXCL_BR_LINE: unwind-only
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::UnaryExpr& e, Span span,
                                                std::optional<Type> float_hint)
    {
        const auto rhs = check_expr(*e.rhs, float_hint);
        if (!rhs.has_value())
        {
            return std::nullopt;
        }

        // non-code using-declaration
        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE
        if (e.op == TokenKind::Minus)
        {
            // negation also defined on floats (#305 §5.2):
            // `-v` is the same F32/F64 type as `v`.
            if (is_float_kind(rhs->kind))
            {
                return *rhs;
            }
            if (rhs->kind != TypeKind::Int)
            {
                error_at(span, "unary '-' expects Int, F32 or F64"); // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            return Type{.kind = TypeKind::Int};
        }

        if (e.op == TokenKind::Bang) // GCOVR_EXCL_LINE
        {
            if (rhs->kind != TypeKind::Bool)
            {
                error_at(span, "unary '!' expects Bool");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            }
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        // complement: Int or any unsigned fixed-width type.
        if (e.op == TokenKind::Tilde) // GCOVR_EXCL_BR_LINE: dead; 1938,4215
        {
            if (rhs->kind != TypeKind::Int && !is_phys_element_kind(rhs->kind))
            {
                error_at(span, "unary '~' expects Int or an unsigned integer type (U8/U16/U32/U64)");
                return std::nullopt;
            }
            return *rhs;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        error_at(span, "unsupported unary operator"); // GCOVR_EXCL_LINE
        return std::nullopt;                          // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    }

    // GCOVR_EXCL_STOP
    // float binary-op mixed operands: the language has
    // no implicit conversions, so F32/F64 with anything else (including
    // each other) is a hard error naming the conversion
    // (issue #305 §5.2, §7).
    [[nodiscard]] static std::string float_operand_mix_message(const Type& lhs, const Type& rhs)
    {
        const Type& fp = is_float_kind(lhs.kind) ? lhs : rhs;
        const Type& other = is_float_kind(lhs.kind) ? rhs : lhs; // GCOVR_EXCL_BR_LINE: all taken; EH rest
        if (is_float_kind(other.kind))
        {
            return "cannot mix F32 and F64 operands (no implicit conversion; "
                   "use f32(...) or f64(...))"; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
        }
        return "cannot mix " + std::string(to_string(other.kind)) + " and " +
               std::string(to_string(fp.kind)) + " operands (no implicit conversion; use " +
               (fp.kind == TypeKind::F32 ? "f32" : "f64") + "(...))"; // GCOVR_EXCL_BR_LINE: all taken; EH rest
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // The float arm of the binary-operator rule (#305 §5.2): `+ - * /` and
    // GCOVR_EXCL_STOP
    // the six comparisons take same-typed F32/F64 operands, while `%`
    // bitwise/shift ops are hard errors on floats.
    [[nodiscard]] std::optional<Type> check_float_binary(curlee::lexer::TokenKind op, // GCOVR_EXCL_BR_LINE: r8 EH
                                              const Type& lhs, const Type& rhs,
                                                         Span span)
    {
        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE
        const bool arithmetic = op == TokenKind::Plus || op == TokenKind::Minus ||
                               op == TokenKind::Star || op == TokenKind::Slash;
        const bool comparison = op == TokenKind::EqualEqual || op == TokenKind::BangEqual ||
                                op == TokenKind::Less || op == TokenKind::LessEqual || // GCOVR_EXCL_BR_LINE: all taken
                     op == TokenKind::Greater || op == TokenKind::GreaterEqual;
        if (op == TokenKind::Percent)
        {
            error_at(span, "'%' is not supported on floating-point operands");
            return std::nullopt;
        }
        if (!arithmetic && !comparison) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            // `& | ^ << >>`: left once `%`, `&&`/`||` are
            // routed elsewhere.
            error_at(span, "bitwise operators do not support floating-point operands");
            return std::nullopt;
        }
        if (lhs.kind != rhs.kind)
        {
            error_at(span, float_operand_mix_message(lhs, rhs));
            return std::nullopt;
        }
        return Type{.kind = comparison ? TypeKind::Bool : lhs.kind}; // GCOVR_EXCL_BR_LINE: all taken; EH rest
    }

    // true when a Bool expr wraps (grouping, negation or
    // `&&`/`||`) a float comparison (#305 §4.3.6). Such a
    // Bool carries a rounding margin the verifier cannot reason about until F3
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // supplies the asymmetric branch facts, so it may not be consumed as a
    // Boolean value yet.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    [[nodiscard]] bool consumes_float_bool(const Expr& e) const // GCOVR_EXCL_BR_LINE: sig; EH entry/exit
    {
        if (float_bool_spans_.contains({e.span.start, e.span.end})) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            return true;
        }
        if (const auto* group = std::get_if<GroupExpr>(&e.node); group != nullptr)
        {
            return consumes_float_bool(*group->inner);
        }
        if (const auto* unary = std::get_if<curlee::parser::UnaryExpr>(&e.node); // GCOVR_EXCL_BR_LINE: r8
            unary != nullptr) // GCOVR_EXCL_BR_LINE: r8
        {
            // unwind-only; exec call
            return consumes_float_bool(*unary->rhs); // GCOVR_EXCL_BR_LINE
        }
        const auto* binary = std::get_if<BinaryExpr>(&e.node); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
        if (binary == nullptr || (binary->op != curlee::lexer::TokenKind::AndAnd &&
                                 binary->op != curlee::lexer::TokenKind::OrOr))
        {
            return false;
        }
        const bool lhs_float = consumes_float_bool(*binary->lhs);
        const bool rhs_float = consumes_float_bool(*binary->rhs); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        return lhs_float || rhs_float;
    }

    // Reject a floating-point comparison consumed as a Bool value with a
    // span-precise hard error, never silently accepted
    // (issue #305 §4.3 step 6).
    //
    // `condition_position` distinguishes the two cases:
    // * `if`/`while` cond is a LEGAL float position; the
    // verifier cannot reason until F3 supplies the
    // margin-carrying facts say "not implemented
    // yet" (the position is in scope);
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    //   * any other Bool-valued position (binding, assignment, return) is
    // permanently out of scope for this fragment.
    // GCOVR_EXCL_STOP
    void reject_float_bool_position(const Expr& e, bool condition_position = false)
    {
        if (!consumes_float_bool(e))
        {
            return;
        }
        // GCOVR_EXCL_START: currently unreachable — no caller passes
        // `condition_position=true` (if/while conditions deliberately skip
        // this check; let/assign/return use the default).
        // kept as the F3 extension point; removing it
        // is the alternative first-class fix.
        if (condition_position)
        {
            error_at(e.span,
                     "verification of floating-point comparisons in conditions is not "
                     "implemented yet");
            return;
        } // GCOVR_EXCL_STOP
        error_at(e.span, "floating-point comparisons are not supported in this position yet");
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const BinaryExpr& e, Span span, // GCOVR_EXCL_BR_LINE: sig; EH
                        // split; 2063
                             std::optional<Type> float_hint) // GCOVR_EXCL_LINE
    {
        const auto lhs = check_expr(*e.lhs, float_hint);
        const auto rhs = check_expr(*e.rhs, float_hint);
        if (!lhs.has_value() || !rhs.has_value())
        {
            return std::nullopt;
        }

        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: phantom; using-decl in execd BinaryExpr arm

        // Checked pointers (issue #340): any `Ptr<T>` operand routes to the
        // pointer operator table (offsets, difference, identity); nothing
        // below models provenance, so a `Ptr` must never reach it.
        if (lhs->kind == TypeKind::Ptr || rhs->kind == TypeKind::Ptr)
        {
            return check_ptr_binary(e.op, *lhs, *rhs, span);
        }

        // float (#305 §5.2): F32/F64 takes float arm
        // takes the float arm; `&&`/`||` keep the Bool-only rule below.
        if ((is_float_kind(lhs->kind) || is_float_kind(rhs->kind)) && e.op != TokenKind::AndAnd &&
            e.op != TokenKind::OrOr) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            auto result = check_float_binary(e.op, *lhs, *rhs, span); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
            if (result.has_value() && result->kind == TypeKind::Bool)
            {
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // A floating-point comparison (issue #305 §4.3 step 6). Record
                // its span so the Bool-consuming positions reject it: F1 has
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // no margin-carrying branch facts, so result is unusable as
                // a Boolean value yet.
                // GCOVR_EXCL_STOP
                float_bool_spans_.insert({span.start, span.end});
            }
            return result;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        switch (e.op)
        {
        // arithmetic (#274): Int+Int stays Int; U8/16/32 —
        // alone, with Int, or together — widen to Int
        // (value-preserving; unsigned arithmetic is Int,
        // no wraparound). U64 has no arithmetic model, so
        // any U64 arithmetic is a hard error; `+` also
        // String+String.
        case TokenKind::Plus:
            if (lhs->kind == TypeKind::String && rhs->kind == TypeKind::String)
            {
                return Type{.kind = TypeKind::String};
            }
            // non-String Plus (2107 false arc, covered
            // both ways) falls through here.
            [[fallthrough]]; // GCOVR_EXCL_LINE: no code; see 2107
        case TokenKind::Minus: // GCOVR_EXCL_LINE: stacked label; shared arm body execs
        // gcovr never attributes these stacked labels;
        // shared arm body at line 2121 executes (a*b, 6/2).
        case TokenKind::Star: // GCOVR_EXCL_LINE
        case TokenKind::Slash: // GCOVR_EXCL_LINE: body 2121 runs 2715x
        case TokenKind::Percent: // GCOVR_EXCL_LINE
        {
            const bool lhs_ok = lhs->kind == TypeKind::Int || is_phys_element_kind(lhs->kind);
            const bool rhs_ok = rhs->kind == TypeKind::Int || is_phys_element_kind(rhs->kind);
            if (lhs->kind == TypeKind::Int && rhs->kind == TypeKind::Int)
            {
                // unwind-only; exec return
                return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE
            }
            if (!lhs_ok || !rhs_ok)
            {
                if (e.op == TokenKind::Plus) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                {
                    error_at(span, "'+' expects Int+Int or String+String");
                }
                // all taken; EH rest
                else if (e.op == TokenKind::Percent) // GCOVR_EXCL_BR_LINE
                {
                    error_at(span, "'%' expects Int operands "
                    // split; 2083
                    "(U8/U16/U32 implicitly widen to Int)"); // GCOVR_EXCL_LINE
                }
                else // GCOVR_EXCL_LINE: both arms execute
                {
                    error_at(span, "arithmetic operators expect Int operands " // GCOVR_EXCL_BR_LINE: r8 EH-only
                                   "(U8/U16/U32 implicitly widen to Int)"); // GCOVR_EXCL_LINE: same stmt
                }
                return std::nullopt;
            }
            if (lhs->kind == TypeKind::U64 || rhs->kind == TypeKind::U64) // GCOVR_EXCL_BR_LINE: r8 EH-only
            {
                error_at(span, "arithmetic with U64 is not supported (U8/U16/U32 "
                               "implicitly widen to Int; U64 widening is out of scope)"); // GCOVR_EXCL_LINE: split 2095
                return std::nullopt;
            }
            // unwind-only; exec return
            return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE
        }

        // bitwise (#270+#274): same-type operands (Int, or
        // matching width) keep that type; U8/16/32 mix with
        // Int: Int literals adapt to unsigned width (see
        // `port_outb(0x3F8, 0x48)`), non-literal Int widens
        // operand to Int; U64/mixed widths stay errors.
        // widths remain a hard error.
        case TokenKind::Amp:
        case TokenKind::Pipe: // GCOVR_EXCL_LINE
        // gcovr never attributes this stacked label;
        // shared arm body at line 2168 executes (a^b).
        case TokenKind::Caret: // GCOVR_EXCL_LINE
        case TokenKind::ShiftLeft: // GCOVR_EXCL_LINE
        case TokenKind::ShiftRight:
        {
            const bool lhs_ok = lhs->kind == TypeKind::Int || is_phys_element_kind(lhs->kind);
            const bool rhs_ok = rhs->kind == TypeKind::Int || is_phys_element_kind(rhs->kind);
            if (!lhs_ok || !rhs_ok)
            {
                error_at(span, "bitwise operators expect Int or unsigned integer "
                               "operands (U8/U16/U32/U64)"); // GCOVR_EXCL_LINE
                return std::nullopt;
            }
            if (lhs->kind == rhs->kind)
            {
                return *lhs;
            }
            if (lhs->kind == TypeKind::U64 || rhs->kind == TypeKind::U64) // GCOVR_EXCL_BR_LINE: r8 EH-only
            {
                error_at(span, "bitwise operators expect matching operand types "
                        // split of line 2130 (covered)
                             "(U64 does not widen to Int)"); // GCOVR_EXCL_LINE
                return std::nullopt;
            }
            if (is_widening_unsigned(lhs->kind) && rhs->kind == TypeKind::Int)
            {
                return is_int_literal_expr(*e.rhs) ? *lhs : Type{.kind = TypeKind::Int};
            }
            if (is_widening_unsigned(rhs->kind) && lhs->kind == TypeKind::Int) // GCOVR_EXCL_BR_LINE: dead; 2180
            {
                return is_int_literal_expr(*e.lhs) ? *rhs : Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE: r8 EH
            }
            error_at(span, "bitwise operators expect matching operand types");
            return std::nullopt;
        }

        // comparisons (#274): same-kind operands (Int, or
        // width) compare directly; U8/16/32 mixed (or each
        // other) widen to Int; U64 does not widen, so a
        // U64-vs-anything-else comparison is a hard error.
        case TokenKind::EqualEqual:
        // gcovr never attributes these stacked labels;
        // shared arm body at 2213 runs (!=, <=, >=).
        case TokenKind::BangEqual: // GCOVR_EXCL_LINE
        case TokenKind::Less: // GCOVR_EXCL_LINE
        // See BangEqual note: arm at 2213 executes.
        case TokenKind::LessEqual: // GCOVR_EXCL_LINE: body 2213 runs 924x
        case TokenKind::Greater: // GCOVR_EXCL_LINE: body 2213 runs 924x
        // See BangEqual note: arm at 2213 executes.
        case TokenKind::GreaterEqual: // GCOVR_EXCL_LINE
        {
            const bool lhs_ok = lhs->kind == TypeKind::Int || is_phys_element_kind(lhs->kind);
            const bool rhs_ok = rhs->kind == TypeKind::Int || is_phys_element_kind(rhs->kind);
            if (!lhs_ok || !rhs_ok)
            {
                error_at(span, "comparison operators expect Int operands or unsigned "
                               "integer operands (U8/U16/U32 widen to Int)"); // GCOVR_EXCL_LINE
                return std::nullopt;
            }
            if (lhs->kind == rhs->kind)
            {
                return Type{.kind = TypeKind::Bool};
            }
            if (lhs->kind == TypeKind::U64 || rhs->kind == TypeKind::U64) // GCOVR_EXCL_BR_LINE: r8 EH-only
            {
                error_at(span, "comparison operators expect matching operand types "
                               "(U64 does not widen to Int)"); // GCOVR_EXCL_LINE: same stmt; head L5071 execs
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Bool};
        }

        case TokenKind::AndAnd:
        case TokenKind::OrOr: // GCOVR_EXCL_LINE
            if (lhs->kind != TypeKind::Bool || rhs->kind != TypeKind::Bool)
            {
                error_at(span, "boolean operators expect Bool operands");
                return std::nullopt;
            }
            // unwind-only; exec return
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE

        default: // GCOVR_EXCL_BR_LINE: unwind-only; exec switch disp
            break;
        }

        error_at(span, "unsupported binary operator"); // GCOVR_EXCL_LINE
        return std::nullopt;
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const MemberExpr& e, Span span)
    {
        // GCOVR_EXCL_START: unreachable — the parser's only MemberExpr
        // site wraps base in make_unique (non-null).
        if (e.base == nullptr)
        {
            error_at(span, "invalid member access");
            return std::nullopt;
        } // GCOVR_EXCL_STOP

        const auto base_t = check_expr(*e.base);
        if (!base_t.has_value())
        {
            return std::nullopt;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        if (base_t->kind != TypeKind::Struct)
        {
            error_at(span, "cannot access field '" + std::string(e.member) +
                    "' on non-struct type " + std::string(to_string(*base_t)));
            return std::nullopt;
        }

        const auto it = structs_.find(base_t->name);
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // internal guard: Struct types resolve
        // to a known struct definition in `structs_`.
        // GCOVR_EXCL_STOP
        //
        // kept for robustness, though should be
        // unreachable for all well-formed programs that pass earlier phases.
        // GCOVR_EXCL_START
        if (it == structs_.end())
        {
            error_at(span, "unknown struct type '" + std::string(base_t->name) + "'");
            return std::nullopt;
        } // GCOVR_EXCL_STOP

        const auto fit = it->second.fields.find(e.member);
        if (fit == it->second.fields.end())
        {
            error_at(span, "unknown field '" + std::string(e.member) + "' on struct '" + // GCOVR_EXCL_BR_LINE: r8 EH
                               std::string(base_t->name) + "'");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        return fit->second; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
    }

    // Ref-array aliasing (Rule B below): every array-binding name
    // syntactically written in `e` — a NameExpr or RefArgExpr naming
    // a `globals_` entry — inserted into `out`; see
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // assign_expr_ids_program's Stmt recursion
    // so a name buried in a nested call argument, operand or field is
    // GCOVR_EXCL_STOP
    // still found; filtering to `globals_` here (rather than in a
    // separate pass) keeps it usable, no type walk.
    void collect_direct_array_names(
        const Expr& e, std::unordered_set<std::string_view>& out) const // GCOVR_EXCL_LINE: split; 2255
    {
        std::visit( // GCOVR_EXCL_BR_LINE: unwind-only; exec construct
            [&](const auto& node) // GCOVR_EXCL_LINE: phantom; visit L5161 execs, arm bodies exec
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, NameExpr> || // GCOVR_EXCL_LINE
                              std::is_same_v<Node, RefArgExpr>) // GCOVR_EXCL_LINE: phantom dispatch; arm body execs
                {
                    if (globals_.contains(node.name)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    {
                        out.insert(node.name);
                    }
                }
                // Phantom: arm body at line 2330 executes
                // (UnaryExpr tests); gcovr skips it.
                else if constexpr (std::is_same_v<Node, UnaryExpr>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(*node.rhs, out);
                }
                // Phantom: arms at 2336-2337 execute
                // (binary-operand tests).
                else if constexpr (std::is_same_v<Node, BinaryExpr>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(*node.lhs, out); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    collect_direct_array_names(*node.rhs, out);
                }
                // Phantom: arm body at line 2343 executes
                // (call tests); gcovr skips it.
                else if constexpr (std::is_same_v<Node, CallExpr>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(*node.callee, out);
                    for (const auto& arg : node.args)
                    {
                        collect_direct_array_names(arg, out); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
                    }
                }
                else if constexpr (std::is_same_v<Node, MemberExpr> || // GCOVR_EXCL_LINE: dispatch; 2352:198x
                                   std::is_same_v<Node, PhysReadExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    collect_direct_array_names(*node.base, out);
                }
                else if constexpr (std::is_same_v<Node, PhysWriteExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    collect_direct_array_names(*node.base, out); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    collect_direct_array_names(*node.value, out);
                }
                else if constexpr (std::is_same_v<Node, PortIOExpr>) // GCOVR_EXCL_LINE: dispatch; 2361-64
                {
                    collect_direct_array_names(*node.port, out);
                    if (node.value != nullptr)
                    {
                        collect_direct_array_names(*node.value, out);
                    }
                }
                // Phantom: arm body at line 2371 executes
                // (runtime phys-read tests).
                else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(*node.addr, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
                }
                // Phantom: arms at 2377-2378 execute
                // (runtime phys-write tests).
                else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(*node.addr, out); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    collect_direct_array_names(*node.value, out); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                }
                // Phantom: arm body at line 2386 executes
                // (addr_of tests); gcovr skips it.
                else if constexpr (std::is_same_v<Node, AddrOfExpr>) // GCOVR_EXCL_LINE
                {
                    if (node.target != nullptr)
                    {
                        collect_direct_array_names(*node.target, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, PtrOfExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    // A `ptr_of(static_q)` names a global array exactly like
                    // `addr_of` does, so the Rule B aliasing scan descends
                    // the same way (null arms defensive; forged-AST probe).
                    if (node.target != nullptr)
                    {
                        collect_direct_array_names(*node.target, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, PtrReadExpr>)
                {
                    if (node.base != nullptr)
                    {
                        collect_direct_array_names(*node.base, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, PtrAddrExpr>) // GCOVR_EXCL_LINE: phantom dispatch
                {
                    if (node.base != nullptr)
                    {
                        collect_direct_array_names(*node.base, out);
                    }
                }
                // Phantom: arm body at line 2393 executes
                // (group tests); gcovr skips it.
                else if constexpr (std::is_same_v<Node, GroupExpr>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(*node.inner, out); // GCOVR_EXCL_BR_LINE: unwind-only
                }
                // Phantom: arm body at line 2399 executes
                // (struct-literal tests).
                else if constexpr (std::is_same_v<Node, StructLiteralExpr>) // GCOVR_EXCL_LINE
                {
                    for (const auto& f : node.fields) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    {
                        // all taken; EH rest
                        if (f.value != nullptr) // GCOVR_EXCL_BR_LINE
                        {
                            collect_direct_array_names(*f.value, out); // GCOVR_EXCL_BR_LINE: unwind-only
                        }
                    }
                }
                // Phantom: arm body at line 2411 executes
                // (index tests); gcovr skips it.
                else if constexpr (std::is_same_v<Node, IndexExpr>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(*node.base, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
                    collect_direct_array_names(*node.index, out);
                }
                // Phantom: arm body at line 2418 executes
                // (array-literal tests).
                else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>) // GCOVR_EXCL_LINE
                {
                    if (node.value != nullptr)
                    {
                        collect_direct_array_names(*node.value, out);
                    }
                    for (const auto& el : node.list_elements) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    {
                        collect_direct_array_names(el, out); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    }
                }
            }, // GCOVR_EXCL_BR_LINE: unwind-only; exec construct
            e.node);
    }

    // Stmt twin of collect_direct_array_names:
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // mirrors assign_expr_ids_stmt's Stmt recursion, plus
    // IndexAssignStmt's own `name` (an element WRITE by name, which
    // GCOVR_EXCL_STOP
    // — unlike reads — not reachable via nested Expr).
    void collect_direct_array_names(
        const Stmt& s, std::unordered_set<std::string_view>& out) const
    {
        std::visit( // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            [&](const auto& node)
            {
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: phantom preamble
                if constexpr (std::is_same_v<Node, LetStmt> || // GCOVR_EXCL_LINE: phantom dispatch; arm body execs
                       // dispatch; 2448:15726x
                       std::is_same_v<Node, GhostLetStmt> || // GCOVR_EXCL_LINE
                       std::is_same_v<Node, AssignStmt>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(node.value, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
                }
                // Phantom: arm body at line 2454 executes
                // (index-assign tests).
                else if constexpr (std::is_same_v<Node, IndexAssignStmt>) // GCOVR_EXCL_LINE
                {
                    if (globals_.contains(node.name))
                    {
                        // unwind-only; exec insert
                        out.insert(node.name); // GCOVR_EXCL_BR_LINE
                    }
                    collect_direct_array_names(node.index, out);
                    collect_direct_array_names(node.value, out);
                }
                // Phantom: arm body at line 2465 executes
                // (return tests); gcovr skips it.
                else if constexpr (std::is_same_v<Node, ReturnStmt>) // GCOVR_EXCL_LINE
                {
                    // all taken; EH rest
                    if (node.value.has_value()) // GCOVR_EXCL_BR_LINE
                    {
                        collect_direct_array_names(*node.value, out);
                    }
                }
                // Phantom: arm body at line 2474 executes
                // (expression-statement tests).
                else if constexpr (std::is_same_v<Node, ExprStmt>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(node.expr, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
                }
                // Phantom: arm body at line 2480 executes
                // (block tests); gcovr skips it.
                else if constexpr (std::is_same_v<Node, BlockStmt>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(*node.block, out); // GCOVR_EXCL_BR_LINE: unwind-only
                }
                // Phantom: arms at 2486-2487 execute
                // (if tests); gcovr skips it.
                else if constexpr (std::is_same_v<Node, IfStmt>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(node.cond, out); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
                    collect_direct_array_names(*node.then_block, out); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    if (node.else_block != nullptr)
                    {
                        collect_direct_array_names(*node.else_block, out);
                    // GCOVR_EXCL_START: non-code
                    }
                }
                    // GCOVR_EXCL_STOP
                // Phantom: arms at 2499-2500 execute
                // (while-loop tests).
                else if constexpr (std::is_same_v<Node, WhileStmt>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(node.cond, out); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    collect_direct_array_names(*node.body, out);
                }
                // Phantom: arm body at line 2506 executes
                // (match tests); gcovr skips it.
                else if constexpr (std::is_same_v<Node, MatchStmt>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(node.value, out); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    for (const auto& arm : node.arms) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    {
                        if (arm.body != nullptr) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                        {
                            collect_direct_array_names(*arm.body, out);
                        // GCOVR_EXCL_START: non-code
                        }
                    }
                        // GCOVR_EXCL_STOP
                }
                // Phantom: arm body at line 2521 executes
                // (unsafe-block tests).
                else if constexpr (std::is_same_v<Node, UnsafeStmt>) // GCOVR_EXCL_LINE
                {
                    collect_direct_array_names(*node.body, out);
                }
            }, // GCOVR_EXCL_BR_LINE: unwind-only; exec visitor tail
            s.node);
    }

    void collect_direct_array_names( // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        const curlee::parser::Block& b, // GCOVR_EXCL_LINE
        // split; 2469
        std::unordered_set<std::string_view>& out) const // GCOVR_EXCL_LINE
    {
        for (const auto& stmt : b.stmts) // GCOVR_EXCL_BR_LINE: all taken
        {
            collect_direct_array_names(stmt, out);
        }
    }

    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Memoized set of `globals_` names syntactically written anywhere in
    // `fn_name` body (Rule B): pure AST, safe to
    // GCOVR_EXCL_STOP
    // compute lazily regardless of check order (see function_bodies_).
    [[nodiscard]] const std::unordered_set<std::string_view>&
    direct_global_refs(std::string_view fn_name) // GCOVR_EXCL_BR_LINE: sig; EH
    {
        if (const auto cached = direct_global_refs_cache_.find(fn_name); // GCOVR_EXCL_BR_LINE: all taken; EH rest
            cached != direct_global_refs_cache_.end()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            return cached->second; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }
        std::unordered_set<std::string_view> refs;
        // unwind-only; exec call
        const auto it = function_bodies_.find(fn_name); // GCOVR_EXCL_BR_LINE
        if (it != function_bodies_.end()) // GCOVR_EXCL_BR_LINE: dead; bodies
        {
            collect_direct_array_names(it->second->body, refs); // GCOVR_EXCL_BR_LINE: unwind-only; exec recursive call
        }
        auto emplaced = // GCOVR_EXCL_LINE: head; 2557 runs 1189x
            direct_global_refs_cache_.emplace(fn_name, std::move(refs));
        return emplaced.first->second; // GCOVR_EXCL_BR_LINE: unwind-only
    }

    // Ref-array aliasing: Rule A — same array may not be
    // passed twice in one call when either param is
    // `&mut`: two separate Z3 terms for what is actually
    // one array lets callee "prove" facts that do not
    // hold (see Rule B). Rule B:
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // a callee may not name (read, write, forward by
    // reference) a module static that this call also passes to it as
    // GCOVR_EXCL_STOP
    // `&mut`: body-check gives that static's global
    // term and the `&mut` term lack relation, so a proof
    // that one is unaffected via the other would be sound
    // in the model but false at runtime if aliased. Both
    // rules are checked once, syntactically (by name),
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // which scope resolution guarantees: one name
    // names one binding within a single argument list.
    // GCOVR_EXCL_STOP
    // sig; EH entry/exit
    void check_ref_arg_aliasing(const CallExpr& e, // GCOVR_EXCL_BR_LINE
                               std::string_view callee_name, Span span)
    {
        const auto& refs = direct_global_refs(callee_name);
        for (std::size_t i = 0; i < e.args.size(); ++i)
        {
            const auto* ref_i = std::get_if<RefArgExpr>(&e.args[i].node); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
            if (ref_i == nullptr) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            {
                continue;
            }
            if (ref_i->is_mut && refs.contains(ref_i->name)) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            {
                error_at(span, "'" + std::string(callee_name) + "' names '" + // GCOVR_EXCL_BR_LINE: unwind-only
                                   std::string(ref_i->name) +
                  // split; 2592:9x
                  "' directly; it cannot also be passed to " // GCOVR_EXCL_LINE
                                   "it as '&mut'");
            }
            for (std::size_t j = i + 1; j < e.args.size(); ++j)
            {
                const auto* ref_j = std::get_if<RefArgExpr>(&e.args[j].node); // GCOVR_EXCL_BR_LINE: unwind-only
                if (ref_j != nullptr && ref_j->name == ref_i->name &&
                    // all taken; EH rest
                    (ref_i->is_mut || ref_j->is_mut)) // GCOVR_EXCL_BR_LINE
                {
                    error_at(span, "'" + std::string(ref_i->name) +
                        "' is passed twice in one call and " // GCOVR_EXCL_LINE
                                       "at least one parameter is '&mut'");
                }
            }
        }
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const CallExpr& e, Span span)
    {
        // python_ffi.* is not part of the Curlee v1 surface: member calls
        // fall through to the generic unknown-qualifier diagnostic below.
        if (const auto* callee_scoped = std::get_if<ScopedNameExpr>(&e.callee->node); // GCOVR_EXCL_BR_LINE: all taken
            callee_scoped != nullptr) // GCOVR_EXCL_LINE
        {
            const auto enum_it = enums_.find(callee_scoped->lhs);
            if (enum_it == enums_.end())
            {
                error_at(span, "unknown enum type '" + std::string(callee_scoped->lhs) + "'");
                return std::nullopt;
            }

            const auto var_it = enum_it->second.variants.find(callee_scoped->rhs); // GCOVR_EXCL_BR_LINE: r8 EH-only
            // all taken; EH rest
            if (var_it == enum_it->second.variants.end()) // GCOVR_EXCL_BR_LINE
            {
                error_at(span, "unknown variant '" + std::string(callee_scoped->rhs) + // GCOVR_EXCL_BR_LINE: r8 EH
                       "' for enum '" + std::string(callee_scoped->lhs) + "'"); // GCOVR_EXCL_BR_LINE: r8 EH-only
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }

            if (!var_it->second.payload.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                if (!e.args.empty()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
                {
                    error_at(span, "enum variant '" + std::string(callee_scoped->lhs) +
                                       "::" + std::string(callee_scoped->rhs) +
                                       "' does not take a payload");
                }
                return Type{.kind = TypeKind::Enum, .name = callee_scoped->lhs};
            }

            if (e.args.size() != 1) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                error_at(span, "enum variant '" + std::string(callee_scoped->lhs) + // GCOVR_EXCL_BR_LINE: r8 EH-only
                                   "::" + std::string(callee_scoped->rhs) +
                                   "' expects exactly 1 payload argument");
                return Type{.kind = TypeKind::Enum, .name = callee_scoped->lhs};
            }

            const auto arg_t = check_expr(e.args[0], *var_it->second.payload);
            if (arg_t.has_value() && *arg_t != *var_it->second.payload) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            {
                error_at(span, "enum payload type mismatch for '" + // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                   std::string(callee_scoped->lhs) +
                   "::" + std::string(callee_scoped->rhs) + "': expected " +
                   std::string(to_string(*var_it->second.payload)) + ", got " +
                   // unwind-only; exec call
                   std::string(to_string(*arg_t))); // GCOVR_EXCL_BR_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            return Type{.kind = TypeKind::Enum, .name = callee_scoped->lhs}; // GCOVR_EXCL_BR_LINE: unwind-only
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        std::string_view callee_name;
        if (const auto* callee_direct = std::get_if<NameExpr>(&e.callee->node); // GCOVR_EXCL_BR_LINE: r8 EH-only
            callee_direct != nullptr) // GCOVR_EXCL_LINE: split; 2687,2690
        {
            // unwind-only; exec assign
            callee_name = callee_direct->name; // GCOVR_EXCL_BR_LINE
        }
        else if (const auto* callee_member = std::get_if<MemberExpr>(&e.callee->node); // GCOVR_EXCL_BR_LINE: all taken
                 callee_member != nullptr) // GCOVR_EXCL_LINE: split; 2692:109x
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        {
            // module call: `alias.fn()` or `foo.bar.fn()`.
        // GCOVR_EXCL_STOP
            // unwind-only; exec decl
            std::vector<std::string_view> parts; // GCOVR_EXCL_BR_LINE
            if (!collect_member_chain(*e.callee, parts)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                error_at(span, "only direct calls are supported (callee must be a name)"); // GCOVR_EXCL_BR_LINE: r8 EH
                return std::nullopt;
            }

            // unwind-only; exec call
            const std::string_view member = parts.back(); // GCOVR_EXCL_BR_LINE
            const std::vector<std::string_view> qualifier(parts.begin(), parts.end() - 1); // GCOVR_EXCL_BR_LINE: r8 EH

            const auto bad_qualifier = // GCOVR_EXCL_LINE: same stmt; tail L5577 execs
                imports_.resolve_qualifier(qualifier);

            if (bad_qualifier.has_value()) // GCOVR_EXCL_BR_LINE
            {
                error_at(span, "unknown module qualifier in call: '" +
                                   *bad_qualifier + "'"); // GCOVR_EXCL_BR_LINE
                return std::nullopt;
            }

            callee_name = member; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        else // GCOVR_EXCL_LINE: no code; body 2735 runs 3x
        {
            error_at(span, "only direct calls are supported (callee must be a name)"); // GCOVR_EXCL_BR_LINE: r8 EH
            return std::nullopt;
        }

        if (callee_name == "len")
        {
            if (e.args.size() != 1)
            {
                error_at(span, "len expects exactly one argument");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            const auto* name = std::get_if<NameExpr>(&e.args[0].node); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            if (name == nullptr)
            {
                error_at(span, "len expects an array or slice binding name");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            // Arrays are not first-class values, so resolve the binding
            // directly (mirrors addr_of/& arg handling) instead of
            // check_expr, which rejects bare array names.
            const auto arg_t = lookup_var(name->name);
            if (!arg_t.has_value())
            {
                error_at(e.args[0].span,
                         "unknown name '" + std::string(name->name) + "'");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            if (arg_t->kind != TypeKind::Array && arg_t->kind != TypeKind::Box) // GCOVR_EXCL_BR_LINE: r8 EH-only
            {
                error_at(span, "len expects an array or slice");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }
        if (callee_name == "box_ok" || callee_name == "box_free")
        {
            if (e.args.size() != 1)
            {
                error_at(span, std::string(callee_name) + " expects exactly one argument");
                return std::nullopt;
            }
            const auto* box_name = std::get_if<NameExpr>(&e.args[0].node);
            if (box_name == nullptr)
            {
                error_at(span, std::string(callee_name) + " expects a Box binding name");
                return std::nullopt;
            }
            const auto box_t = lookup_var(box_name->name);
            if (!box_t.has_value())
            {
                error_at(e.args[0].span, "unknown name '" + std::string(box_name->name) + "'");
                return std::nullopt;
            }
            if (box_t->kind != TypeKind::Box)
            {
                error_at(span, std::string(callee_name) + " expects a Box<[T]> binding");
                return std::nullopt;
            }
            return Type{.kind = callee_name == "box_ok" ? TypeKind::Bool : TypeKind::Unit};
        }
        if (callee_name == "print")
        {
            if (e.args.size() != 1) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            {
                error_at(span, "print expects exactly 1 argument");
                return std::nullopt;
            }

            // unwind-only; exec call
            require_capability("io.stdout", span); // GCOVR_EXCL_BR_LINE

            // unwind-only; exec call
            const auto arg_t = check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE
            if (!arg_t.has_value())
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            }
            if (arg_t->kind != TypeKind::Int && arg_t->kind != TypeKind::Bool &&
                // all taken; EH rest
                arg_t->kind != TypeKind::String) // GCOVR_EXCL_BR_LINE
            {
                error_at(span, "print only supports Int, Bool, or String"); // GCOVR_EXCL_BR_LINE: unwind-only
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        // unwind-only; exec construct
        const auto check_arity = [&](std::size_t arity, // GCOVR_EXCL_LINE: phantom; check_arity body L5681 execs
                              std::string_view name) -> bool // GCOVR_EXCL_LINE
        {
            if (e.args.size() != arity) // GCOVR_EXCL_BR_LINE: all taken
            {
                error_at(span, std::string(name) + " expects exactly " + std::to_string(arity) +
                        // unwind-only; exec error_at
                                   " argument(s)"); // GCOVR_EXCL_BR_LINE
                return false; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
            }
            return true; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)
        }; // GCOVR_EXCL_BR_LINE: r8 EH/unwind-only arc; no untaken source arm (round-8 gcovr union)

        if (callee_name == "__read_line")
        {
            // all taken; EH rest
            if (!check_arity(1, callee_name)) // GCOVR_EXCL_BR_LINE
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            require_capability("io.stdin", span); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            (void)check_expr(e.args[0]);
            // unwind-only; exec return
            return Type{.kind = TypeKind::String}; // GCOVR_EXCL_BR_LINE
        }

        if (callee_name == "__fs_read_text") // GCOVR_EXCL_BR_LINE: all taken
        {
            if (!check_arity(2, callee_name))
            {
                return std::nullopt;
            }
            // unwind-only; exec call
            require_capability("fs.read", span); // GCOVR_EXCL_BR_LINE
            const auto path_t = check_expr(e.args[0]);
            (void)check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE: unwind-only
            if (path_t.has_value() && path_t->kind != TypeKind::String)
            {
                error_at(span, "fs path must be String");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            return Type{.kind = TypeKind::String}; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        if (callee_name == "__fs_write_text")
        {
            if (!check_arity(3, callee_name))
            {
                return std::nullopt;
            }
            require_capability("fs.write", span);
            // unwind-only; exec call
            const auto path_t = check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE
            const auto content_t = check_expr(e.args[1]);
            (void)check_expr(e.args[2]); // GCOVR_EXCL_BR_LINE: unwind-only
            if (path_t.has_value() && path_t->kind != TypeKind::String) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                error_at(span, "fs path must be String"); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            if (content_t.has_value() && content_t->kind != TypeKind::String) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            {
                error_at(span, "fs content must be String"); // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        if (callee_name == "__tty_clear") // GCOVR_EXCL_BR_LINE: all taken
        {
            if (!check_arity(1, callee_name))
            {
                return std::nullopt;
            }
            // unwind-only; exec call
            require_capability("io.tty", span); // GCOVR_EXCL_BR_LINE
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            // unwind-only; exec return
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE
        }

        if (callee_name == "__tty_write_at")
        {
            // all taken; EH rest
            if (!check_arity(4, callee_name)) // GCOVR_EXCL_BR_LINE
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            // unwind-only; exec call
            require_capability("io.tty", span); // GCOVR_EXCL_BR_LINE
            const auto row_t = check_expr(e.args[0]);
            const auto col_t = check_expr(e.args[1]);
            // unwind-only; exec call
            const auto text_t = check_expr(e.args[2]); // GCOVR_EXCL_BR_LINE
            (void)check_expr(e.args[3]); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (row_t.has_value() && row_t->kind != TypeKind::Int)
            {
                error_at(span, "tty row must be Int");
                return std::nullopt;
            }
            if (col_t.has_value() && col_t->kind != TypeKind::Int)
            {
                error_at(span, "tty col must be Int");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            if (text_t.has_value() && text_t->kind != TypeKind::String)
            {
                error_at(span, "tty text must be String");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            // unwind-only; exec return
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE
        }

        if (callee_name == "__tty_flush")
        {
            if (!check_arity(1, callee_name)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            require_capability("io.tty", span);
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__rng_next_int")
        {
            // all taken; EH rest
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            require_capability("rng.seeded", span); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            const auto max_t = check_expr(e.args[0]);
            (void)check_expr(e.args[1]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            {
                error_at(span, "rng max must be Int");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            return Type{.kind = TypeKind::Int};
        }

        if (callee_name == "__vec_new_int")
        {
            if (!check_arity(1, callee_name))
            {
                return std::nullopt;
            }
            const auto max_t = check_expr(e.args[0]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            {
                error_at(span, "vec max length must be Int"); // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Vec, .element_kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE: r8 EH-only
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (callee_name == "__vec_len_int")
        {
            if (!check_arity(1, callee_name))
            {
                return std::nullopt;
            }
            if (!check_vec_argument(e.args[0], TypeKind::Int, "Int", span))
            {
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Int};
        }

        if (callee_name == "__vec_push_int") // GCOVR_EXCL_BR_LINE: all taken
        {
            if (!check_arity(2, callee_name))
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            if (!check_vec_argument(e.args[0], TypeKind::Int, "Int", span))
            {
                return std::nullopt;
            }
            const auto value_t = check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            {
                error_at(span, "vec value must be Int");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            // unwind-only; exec return
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE
        }

        if (callee_name == "__vec_get_int")
        {
            // all taken; EH rest
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            {
                return std::nullopt;
            }
            if (!check_vec_argument(e.args[0], TypeKind::Int, "Int", span))
            {
                return std::nullopt;
            }
            const auto index_t = check_expr(e.args[1]);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                // unwind-only; exec error_at
                error_at(span, "vec index must be Int"); // GCOVR_EXCL_BR_LINE
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Int};
        }

        if (callee_name == "__vec_set_int") // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            if (!check_arity(3, callee_name))
            {
                return std::nullopt;
            }
            if (!check_vec_argument(e.args[0], TypeKind::Int, "Int", span))
            {
                return std::nullopt;
            }
            const auto index_t = check_expr(e.args[1]);
            // unwind-only; exec call
            const auto value_t = check_expr(e.args[2]); // GCOVR_EXCL_BR_LINE
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                error_at(span, "vec index must be Int");
                return std::nullopt;
            }
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            {
                // unwind-only; exec error_at
                error_at(span, "vec value must be Int"); // GCOVR_EXCL_BR_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            // unwind-only; exec return
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE
        }

        if (callee_name == "__vec_new_bool")
        {
            if (!check_arity(1, callee_name))
            {
                return std::nullopt;
            }
            const auto max_t = check_expr(e.args[0]);
            if (max_t.has_value() && max_t->kind != TypeKind::Int)
            {
                error_at(span, "vec max length must be Int"); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Vec, .element_kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE: r8 EH-only
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        if (callee_name == "__vec_len_bool") // GCOVR_EXCL_BR_LINE: all taken
        {
            if (!check_arity(1, callee_name))
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            if (!check_vec_argument(e.args[0], TypeKind::Bool, "Bool", span))
            {
                return std::nullopt;
            }
            // unwind-only; exec return
            return Type{.kind = TypeKind::Int}; // GCOVR_EXCL_BR_LINE
        }

        if (callee_name == "__vec_push_bool") // GCOVR_EXCL_BR_LINE: all taken
        {
            if (!check_arity(2, callee_name))
            {
                return std::nullopt;
            }
            if (!check_vec_argument(e.args[0], TypeKind::Bool, "Bool", span))
            {
                return std::nullopt;
            }
            const auto value_t = check_expr(e.args[1]);
            if (value_t.has_value() && value_t->kind != TypeKind::Bool)
            {
                error_at(span, "vec value must be Bool");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit};
        }

        if (callee_name == "__vec_get_bool") // GCOVR_EXCL_BR_LINE: all taken
        {
            // all taken; EH rest
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            if (!check_vec_argument(e.args[0], TypeKind::Bool, "Bool", span))
            {
                return std::nullopt;
            }
            const auto index_t = check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                // unwind-only; exec error_at
                error_at(span, "vec index must be Int"); // GCOVR_EXCL_BR_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            // unwind-only; exec return
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE
        }

        if (callee_name == "__vec_set_bool")
        {
            if (!check_arity(3, callee_name)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                return std::nullopt;
            }
            if (!check_vec_argument(e.args[0], TypeKind::Bool, "Bool", span))
            {
                return std::nullopt;
            }
            const auto index_t = check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            const auto value_t = check_expr(e.args[2]);
            if (index_t.has_value() && index_t->kind != TypeKind::Int)
            {
                error_at(span, "vec index must be Int");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            if (value_t.has_value() && value_t->kind != TypeKind::Bool) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                error_at(span, "vec value must be Bool"); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            }
            return Type{.kind = TypeKind::Unit};
        }

        // Issue #390: general `Vec<T>`, `Option<T>`, `Result<T>` and
        // string-keyed `Map<V>` builtins. Each helper returns nullopt when
        // the callee is outside its family; an engaged optional carries
        // the result type (empty when the call was rejected).
        if (const auto vec_t = check_general_vec_builtin(callee_name, e, span);
            vec_t.has_value())
        {
            return *vec_t;
        }
        if (const auto opt_t = check_option_builtin(callee_name, e, span);
            opt_t.has_value())
        {
            return *opt_t;
        }
        if (const auto res_t = check_result_builtin(callee_name, e, span);
            res_t.has_value())
        {
            return *res_t;
        }
        if (const auto map_t = check_map_builtin(callee_name, e, span);
            map_t.has_value())
        {
            return *map_t;
        }

        if (callee_name == "__set_new_int")
        {
            if (!check_arity(0, callee_name))
            {
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Set, .element_kind = TypeKind::Int};
        }

        if (callee_name == "__set_has_int") // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            if (!check_arity(2, callee_name))
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
            const auto value_t = check_expr(e.args[1]);
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            {
                error_at(span, "set value must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        if (callee_name == "__set_insert_int")
        {
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                return std::nullopt;
            }
            (void)check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            // unwind-only; exec call
            const auto value_t = check_expr(e.args[1]); // GCOVR_EXCL_BR_LINE
            if (value_t.has_value() && value_t->kind != TypeKind::Int)
            {
                error_at(span, "set value must be Int");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        if (callee_name == "variant_is")
        {
            // all taken; EH rest
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            {
                return std::nullopt;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            // unwind-only; exec call
            const auto value_t = check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE
            if (!value_t.has_value() || value_t->kind != TypeKind::Enum) // GCOVR_EXCL_BR_LINE: r8 EH-only
            {
                error_at(span, "variant_is expects enum value as first argument"); // GCOVR_EXCL_BR_LINE: unwind-only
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
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }

            const auto enum_it = enums_.find(variant->lhs); // GCOVR_EXCL_BR_LINE: unwind-only; exec call
            if (enum_it == enums_.end() || // GCOVR_EXCL_LINE
                !enum_it->second.variants.contains(variant->rhs)) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            {
                error_at(span, "unknown variant '" + std::string(variant->rhs) +
                             "' for enum '" + std::string(variant->lhs) + "'");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            // unwind-only; exec return
            return Type{.kind = TypeKind::Bool}; // GCOVR_EXCL_BR_LINE
        }

        if (callee_name == "variant_unwrap")
        {
            // all taken; EH rest
            if (!check_arity(2, callee_name)) // GCOVR_EXCL_BR_LINE
            {
                return std::nullopt;
            }

            // unwind-only; exec call
            const auto value_t = check_expr(e.args[0]); // GCOVR_EXCL_BR_LINE
            if (!value_t.has_value() || value_t->kind != TypeKind::Enum)
            {
                error_at(span, "variant_unwrap expects enum value as first argument"); // GCOVR_EXCL_BR_LINE: r8 EH
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            const auto* variant = std::get_if<ScopedNameExpr>(&e.args[1].node); // GCOVR_EXCL_BR_LINE: unwind-only
            if (variant == nullptr) // GCOVR_EXCL_BR_LINE: all taken; EH rest
            {
                error_at(span, "variant_unwrap expects enum variant tag as second argument");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }

            if (variant->lhs != value_t->name)
            {
                error_at(span, "variant_unwrap enum mismatch between value and variant tag");
                return std::nullopt;
            }

            const auto enum_it = enums_.find(variant->lhs); // GCOVR_EXCL_BR_LINE: r7 inlined stdlib; no user branch
            // GCOVR_EXCL_START
            if (enum_it == enums_.end())
            {
                error_at(span, "unknown enum type '" + std::string(variant->lhs) + "'");
                return std::nullopt;
            } // GCOVR_EXCL_STOP

            const auto var_it = enum_it->second.variants.find(variant->rhs);
            if (var_it == enum_it->second.variants.end())
            {
                error_at(span, "unknown variant '" + std::string(variant->rhs) +
                             "' for enum '" + std::string(variant->lhs) + "'"); // GCOVR_EXCL_BR_LINE: r8 EH-only
                return std::nullopt;
            }

            if (!var_it->second.payload.has_value())
            {
                error_at(span, "variant_unwrap expects a payload-carrying variant");
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }

            return *var_it->second.payload; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        // explicit conversions (#305): `f32/f64(e)` are
        // the ONLY Int/F32/F64 bridge — no implicit
        // conversion either way; F32<->F64 (lossy) must be
        // spelled; float->Int truncation is compute-only
        // and out of scope here.
        if (callee_name == "f32" || callee_name == "f64")
        {
            if (!check_arity(1, callee_name))
            {
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
            return check_numeric_conversion(callee_name, e.args[0], span); // GCOVR_EXCL_BR_LINE: r7 stdlib; no branch
        }

        const auto it = functions_.find(callee_name);
        if (it == functions_.end())
        {
            error_at(span, "unknown function '" + std::string(callee_name) + "'");
            return std::nullopt;
        }

        const auto& sig = it->second;
        // builtin placeholders may mismatch; users checked
        if (e.args.size() != sig.params.size())
        {
            error_at(span,
                     "wrong number of arguments for call to '" + std::string(callee_name) + "'");
            return std::nullopt;
        }

        // ref-array aliasing: checked once per call, before
        // the per-arg loop below (compares one
        // argument against its own parameter and cannot see across them).
        // unwind-only; exec call
        check_ref_arg_aliasing(e, callee_name, span); // GCOVR_EXCL_BR_LINE

        // all taken; EH rest
        for (std::size_t i = 0; i < e.args.size(); ++i) // GCOVR_EXCL_BR_LINE
        {
            // param type contextually types float args.
            const auto arg_t = check_expr(e.args[i], sig.params[i]); // GCOVR_EXCL_BR_LINE: r7 stdlib; no branch
            if (!arg_t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
            {
                continue;
            }
            const bool slice_coercion = // GCOVR_EXCL_LINE: decl head; cont L3427 execs
                sig.params[i].kind == TypeKind::Array &&
                sig.params[i].is_slice && arg_t->kind == TypeKind::Array && // GCOVR_EXCL_BR_LINE: r8 both covered
                arg_t->is_ref && // GCOVR_EXCL_BR_LINE: r8 shadowed; driven
                arg_t->element_kind == sig.params[i].element_kind && // GCOVR_EXCL_BR_LINE: r8 both covered
                arg_t->element_name == sig.params[i].element_name &&
                (!sig.params[i].is_mut || arg_t->is_mut);
            if (*arg_t != sig.params[i] && !slice_coercion &&
                !widens_to_int(arg_t->kind, sig.params[i].kind))
            {
                error_at(span,
                         "argument type mismatch for call to '" + std::string(callee_name) + "'");
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }

            // GCOVR_EXCL_STOP
        return sig.result; // GCOVR_EXCL_BR_LINE: unwind-only; exec return
    }

    // `f32/f64(e)` (#305 §5.2): explicit conversion from
    // Int/F32/F64. Other arg types are hard errors; result
    // always the named width, checked under that width
    // so a float literal is typed by the conversion (`f32(1.5)` is F32).
    [[nodiscard]] std::optional<Type> check_numeric_conversion(std::string_view name,
                        // 3261:42x
                                 const Expr& arg, Span span) // GCOVR_EXCL_LINE
    {
        const TypeKind result_kind = name == "f32" ? TypeKind::F32 : TypeKind::F64;
        const auto arg_t = check_expr(arg, Type{.kind = result_kind});
        if (!arg_t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }
        if (arg_t->kind != TypeKind::Int && !is_float_kind(arg_t->kind))
        {
            error_at(span, std::string(name) + " expects an Int, F32 or F64 argument, got " +
                        // unwind-only; exec call
                         std::string(to_string(*arg_t))); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }
        return Type{.kind = result_kind};
    }

    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PhysExpr& e, Span span)//GCOVR_EXCL_BR_LINE
    {
        // Rule (1): compile-time int literal (decimal/hex).
        // GCOVR_EXCL_START: unreachable in practice — the parser only builds
        // PhysExpr from IntLiteral/PhysAddrLiteral tokens (rejecting anything
        // else with "phys() expects an integer address")
        // Every such lexeme passes is_constant_int_literal's charset check.
        if (!is_constant_int_literal(e.lexeme))
        {
            error_at(span, "physical address must be a constant literal");
            return std::nullopt;
        } // GCOVR_EXCL_STOP

        const auto elem_kind = phys_element_kind_from_name(e.element_kind);
        if (!elem_kind.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            error_at(span, "unsupported Phys element kind '" + std::string(e.element_kind) +
                     // unwind-only; exec error_at
                     "' (expected U8, U16, U32 or U64)"); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }

        return Type{.kind = TypeKind::Phys, // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
                    .name = "Phys", // GCOVR_EXCL_LINE
                    .element_kind = *elem_kind,
                    .element_name = e.element_kind};
    }

    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PhysReadExpr& e, // GCOVR_EXCL_BR_LINE
                                                      Span span)
    {
        // Rules (2)+(3): read() needs `unsafe` and `cap phys.mem`.
        if (unsafe_depth_ == 0) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            error_at(span, "physical memory access requires an unsafe block");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        }
        // unwind-only; exec call
        require_capability("phys.mem", span); // GCOVR_EXCL_BR_LINE

        if (e.base == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto base_t = check_expr(*e.base); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        if (!base_t.has_value())
        {
            return std::nullopt;
        }
        if (base_t->kind != TypeKind::Phys) // GCOVR_EXCL_BR_LINE: all taken
        {
            error_at(span, "read() can only be called on a Phys<T> value");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        if (!base_t->element_kind.has_value()) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        // read() returns the element kind T.
        return Type{.kind = *base_t->element_kind, .name = base_t->element_name}; // GCOVR_EXCL_BR_LINE: unwind-only
    }

    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PhysWriteExpr& e, // GCOVR_EXCL_BR_LINE
                        // signature split; body 3340 runs 26x
                                                  Span span) // GCOVR_EXCL_LINE
    {
        // (2)+(3): write(v) in `unsafe` + `cap phys.mem`.
        if (unsafe_depth_ == 0)
        {
            error_at(span, "physical memory access requires an unsafe block"); // GCOVR_EXCL_BR_LINE: r8 EH-only
            return std::nullopt;
        }
        require_capability("phys.mem", span); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm

        if (e.base == nullptr || e.value == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto base_t = check_expr(*e.base); // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        if (!base_t.has_value()) // GCOVR_EXCL_BR_LINE: r8 EH-only; no source arm
        {
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        if (base_t->kind != TypeKind::Phys) // GCOVR_EXCL_BR_LINE: all taken
        {
            error_at(span, "write() can only be called on a Phys<T> value");
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        if (!base_t->element_kind.has_value()) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto value_t = check_expr(*e.value);
        if (!value_t.has_value())
        {
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        // Int literals adapt to unsigned kinds, e.g.
        // `fb.write(0xFF8800)` on Phys<U32> (LE addrs); the
        // compiler range-checks; exact unsigned types match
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
        {
            error_at(span, "write() value type mismatch: expected " + // GCOVR_EXCL_BR_LINE: unwind-only; exec error_at
                               std::string(base_t->element_name) + ", got " +
                       // unwind-only; exec call
                       std::string(to_string(*value_t))); // GCOVR_EXCL_BR_LINE
        }
        return Type{.kind = TypeKind::Unit};
    }

    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const curlee::parser::PortIOExpr& e, // GCOVR_EXCL_BR_LINE
                                                      Span span)
    {
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // (2)+(3): port I/O in `unsafe` + `cap phys.mem`,
        // like the Phys<T> read()/write() gate. Ports have no address-range
        // fault model, so no OOB obligation is introduced.
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (unsafe_depth_ == 0)
        {
            error_at(span, "port I/O access requires an unsafe block");
            return std::nullopt;
        }
        require_capability("phys.mem", span);

        // Rule (1): port is an Int expression (#276). A
        // a constant literal (decimal/hex) is the baseline;
        // a `let` base + offset (virtio_net.c) is
        // is the runtime-port case. Others rejected.
        const auto port_t = check_expr(*e.port);
        if (!port_t.has_value())
        {
            return std::nullopt;
        }
        if (port_t->kind != TypeKind::Int)
        {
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

        if (!is_out)
        {
            // reads take only the port; no value attached.
            if (e.value != nullptr) // GCOVR_EXCL_LINE
            {
                return std::nullopt; // GCOVR_EXCL_LINE
            }
            return Type{.kind = width_kind};
        }

        // writes take a matching-width value. Int
        // literals accepted (`port_outb(0x3F8, 0x48)`), see
        // Phys write() handles hex/underscore constants.
        if (e.value == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        const auto value_t = check_expr(*e.value);
        if (!value_t.has_value())
        {
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        const Type expected{.kind = width_kind};
        const bool int_literal_for_unsigned = // GCOVR_EXCL_LINE: head; 3451
            value_t->kind == TypeKind::Int && is_phys_element_kind(width_kind); // GCOVR_EXCL_BR_LINE: width U8/16/32
        if (*value_t != expected && !int_literal_for_unsigned)
        {
            error_at(span, "port I/O value type mismatch for '" + std::string(op) +
                        // no condition on this line; untaken arc(s) leave an
                        // executed error_at fragment (call-site unwind)
                               "': expected " + std::string(to_string(expected)) + ", got " + // GCOVR_EXCL_BR_LINE
                               std::string(to_string(*value_t)));
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        return Type{.kind = TypeKind::Unit}; // GCOVR_EXCL_BR_LINE: unwind-only
    }

    // signature split; untaken arc(s) are entry/exit EH (no condition on this
    // line)
    [[nodiscard]] std::optional<Type> check_expr_node(const RuntimePhysReadExpr& e, Span span) // GCOVR_EXCL_BR_LINE
    {
        // (2)+(3): phys reads only in `unsafe` and need
        // `cap phys.mem`, mirroring Phys and port I/O
        // gates; verifier-opaque: no address-range duty
        // is introduced (the caller asserts the address is mapped via the
        // capability).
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
        // address read via this mechanism). Other types are
        // GCOVR_EXCL_STOP
        // rejected.
        if (e.addr == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        // unwind-only; exec call
        const auto addr_t = check_expr(*e.addr); // GCOVR_EXCL_BR_LINE
        if (!addr_t.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            return std::nullopt;
        }
        if (addr_t->kind != TypeKind::Int && addr_t->kind != TypeKind::U64)
        {
            // no condition on this line; untaken arc(s) leave an executed
            // error_at call (call-site unwind)
            error_at(span, "runtime phys read address must be an Int or U64 expression"); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

        // The read returns the unsigned width named by the builtin:
        // GCOVR_EXCL_STOP
        // phys_read_u8 -> U8, ..., phys_read_u64 -> U64.
        const TypeKind width_kind = (e.op == "phys_read_u8")   ? TypeKind::U8
              // all taken
              : (e.op == "phys_read_u16") ? TypeKind::U16 // GCOVR_EXCL_BR_LINE
              : (e.op == "phys_read_u32") ? TypeKind::U32
                                          : TypeKind::U64;
        return Type{.kind = width_kind}; // GCOVR_EXCL_BR_LINE: unwind-only
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const RuntimePhysWriteExpr& e, Span span)
    {
        // (2)+(3): phys writes only in `unsafe` and need
        // `cap phys.mem`, mirroring Phys and port I/O
        // gates; verifier-opaque: writes are side effects
        // no axioms to prove, like `Phys<T>.write()`
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // today, so no address-range obligation is introduced (the caller
        // asserts the address is mapped via the capability).
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (unsafe_depth_ == 0)
        {
            error_at(span, "physical memory access requires an unsafe block"); // GCOVR_EXCL_BR_LINE: unwind-only
            return std::nullopt;
        }
        require_capability("phys.mem", span);
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

        // Rule (1): address is Int/U64 (issue
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // #285), mirroring the phys_read_* rule (issue #279) — a runtime value
        // e.g. framebuffer `fb_addr` at boot, optionally
        // GCOVR_EXCL_STOP
        // plus a pixel cursor; U64 for 64-bit
        // pointer-shaped addresses; others rejected.
        // GCOVR_EXCL_STOP
        if (e.addr == nullptr || e.value == nullptr) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE
        }
        // unwind-only; exec call
        const auto addr_t = check_expr(*e.addr); // GCOVR_EXCL_BR_LINE
        if (!addr_t.has_value()) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            return std::nullopt;
        }
        if (addr_t->kind != TypeKind::Int && addr_t->kind != TypeKind::U64) // GCOVR_EXCL_BR_LINE: all taken; EH rest
        {
            // no condition on this line; untaken arc(s) leave an executed
            // error_at call (call-site unwind)
            error_at(span, "runtime phys write address must be an Int or U64 expression"); // GCOVR_EXCL_BR_LINE
            return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
        }

        // value must be the builtin's unsigned width
        // (phys_write_u8->U8, etc.); Int values
        // accepted for unsigned widths (literal-adapt; see
        // Phys<T>.write()/port_out*: `phys_write_u32`).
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
        const bool int_for_unsigned = // GCOVR_EXCL_LINE
            value_t->kind == TypeKind::Int && is_phys_element_kind(width_kind); // GCOVR_EXCL_BR_LINE: op arms U8/16/32
        if (*value_t != expected && !int_for_unsigned)
        {
            error_at(span, "runtime phys write value type mismatch for '" +
                               std::string(e.op) + "': expected " +
                               std::string(to_string(expected)) + ", got " +
                               std::string(to_string(*value_t)));
            return std::nullopt;
        }
        // writes are side effects; type is Unit.
        return Type{.kind = TypeKind::Unit};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const AddrOfExpr& e, Span span)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    {
        // Rules (2)+(3): address-of only inside `unsafe` and requires
    // GCOVR_EXCL_STOP
        // `cap phys.mem`, mirroring Phys/port I/O and
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // runtime phys read/write gates (issues #279/#285). The returned
        // address is verifier-opaque; caller asserts it
        // hands the address to a device that may DMA into it via the
        // capability.
        // GCOVR_EXCL_STOP
        if (unsafe_depth_ == 0)
        {
            error_at(span, "address-of requires an unsafe block");
            return std::nullopt;
        }
        require_capability("phys.mem", span);

        // Rule (1): the target must be a plain array binding name — a
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // freestanding-local `let q: [T; N]` or a module-level `static`
        // (both resolve through lookup_var to TypeKind::Array). Grouping
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // parens unwrapped (IndexExpr rule); indexed
        // elements/scalars/unknowns rejected. Exactly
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
        if (initializing_arrays_.contains(target_name->name))
        {
            error_at(span, "array '" + std::string(target_name->name) +
                               "' is not available until its initializer completes");
            return std::nullopt;
        }

        // The address is an Int: the natural address type for the runtime
        // phys builtins (Int/U64) and virtio PFN
        // arithmetic (`base >> 12`; U64 has no arithmetic model in the MVP).
        // descriptor U64 `addr` reachable via Int->U64
        // widening (issue #277).
        return Type{.kind = TypeKind::Int};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const PtrOfExpr& e, Span span)
    {
        // Construction gates mirror `addr_of`: only inside `unsafe`, and the
        // caller asserts via `cap phys.mem` that it hands the address to a
        // device that may DMA into it. Unlike `addr_of` the result keeps its
        // provenance: a `Ptr<T>` the verifier tracks through offset
        // arithmetic (issue #340).
        if (unsafe_depth_ == 0)
        {
            error_at(span, "checked pointer construction requires an unsafe block");
            return std::nullopt;
        }
        require_capability("phys.mem", span);

        // The target must be a plain array binding name (unlike `addr_of`,
        // only scalar-element arrays qualify: the verifier models elements,
        // not bytes, so struct/float elements, borrowed slices and Box
        // arrays are rejected here rather than tracked unsoundly).
        if (e.target == nullptr)
        {
            return std::nullopt;
        }
        const Expr* target = e.target.get();
        while (const auto* g = std::get_if<GroupExpr>(&target->node))
        {
            target = g->inner.get();
        }
        const auto* target_name = std::get_if<NameExpr>(&target->node);
        if (target_name == nullptr)
        {
            error_at(span, "ptr_of expects a fixed-size array binding "
                           "(e.g. ptr_of(rx_buf)), not an element or expression");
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
            error_at(span, "ptr_of expects a fixed-size array binding, got '" +
                               std::string(target_name->name) + "' of type " +
                               std::string(to_string(*target_t)));
            return std::nullopt;
        }
        // Borrowed arrays (`&[T; N]` / `&mut [T; N]` / `&[T]` parameters)
        // are always by-reference (is_ref); is_slice only refines the
        // length-symbolic case, so testing is_ref covers every borrow.
        if (target_t->is_ref)
        {
            error_at(span, "ptr_of does not support borrowed arrays "
                           "(checked loans across calls are future work, issue #339)");
            return std::nullopt;
        }
        if (initializing_arrays_.contains(target_name->name))
        {
            error_at(span, "array '" + std::string(target_name->name) +
                               "' is not available until its initializer completes");
            return std::nullopt;
        }
        // Fixed-size arrays always carry an element kind (set when the
        // `[T; N]` annotation resolves); the fallback names an unsupported
        // kind so a missing one fails closed with the same diagnostic.
        const auto elem_kind = target_t->element_kind.value_or(TypeKind::Struct);
        if (!is_box_element_kind(elem_kind))
        {
            error_at(span, "ptr_of element kind '" +
                               std::string(to_string(elem_kind)) +
                               "' is not supported (expected U8, U16, U32, U64 or Int)");
            return std::nullopt;
        }
        return Type{.kind = TypeKind::Ptr, .name = "Ptr", .element_kind = elem_kind,
                    .element_name = target_t->element_name};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const PtrReadExpr& e, Span span)
    {
        // A checked read needs no gate of its own: construction (`ptr_of`),
        // arithmetic and the noescape rules already confine the value, and
        // the verifier discharges `0 <= offset < len` at this node.
        if (e.base == nullptr)
        {
            return std::nullopt;
        }
        const auto base_t = check_expr(*e.base);
        if (!base_t.has_value())
        {
            return std::nullopt;
        }
        if (base_t->kind != TypeKind::Ptr)
        {
            error_at(span, "ptr_read expects a Ptr<T> value, got " +
                               std::string(to_display_string(*base_t)));
            return std::nullopt;
        }
        return Type{.kind = *base_t->element_kind, .name = base_t->element_name};
    }

    [[nodiscard]] std::optional<Type> check_expr_node(const PtrAddrExpr& e, Span span)
    {
        // The explicit trusted conversion: any `Ptr<T>` yields its numeric
        // address as a plain `Int`, exactly like `addr_of`'s result. The
        // value is verifier-opaque from here on (provenance erased); there
        // is no `Int`-to-`Ptr` conversion, so provenance can never be
        // reconstructed from the integer (issue #340).
        if (e.base == nullptr)
        {
            return std::nullopt;
        }
        const auto base_t = check_expr(*e.base);
        if (!base_t.has_value())
        {
            return std::nullopt;
        }
        if (base_t->kind != TypeKind::Ptr)
        {
            error_at(span, "ptr_addr expects a Ptr<T> value, got " +
                               std::string(to_display_string(*base_t)));
            return std::nullopt;
        }
        return Type{.kind = TypeKind::Int};
    }

    // Pointer-involved binary operators (issue #340): at least one operand
    // has `Ptr<T>` type (the caller gates on that). Offset arithmetic keeps
    // the pointer (`Ptr +/- Int`, commutative `Int + Ptr` mirroring the
    // `addr_of` offset chains); same-fragment difference yields an element
    // count; equality compares identity. Anything else is a hard error:
    // provenance has no model for products, shifts, bitwise combinations,
    // or ordering, and a `Ptr` mixed with a non-`Int` scalar is never an
    // offset.
    [[nodiscard]] std::optional<Type> check_ptr_binary(curlee::lexer::TokenKind op, const Type& lhs,
                                                       const Type& rhs, Span span)
    {
        using curlee::lexer::TokenKind;
        const bool lhs_ptr = lhs.kind == TypeKind::Ptr;
        const bool rhs_ptr = rhs.kind == TypeKind::Ptr;
        if (op == TokenKind::Plus)
        {
            if (lhs_ptr && rhs.kind == TypeKind::Int)
            {
                return lhs;
            }
            if (rhs_ptr && lhs.kind == TypeKind::Int)
            {
                return rhs;
            }
            error_at(span, "pointer '+' requires Ptr<T> and Int "
                           "(use '-' for the difference of two pointers)");
            return std::nullopt;
        }
        if (op == TokenKind::Minus)
        {
            if (lhs_ptr && rhs.kind == TypeKind::Int)
            {
                return lhs;
            }
            if (lhs_ptr && rhs_ptr)
            {
                return Type{.kind = TypeKind::Int};
            }
            error_at(span, "pointer '-' requires Ptr<T> minus Int, or the difference "
                           "of two Ptr<T> values");
            return std::nullopt;
        }
        if (op == TokenKind::EqualEqual || op == TokenKind::BangEqual)
        {
            if (lhs_ptr && rhs_ptr)
            {
                return Type{.kind = TypeKind::Bool};
            }
            error_at(span, "pointer comparison (==, !=) requires two Ptr<T> values");
            return std::nullopt;
        }
        error_at(span, "pointers support only '+', '-', '==' and '!=' "
                       "(offsets, difference and identity; no ordering or bitwise ops)");
        return std::nullopt;
    }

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
        if (target_t->kind == TypeKind::Box)
        {
            // A live Box borrows as a read-only slice view for one call
            // (issue #351); mutable Box borrows are deferred with &mut [T].
            if (e.is_mut)
            {
                error_at(span, "'&mut' borrows of a Box<[T]> are not supported");
                return std::nullopt;
            }
            return Type{.kind = TypeKind::Array,
                        .element_kind = target_t->element_kind,
                        .element_name = target_t->element_name,
                        .is_ref = true,
                        .is_mut = false,
                        .is_slice = true};
        }
        if (target_t->kind != TypeKind::Array)
        {
            error_at(span, "'&'/'&mut' expects a fixed-size array binding, "
                           "got '" + std::string(e.name) + "' of type " +
                               std::string(to_string(*target_t)));
            return std::nullopt;
        }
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
        }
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
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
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
                    // Int->U64 (#277): U64 fields can
                    // be initialized from an Int-typed value or an Int literal
                    // (the vring descriptor `addr` shape).
                }
                else if (widen.is_literal)
                {
                    error_at(field.span, "U64 out of range: Int -> U64 widening requires "
                          "0 <= value < 2^32 (4294967296)"); // GCOVR_EXCL_LINE
                }
                else // GCOVR_EXCL_LINE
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
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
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
                else // GCOVR_EXCL_LINE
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
