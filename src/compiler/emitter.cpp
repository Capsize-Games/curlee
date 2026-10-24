// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "emitter_helpers.h"
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/token.h>
#include <curlee/types/type.h>
#include <curlee/types/type_check.h>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace curlee::compiler
{
namespace
{

using curlee::diag::Diagnostic;
using curlee::diag::Severity;
using curlee::parser::AssignStmt;
using curlee::parser::BinaryExpr;
using curlee::parser::BlockStmt;
using curlee::parser::BoolExpr;
using curlee::parser::BreakStmt;
using curlee::parser::CallExpr;
using curlee::parser::ContinueStmt;
using curlee::parser::Expr;
using curlee::parser::ExprStmt;
using curlee::parser::Function;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::GhostLetStmt;
using curlee::parser::IfStmt;
using curlee::parser::IndexAssignStmt;
using curlee::parser::IndexExpr;
using curlee::parser::LetStmt;
using curlee::parser::MatchStmt;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::parser::ReturnStmt;
using curlee::parser::ScopedNameExpr;
using curlee::parser::Stmt;
using curlee::parser::StructLiteralExpr;
using curlee::parser::StructDecl;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;
using curlee::source::Span;
using curlee::vm::Chunk;
using curlee::vm::OpCode;
using curlee::vm::Value;
using emitter_detail::collect_member_chain;
using emitter_detail::error_at;
using emitter_detail::join_path;
using emitter_detail::strip_float_underscores;


static bool is_reserved_builtin_name(std::string_view name)
{
    static const std::unordered_set<std::string_view> reserved = {
        "print",           "__read_line",      "__tty_clear",      "__fs_read_text",
        "__fs_write_text", "__tty_write_at",   "__tty_flush",      "__rng_next_int",
        "__vec_new_int",   "__vec_len_int",    "__vec_push_int",   "__vec_get_int",
        "__vec_set_int",   "__vec_new_bool",   "__vec_len_bool",   "__vec_push_bool",
        "__vec_get_bool",  "__vec_set_bool",   "__set_new_int",    "__set_has_int",
        "__set_insert_int", // GCOVR_EXCL_LINE
    }; // GCOVR_EXCL_LINE
    return reserved.contains(name);
}




class Emitter
{
  public:
    void set_type_info(const types::TypeInfo* type_info) { type_info_ = type_info; }

    EmitResult run(const curlee::parser::Program& program)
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

        functions_.clear();
        for (const auto& f : program.functions)
        {
            if (functions_.contains(f.name))
            {
                diags_.push_back(error_at(f.span, "duplicate function declaration '" +
                                                      std::string(f.name) + "'"));
                return diags_;
            }
            functions_.emplace(f.name, &f);
        }

        structs_.clear();
        for (const auto& s : program.structs)
        {
            if (structs_.contains(s.name))
            {
                diags_.push_back(error_at(s.span, "duplicate struct declaration '" +
                                                      std::string(s.name) + "'"));
                return diags_;
            }
            structs_.emplace(s.name, &s);
        }

        enum_names_.clear();
        for (const auto& e : program.enums)
        {
            enum_names_.insert(e.name);
        }

        for (const auto& f : program.functions)
        {
            if (is_reserved_builtin_name(f.name))
            {
                diags_.push_back(error_at(f.span, "cannot declare builtin function '" +
                                                      std::string(f.name) + "'"));
                return diags_;
            }
        }

        // Extern functions have no VM implementation: their bodies are provided
        // at link time by the host boot stub/runtime (curlee build --link only).
        // Reject before emitting any bytecode so a program containing an extern
        // can never silently run it as an empty-body no-op.
        for (const auto& f : program.functions)
        {
            if (f.is_extern)
            {
                diags_.push_back(error_at(
                    f.span, "extern functions are not supported by the VM; use curlee build --link"));
                return diags_;
            }
        }

        // Ghost functions are verification-only: they are erased from codegen
        // and produce no bytecode. They cannot be `main` (the entry point must
        // be runnable), and they are simply skipped in the emit loop below.
        for (const auto& f : program.functions)
        {
            if (f.is_ghost && f.name == "main")
            {
                diags_.push_back(error_at(f.span, "ghost function cannot be 'main'"));
                return diags_;
            }
        }

        const Function* entry = find_main(program);
        if (entry == nullptr)
        {
            diags_.push_back(error_at({}, "no entry function 'main' found"));
            return diags_;
        }

        // Module-level mutable state (issue #287): allocate a global slot per
        // `static` and emit its one-time initializer at program start. The
        // slots occupy the LOW region of the VM's locals array (before any
        // function's locals), so they persist across the whole run and separate
        // function calls observe each other's mutations. Fixed-size array
        // statics (issue #300) get the same persistent slot, holding the
        // interpreted array buffer (the VM half of the freestanding
        // `static T name[N] = { ... };` emission); ArraySet mutates that
        // buffer in place, so cross-call persistence matches the scalar case.
        globals_.clear();
        std::uint16_t global_slot = 0;
        for (const auto& s : program.statics)
        {
            // Extern statics (issue #297) are freestanding-only: the VM has no
            // external code/linker, so the external-linkage contract (boot
            // assembly writing the symbol before the entry point runs) cannot
            // be honored — exactly like extern functions.
            if (s.is_extern)
            {
                diags_.push_back(
                    error_at(s.span, "extern statics are freestanding-only and not supported "
                                     "in the VM; use curlee build --link"));
                return diags_;
            }
            globals_.emplace(s.name, global_slot++);
        }
        for (const auto& s : program.statics)
        {
            if (s.type.is_array())
            {
                const auto* arr = std::get_if<ArrayLiteralExpr>(&s.value.node);
                if (arr != nullptr && arr->is_ingest)
                {
                    // The initializer span (not the whole declaration) so the
                    // VM-ceiling diagnostic points at `ingest(...)`.
                    emit_ingest_array_initializer(s.value.span, s.name, s.type, *arr,
                                                  globals_.at(s.name));
                }
                else if (arr != nullptr && arr->is_list)
                {
                    // A `const`/`static` array's list literal (this
                    // ticket): same per-element lowering as ingest, but
                    // each value is a compiled expression rather than a
                    // decoded constant.
                    const auto slot = globals_.at(s.name);
                    emit_list_array_initializer(s.value.span, s.name, s.type,
                                                *arr, slot);
                }
                else
                {
                    emit_array_initializer(s.span, s.name, s.type, s.value);
                    if (!diags_.empty())
                    {
                        return diags_;
                    }
                    chunk_.emit_local(OpCode::StoreLocal, globals_.at(s.name), s.span);
                }
            }
            else
            {
                emit_expr(s.value);
                if (!diags_.empty())
                {
                    return diags_;
                }
                chunk_.emit_local(OpCode::StoreLocal, globals_.at(s.name), s.span);
            }
            if (!diags_.empty())
            {
                return diags_;
            }
        }
        next_local_base_ = global_slot;

        // Emit main first so the VM entry point is ip=0.
        emit_function(*entry, /*is_main=*/true);
        for (const auto& f : program.functions)
        {
            if (f.name == "main")
            {
                continue;
            }
            if (f.is_ghost)
            {
                // Ghost functions produce no bytecode.
                continue;
            }
            emit_function(f, /*is_main=*/false);
        }

        if (!diags_.empty())
        {
            return diags_;
        }

        if (chunk_.code.size() > std::numeric_limits<std::uint32_t>::max())
        {
            diags_.push_back(error_at({}, "runnable bytecode exceeds the 32-bit address space"));
            return diags_;
        }

        for (const auto& [name, patches] : pending_calls_)
        {
            auto it = function_addrs_.find(name);
            // GCOVR_EXCL_START
            if (it == function_addrs_.end())
            {
                diags_.push_back(error_at({}, "unknown function '" + std::string(name) + "'"));
                continue;
            }
            // GCOVR_EXCL_STOP
            const auto addr = it->second;
            // GCOVR_EXCL_START
            if (addr > std::numeric_limits<std::uint32_t>::max())
            {
                diags_.push_back(error_at({}, "function too large for 32-bit address '" +
                                                  std::string(name) + "'"));
                continue;
            }
            // GCOVR_EXCL_STOP
            for (const auto pos : patches)
            {
                patch_u32(pos, static_cast<std::uint32_t>(addr));
            }
        }

        if (!diags_.empty()) // GCOVR_EXCL_LINE
        {
            return diags_; // GCOVR_EXCL_LINE
        }
        return chunk_;
    }

  private:
    Chunk chunk_;
    std::vector<Diagnostic> diags_;
    // Expression types recorded by the type checker; used only to select the
    // float opcodes (issue #305 phase F2). Null when the caller had no type
    // information (direct emitter unit tests).
    const types::TypeInfo* type_info_ = nullptr;
    // Id of the Expr currently being emitted; its node types do not carry the
    // id themselves, but TypeInfo is keyed by it.
    std::size_t current_expr_id_ = 0;
    std::unordered_map<std::string_view, std::uint16_t> locals_;
    // Slots handed out so far in the current function (parameters first).
    // A slot is never reused: a name leaving its scope drops only its
    // mapping in locals_, so a later `let` of the same name in a sibling or
    // enclosing scope gets a slot of its own.
    std::uint16_t slot_count_ = 0;
    // Module-level mutable state (issue #287): name -> VM local-slot. The slots
    // live in the low region of the locals array and persist across the whole
    // run (function locals start after them).
    std::unordered_map<std::string_view, std::uint16_t> globals_;

    // One entry per `while` currently being emitted (innermost last), for
    // `break`/`continue` (no labels, so only the innermost loop matters).
    // Both `break` and `continue` always emit a forward `Jump` with a
    // placeholder operand, collected here and patched once the loop's
    // emission knows the real address: `break_patches` to the loop's exit
    // (same address `exit_patch` below is patched to); `continue_patches`
    // to the loop's condition re-check (`loop_start`) for a hand-written
    // `while`, or to the start of `continue_step`'s bytecode for a
    // `for`-desugared one (see WhileStmt::continue_step) — `continue` must
    // still run that step, unlike a plain `while`'s `continue`.
    struct LoopCtx
    {
        std::vector<std::size_t> break_patches;
        std::vector<std::size_t> continue_patches;
    };
    std::vector<LoopCtx> loop_stack_;
    std::uint16_t local_base_ = 0;
    std::uint16_t next_local_base_ = 0;
    bool current_is_main_ = false;

    std::unordered_map<std::string_view, const Function*> functions_;
    std::unordered_map<std::string_view, const StructDecl*> structs_;
    std::unordered_set<std::string_view> enum_names_;

    std::unordered_set<std::string> imported_module_keys_;
    std::unordered_map<std::string_view, std::string> imported_module_aliases_;

    std::unordered_map<std::string_view, std::size_t> function_addrs_;
    std::unordered_map<std::string_view, std::vector<std::size_t>> pending_calls_;

    static const Function* find_main(const curlee::parser::Program& program)
    {
        for (const auto& f : program.functions)
        {
            if (f.name == "main")
            {
                return &f;
            }
        }
        return nullptr;
    }

    std::size_t ip() const { return chunk_.code.size(); }

    std::size_t emit_u32_placeholder(Span span)
    {
        const auto pos = chunk_.code.size();
        chunk_.emit_u32(0, span);
        return pos;
    }

    void patch_u32(std::size_t pos, std::uint32_t value)
    {
        for (unsigned byte = 0; byte < sizeof(value); ++byte)
        {
            chunk_.code[pos + byte] = static_cast<std::uint8_t>(value >> (byte * 8));
        }
    }

    std::uint16_t emit_string_constant(std::string_view value, Span span,
                                       std::string_view context)
    {
        const auto idx = chunk_.add_constant(Value::string_v(std::string(value)));
        if (idx > std::numeric_limits<std::uint16_t>::max())
        {
            diags_.push_back(error_at(span, std::string(context) + " constant index overflow"));
            return 0;
        }
        return static_cast<std::uint16_t>(idx);
    }

    void emit_enum_constructor(std::string_view enum_name, std::string_view variant_name,
                               const Expr* payload_expr, Span span)
    {
        if (payload_expr != nullptr)
        {
            emit_expr(*payload_expr);
            if (!diags_.empty())
            {
                return;
            }
        }

        const auto enum_idx = emit_string_constant(enum_name, span, "enum name");
        if (!diags_.empty())
        {
            return;
        }
        const auto variant_idx = emit_string_constant(variant_name, span, "enum variant");
        if (!diags_.empty())
        {
            return;
        }

        chunk_.emit(OpCode::MakeEnum, span);
        chunk_.emit_u16(enum_idx, span);
        chunk_.emit_u16(variant_idx, span);
        chunk_.code.push_back(payload_expr != nullptr ? 1 : 0);
        chunk_.spans.push_back(span);
    }

    std::uint16_t allocate_slot()
    {
        return static_cast<std::uint16_t>(local_base_ + slot_count_++);
    }

    // Runs `emit` as a nested lexical scope: a `let` inside it hides an
    // outer binding of the same name only until the scope ends.
    template <class F> void in_scope(F&& emit)
    {
        const auto outer = locals_;
        emit();
        locals_ = outer;
    }

    void emit_function(const Function& fn, bool is_main)
    {
        current_is_main_ = is_main;

        // Track function start address for calls.
        function_addrs_.emplace(fn.name, ip());

        // Allocate locals in a disjoint slot range per function to avoid clobbering
        // across calls without requiring VM local snapshots.
        locals_.clear();
        local_base_ = next_local_base_;
        slot_count_ = static_cast<std::uint16_t>(fn.params.size());

        if (is_main)
        {
            for (const auto& p : fn.params)
            {
                if (!p.type.is_capability)
                {
                    diags_.push_back(error_at(
                        p.type.span,
                        "main parameters are only supported for capability types (cap ...)"));
                    return;
                }
            }
        }

        // Parameters live in the first slots of this function's locals range.
        for (std::size_t i = 0; i < fn.params.size(); ++i)
        {
            const auto& p = fn.params[i];
            // Int/Bool plus the float widths (issue #305 phase F2) and the
            // unsigned widths (a by-reference array parameter's element
            // kind, e.g. `c: U8`, needs this to run in the VM at all).
            // Every value lives in one local slot exactly like Int/Bool;
            // unsigned-ness is a compile-time/verifier concept only (the
            // narrowing-store obligation), never a runtime-tagged
            // representation, matching how a U8 array element already
            // lowers to a plain Int Value. A struct or enum value is
            // likewise one Value (ValueKind::Struct/Enum already carry
            // their own fields/payload — see value.h) in one local slot;
            // no VM change was needed beyond accepting the type name here.
            const bool scalar_param =
                p.type.name == "Int" || p.type.name == "Bool" ||
                p.type.name == "F32" || p.type.name == "F64" ||
                p.type.name == "U8" || p.type.name == "U16" ||
                p.type.name == "U32" || p.type.name == "U64" ||
                structs_.contains(p.type.name) ||
                enum_names_.contains(p.type.name);
            // `&[T; N]` / `&mut [T; N]` (this ticket): the VM already passes
            // arrays by reference for free (Value::array_value is a
            // shared_ptr<ArrayValue>), so a ref-array parameter needs no
            // special-casing below — it is popped into its local slot by
            // the ordinary prologue exactly like a scalar parameter.
            if (!p.type.is_capability && !scalar_param && !p.type.is_ref)
            {
                diags_.push_back(
                    error_at(p.type.span, "parameter type not supported in runnable code: '" +
                                              std::string(p.type.name) + "'"));
                return;
            }

            const auto slot = static_cast<std::uint16_t>(local_base_ + i);
            locals_.emplace(p.name, slot);
        }

        if (is_main && !fn.params.empty())
        {
            // Entry point has no caller, so synthesize default capability values.
            // Capabilities are represented as Unit at runtime; authority is gated by the host
            // capability set passed to VM::run.
            for (std::size_t i = 0; i < fn.params.size(); ++i)
            {
                const auto& p = fn.params[i];
                const auto slot = static_cast<std::uint16_t>(local_base_ + i);
                chunk_.emit_constant(Value::unit_v(), p.span);
                chunk_.emit_local(OpCode::StoreLocal, slot, p.span);
            }
        }
        else
        {
            // Callee prologue: pop call arguments into parameter locals.
            // Call sites evaluate args left-to-right, so we pop into params right-to-left.
            for (std::size_t i = fn.params.size(); i > 0; --i)
            {
                const auto& p = fn.params[i - 1];
                const auto slot = static_cast<std::uint16_t>(local_base_ + (i - 1));
                chunk_.emit_local(OpCode::StoreLocal, slot, p.span);
            }
        }

        for (const auto& stmt : fn.body.stmts)
        {
            emit_stmt(stmt);
            if (!diags_.empty())
            {
                return;
            }
        }

        // Conservative implicit return (reachable if user omitted an explicit return).
        chunk_.emit_constant(Value::unit_v(), fn.span);
        chunk_.emit(is_main ? OpCode::Return : OpCode::Ret, fn.span);

        // Reserve this function's locals slot range.
        next_local_base_ = static_cast<std::uint16_t>(local_base_ + slot_count_);
    }

    void emit_stmt(const Stmt& stmt)
    {
        std::visit([&](const auto& node) { emit_stmt_node(node, stmt.span); }, stmt.node);
    }

    std::optional<std::uint16_t> find_slot(std::string_view name) const
    {
        if (const auto local = locals_.find(name); local != locals_.end())
        {
            return local->second;
        }
        if (const auto global = globals_.find(name); global != globals_.end())
        {
            return global->second;
        }
        return std::nullopt;
    }

    bool emit_named_slot(std::string_view name, OpCode op, Span span)
    {
        const auto slot = find_slot(name);
        if (!slot)
        {
            diags_.push_back(error_at(
                span,
                "unknown name '" + std::string(name) +
                    "' in runnable code"));
            return false;
        }
        chunk_.emit_local(op, *slot, span);
        return true;
    }

    void emit_stmt_node(const LetStmt& stmt, Span span)
    {
        // Fixed-size arrays (issue #300, the VM half of #278): `let q: [T; N] =
        // [v; N];` lowers to a repeat-value + count + element-name ArrayNew
        // pushed into a normal local slot. The interpreted buffer mutates in
        // place through ArraySet, mirroring the freestanding C array.
        if (stmt.type.is_array())
        {
            // A list literal (this ticket) needs its slot reserved BEFORE
            // lowering, since each element's ArraySet loads the array back
            // from that slot (the ingest-array pattern); the repeat form
            // leaves the value on the stack for a StoreLocal after.
            const auto* arr = std::get_if<ArrayLiteralExpr>(&stmt.value.node);
            if (arr != nullptr && arr->is_list)
            {
                const auto slot = allocate_slot();
                locals_.insert_or_assign(stmt.name, slot);
                emit_list_array_initializer(span, stmt.name, stmt.type, *arr,
                                            slot);
                return;
            }
            emit_array_initializer(span, stmt.name, stmt.type, stmt.value);
            if (!diags_.empty())
            {
                return;
            }
            const auto slot = allocate_slot();
            locals_.insert_or_assign(stmt.name, slot);
            chunk_.emit_local(OpCode::StoreLocal, slot, span);
            return;
        }

        emit_expr(stmt.value);
        if (!diags_.empty())
        {
            return;
        }

        const auto slot = allocate_slot();
        locals_.insert_or_assign(stmt.name, slot);
        chunk_.emit_local(OpCode::StoreLocal, slot, span);
    }

    void emit_stmt_node(const GhostLetStmt&, Span)
    {
        // Ghost snapshots are verification-only and produce no runtime code:
        // erase the statement from the bytecode (the verifier has already
        // discharged any obligations referencing it).
    }

    void emit_stmt_node(const IndexAssignStmt& stmt, Span span)
    {
        if (!stmt.field.empty())
        {
            emit_struct_array_field_assign(stmt, span);
            return;
        }

        // `arr[i] = v;` mutates an array element (issue #300): load the array
        // binding (local or static global slot), evaluate the index and the
        // value, then ArraySet — which bounds-checks at the access site, the
        // VM's runtime mirror of the verifier's per-access obligation.
        if (!emit_named_slot(stmt.name, OpCode::LoadLocal, span))
        {
            return;
        }

        emit_expr(stmt.index);
        if (!diags_.empty())
        {
            return;
        }
        emit_expr(stmt.value);
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit(OpCode::ArraySet, span);
        // ArraySet is an expression-shaped VM primitive and leaves Unit on the
        // operand stack. Index assignment is a statement, so discard that
        // result. Otherwise every assignment leaks a Unit into its caller's
        // stack frame and a later inline expression can consume the stale
        // value (issue #303).
        chunk_.emit(OpCode::Pop, span);
    }

    // `arr[i]`, loaded onto the stack (LoadLocal + index + ArrayGet) —
    // the read half of a struct array field's read-modify-write below.
    bool emit_array_element_load(std::string_view array_name,
                                 const Expr& index, Span span)
    {
        if (!emit_named_slot(array_name, OpCode::LoadLocal, span))
        {
            return false;
        }
        emit_expr(index);
        if (!diags_.empty())
        {
            return false;
        }
        chunk_.emit(OpCode::ArrayGet, span);
        return true;
    }

    // Allocates a fresh (unnamed) scratch local slot and stores the
    // current top-of-stack value into it, returning the slot — there is
    // no stack-duplication opcode, so a value needed again later (after
    // the array and index are reloaded) is parked here instead.
    std::uint16_t emit_scratch_store(Span span)
    {
        const auto slot = allocate_slot();
        chunk_.emit_local(OpCode::StoreLocal, slot, span);
        return slot;
    }

    // Given the struct is already on the stack (emit_array_element_load),
    // replaces `field_name` with `value_expr`'s value (SetField) and
    // parks the updated struct in a scratch slot.
    std::optional<std::uint16_t> emit_set_field_and_scratch(
        std::string_view field_name, const Expr& value_expr, Span span)
    {
        emit_expr(value_expr);
        if (!diags_.empty())
        {
            return std::nullopt;
        }
        const auto field_idx =
            emit_string_constant(field_name, span, "struct field");
        if (!diags_.empty())
        {
            return std::nullopt;
        }
        chunk_.emit(OpCode::SetField, span);
        chunk_.emit_u16(field_idx, span);
        return emit_scratch_store(span);
    }

    // `arr[i].field = v;`'s updated struct element, parked in a scratch
    // slot (see emit_set_field_and_scratch) — nullopt once a diagnostic
    // has already been pushed by either half.
    std::optional<std::uint16_t> emit_updated_struct_field(
        const IndexAssignStmt& stmt, Span span)
    {
        if (!emit_array_element_load(stmt.name, stmt.index, span))
        {
            return std::nullopt;
        }
        return emit_set_field_and_scratch(stmt.field, stmt.value, span);
    }

    // `arr[i].field = v;` on an array of structs: computes the updated
    // element (emit_updated_struct_field), then writes it back
    // (ArraySet) — bounds-checked at both the read and the write, same
    // as the scalar path. ArraySet needs the array and index loaded
    // again (see emit_scratch_store's own comment); the index expression
    // is evaluated twice, sound for the side-effect-free arithmetic this
    // fragment supports.
    void emit_struct_array_field_assign(const IndexAssignStmt& stmt, Span span)
    {
        auto scratch_slot = emit_updated_struct_field(stmt, span);
        if (!scratch_slot.has_value())
        {
            return;
        }
        if (!emit_named_slot(stmt.name, OpCode::LoadLocal, span))
        {
            return;
        }
        emit_expr(stmt.index);
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit_local(OpCode::LoadLocal, *scratch_slot, span);
        chunk_.emit(OpCode::ArraySet, span);
        chunk_.emit(OpCode::Pop, span);
    }

    void emit_stmt_node(const AssignStmt& stmt, Span span)
    {
        // `x = expr;` reassigns an existing binding: evaluate the RHS, then
        // StoreLocal into the binding's existing slot (a `let` would allocate
        // a NEW slot; an assignment reuses the slot so loop-carried mutation
        // works and the VM's StoreLocal overwrites the slot in place). A
        // module-level static (issue #287) stores into its persistent global
        // slot.
        emit_expr(stmt.value);
        if (!diags_.empty())
        {
            return;
        }

        emit_named_slot(stmt.name, OpCode::StoreLocal, span);
    }

    void emit_stmt_node(const ReturnStmt& stmt, Span span)
    {
        if (stmt.value.has_value())
        {
            emit_expr(*stmt.value);
        }
        else
        {
            chunk_.emit_constant(Value::unit_v(), span);
        }
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit(current_is_main_ ? OpCode::Return : OpCode::Ret, span);
    }

    void emit_stmt_node(const ExprStmt& stmt, Span span)
    {
        emit_expr(stmt.expr);
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit(OpCode::Pop, span);
    }

    // Emits `block`'s statements in a scope of their own, stopping at the
    // first diagnostic.
    void emit_scoped_block(const curlee::parser::Block& block)
    {
        in_scope(
            [&]
            {
                for (const auto& nested : block.stmts)
                {
                    emit_stmt(nested);
                    if (!diags_.empty())
                    {
                        return;
                    }
                }
            });
    }

    void emit_stmt_node(const BlockStmt& stmt, Span)
    {
        emit_scoped_block(*stmt.block);
    }

    void emit_stmt_node(const UnsafeStmt& stmt, Span)
    {
        emit_scoped_block(*stmt.body);
    }

    void emit_stmt_node(const IfStmt& stmt, Span)
    {
        emit_expr(stmt.cond);
        if (!diags_.empty())
        {
            return;
        }

        chunk_.emit(OpCode::JumpIfFalseLong, stmt.cond.span);
        const auto else_patch = emit_u32_placeholder(stmt.cond.span);

        emit_scoped_block(*stmt.then_block);
        if (!diags_.empty())
        {
            return;
        }

        if (stmt.else_block != nullptr)
        {
            chunk_.emit(OpCode::JumpLong, stmt.cond.span);
            const auto end_patch = emit_u32_placeholder(stmt.cond.span);

            patch_u32(else_patch, static_cast<std::uint32_t>(ip()));
            emit_scoped_block(*stmt.else_block);
            if (!diags_.empty())
            {
                return;
            }
            patch_u32(end_patch, static_cast<std::uint32_t>(ip()));
        }
        else
        {
            patch_u32(else_patch, static_cast<std::uint32_t>(ip()));
        }
    }

    void emit_stmt_node(const WhileStmt& stmt, Span)
    {
        const auto loop_start = ip();

        emit_expr(stmt.cond);
        if (!diags_.empty())
        {
            return;
        }

        chunk_.emit(OpCode::JumpIfFalseLong, stmt.cond.span);
        const auto exit_patch = emit_u32_placeholder(stmt.cond.span);

        loop_stack_.push_back(LoopCtx{});
        emit_scoped_block(*stmt.body);
        if (!diags_.empty())
        {
            loop_stack_.pop_back();
            return;
        }

        // `continue` targets `continue_step`'s start if there is one
        // (still unpatched at loop_start above), else `loop_start` itself.
        const auto continue_target = emit_continue_step(stmt, loop_start);

        const LoopCtx ctx = loop_stack_.back();
        loop_stack_.pop_back();
        for (const auto patch : ctx.continue_patches)
        {
            patch_u32(patch, static_cast<std::uint32_t>(continue_target));
        }

        chunk_.emit(OpCode::JumpLong, stmt.cond.span);
        chunk_.emit_u32(static_cast<std::uint32_t>(loop_start), stmt.cond.span);
        const auto exit_target = static_cast<std::uint32_t>(ip());
        patch_u32(exit_patch, exit_target);
        for (const auto patch : ctx.break_patches)
        {
            patch_u32(patch, exit_target);
        }
    }

    // Emits `continue_step` (if `stmt` has one) and returns the address
    // `continue` should target: `continue_step`'s start, or `loop_start`
    // when there is no step (a hand-written `while`).
    std::size_t emit_continue_step(
        const WhileStmt& stmt, std::size_t loop_start)
    {
        if (stmt.continue_step == nullptr)
        {
            return loop_start;
        }
        const auto step_start = ip();
        for (const auto& s : stmt.continue_step->stmts)
        {
            emit_stmt(s);
        }
        return step_start;
    }

    void emit_stmt_node(const BreakStmt&, Span span)
    {
        chunk_.emit(OpCode::JumpLong, span);
        loop_stack_.back().break_patches.push_back(emit_u32_placeholder(span));
    }

    void emit_stmt_node(const ContinueStmt&, Span span)
    {
        chunk_.emit(OpCode::JumpLong, span);
        loop_stack_.back().continue_patches.push_back(
            emit_u32_placeholder(span));
    }

    void emit_stmt_node(const MatchStmt& stmt, Span)
    {
        emit_expr(stmt.value);
        if (!diags_.empty())
        {
            return;
        }

        const auto match_slot = allocate_slot();
        chunk_.emit_local(OpCode::StoreLocal, match_slot, stmt.value.span);

        const auto locals_before_match = locals_;
        std::vector<std::size_t> end_patches;

        for (const auto& arm : stmt.arms)
        {
            locals_ = locals_before_match;

            const auto enum_idx =
                emit_string_constant(arm.pattern.enum_name, arm.pattern.span, "match enum");
            if (!diags_.empty())
            {
                return;
            }
            const auto variant_idx =
                emit_string_constant(arm.pattern.variant_name, arm.pattern.span, "match variant");
            if (!diags_.empty())
            {
                return;
            }

            chunk_.emit_local(OpCode::LoadLocal, match_slot, arm.pattern.span);
            chunk_.emit(OpCode::EnumIs, arm.pattern.span);
            chunk_.emit_u16(enum_idx, arm.pattern.span);
            chunk_.emit_u16(variant_idx, arm.pattern.span);

            chunk_.emit(OpCode::JumpIfFalseLong, arm.pattern.span);
            const auto next_arm_patch = emit_u32_placeholder(arm.pattern.span);

            if (arm.pattern.payload_name.has_value())
            {
                const auto payload_slot = allocate_slot();
                const auto inserted = locals_.emplace(*arm.pattern.payload_name, payload_slot);
                if (!inserted.second)
                {
                    diags_.push_back(error_at(
                        arm.pattern.span,
                        "duplicate match payload binding '" +
                            std::string(*arm.pattern.payload_name) + "' in runnable code"));
                    return;
                }

                chunk_.emit_local(OpCode::LoadLocal, match_slot, arm.pattern.span);
                chunk_.emit(OpCode::EnumUnwrap, arm.pattern.span);
                chunk_.emit_u16(enum_idx, arm.pattern.span);
                chunk_.emit_u16(variant_idx, arm.pattern.span);
                chunk_.emit_local(OpCode::StoreLocal, payload_slot, arm.pattern.span);
            }

            if (arm.body == nullptr)
            {
                diags_.push_back(error_at(arm.span, "match arm body missing in runnable code"));
                return;
            }

            for (const auto& nested : arm.body->stmts)
            {
                emit_stmt(nested);
                if (!diags_.empty())
                {
                    return;
                }
            }

            chunk_.emit(OpCode::JumpLong, arm.span);
            end_patches.push_back(emit_u32_placeholder(arm.span));
            patch_u32(next_arm_patch, static_cast<std::uint32_t>(ip()));
        }

        locals_ = locals_before_match;
        for (const auto patch : end_patches)
        {
            patch_u32(patch, static_cast<std::uint32_t>(ip()));
        }
    }

    // Fixed-size array initializer (issue #300): `[v; N]` in a `let`/`static`
    // position evaluates the repeat value once, pushes the count, then emits
    // ArrayNew with a string constant naming the element type. The freestanding
    // target requires the same "repeat literal only" shape, so a non-repeat
    // initializer is rejected identically here.
    void emit_array_initializer(Span span, std::string_view name,
                                const curlee::parser::TypeName& type, const Expr& value)
    {
        const auto* arr = std::get_if<ArrayLiteralExpr>(&value.node);
        if (arr != nullptr && arr->is_ingest)
        {
            // `ingest(...)` is only legal as a module-level static array
            // initializer (issue #311 §4.1) and is lowered by
            // emit_ingest_array_initializer; a `let` can never reach here.
            diags_.push_back(error_at(span, "ingest is only allowed as a module-level static "
                                            "array initializer"));
            return;
        }
        if (arr == nullptr || arr->value == nullptr)
        {
            diags_.push_back(error_at(span, "array '" + std::string(name) +
                                                "': initializer must be an array repeat "
                                                "literal [v; N]"));
            return;
        }

        emit_expr(*arr->value);
        if (!diags_.empty())
        {
            return;
        }

        // The count is a plain decimal string (the parser folds define-based
        // lengths and strips underscores); the type checker guarantees it is a
        // positive integer, so this is defense in depth.
        std::uint64_t count = 0;
        bool count_ok = false;
        try
        {
            count = std::stoull(arr->count_lexeme);
            count_ok = true;
        }
        catch (const std::exception&)
        {
            count_ok = false;
        }
        if (!count_ok || count == 0)
        {
            diags_.push_back(error_at(span, "array '" + std::string(name) +
                                                "': invalid length '" + arr->count_lexeme + "'"));
            return;
        }
        if (count > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        {
            diags_.push_back(error_at(span, "array '" + std::string(name) +
                                                "': length exceeds the VM's 64-bit limit"));
            return;
        }

        const auto elem_idx = emit_string_constant(type.name, span, "array element type");
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(count)), span);
        chunk_.emit(OpCode::ArrayNew, span);
        chunk_.emit_u16(elem_idx, span);
    }

    // Ingestion lowering for a module-level static array (issue #311).
    //
    // **VM element ceiling — the recorded decision (spec §4.4).** Constants
    // emitted here are: fill value (1) + count (1) + element-name string (1) +
    // index and value per element (2N), i.e. `3 + 2N`. `Chunk::emit_constant`
    // encodes the index with `emit_u16`, so the constant pool addresses 65536
    // entries and the index would otherwise wrap SILENTLY. Both are enforced as
    // a checked diagnostic here:
    //
    //     N <= (65536 - 3) / 2 == 32766
    //
    // That is strictly below the reader's 65536-element cap, so on the VM path
    // this ceiling — not the cap — is the binding limit. The alternative (a
    // bulk constant-array opcode, or widening the constant index) would change
    // the bytecode layout, which is a documented NON-guarantee, and would
    // withdraw the "no bytecode layout change" claim pending a compatibility
    // review. Phase I-A accepts the ceiling instead: no new opcode, no change
    // to `internal_vm_bytecode_layout`, `bundle.format_version` stays 1.
    void emit_ingest_array_initializer(Span span, std::string_view name,
                                       const curlee::parser::TypeName& type,
                                       const ArrayLiteralExpr& arr, std::uint16_t slot)
    {
        constexpr std::uint64_t kVmConstantCeiling = (65536 - 3) / 2; // 32766
        const std::uint64_t count = arr.ingest_elements.size();
        if (count == 0)
        {
            diags_.push_back(error_at(span, "array '" + std::string(name) +
                                                "': ingest initializer was not resolved"));
            return;
        }
        if (count > kVmConstantCeiling)
        {
            diags_.push_back(error_at(span, "ingest: " + std::to_string(count) +
                                                " elements exceeds the VM constant-pool "
                                                "ceiling of " +
                                                std::to_string(kVmConstantCeiling) +
                                                " for this lowering"));
            return;
        }

        chunk_.emit_constant(Value::int_v(0), span);
        chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(count)), span);
        const auto elem_idx = emit_string_constant(type.name, span, "array element type");
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit(OpCode::ArrayNew, span);
        chunk_.emit_u16(elem_idx, span);
        chunk_.emit_local(OpCode::StoreLocal, slot, span);

        for (std::size_t i = 0; i < arr.ingest_elements.size(); ++i)
        {
            chunk_.emit_local(OpCode::LoadLocal, slot, span);
            chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(i)), span);
            chunk_.emit_constant(
                Value::int_v(static_cast<std::int64_t>(arr.ingest_elements[i])), span);
            chunk_.emit(OpCode::ArraySet, span);
            // Keep synthesized ingest initialization stack-neutral for the
            // same reason as a source-level index-assignment statement.
            chunk_.emit(OpCode::Pop, span);
        }
    }

    // List-literal lowering (this ticket): the same ArrayNew + per-element
    // ArraySet shape as emit_ingest_array_initializer, but each element is
    // an arbitrary compiled expression rather than a decoded ingest
    // constant, so it needs `emit_expr`, not a `Value::int_v` constant.
    // Shares the ingest lowering's own VM constant-pool ceiling reasoning
    // (issue #311's kVmConstantCeiling): each element still costs one
    // LoadLocal + one index constant + ArraySet + Pop.
    void emit_list_array_initializer(Span span, std::string_view name,
                                     const curlee::parser::TypeName& type,
                                     const ArrayLiteralExpr& arr,
                                     std::uint16_t slot)
    {
        std::vector<std::int64_t> literal_values;
        literal_values.reserve(arr.list_elements.size());
        bool all_integer_literals = true;
        for (const auto& element : arr.list_elements)
        {
            const auto* integer = std::get_if<curlee::parser::IntExpr>(&element.node);
            const auto value = integer == nullptr
                                   ? std::nullopt
                                   : int_literal_value(integer->lexeme);
            if (!value.has_value())
            {
                all_integer_literals = false;
                break;
            }
            literal_values.push_back(static_cast<std::int64_t>(*value));
        }

        if (all_integer_literals)
        {
            std::string packed;
            packed.reserve(literal_values.size() * sizeof(std::int64_t));
            for (const auto value : literal_values)
            {
                const auto bits = static_cast<std::uint64_t>(value);
                for (unsigned byte = 0; byte < sizeof(value); ++byte)
                {
                    packed.push_back(static_cast<char>(bits >> (byte * 8)));
                }
            }
            const auto type_idx = emit_string_constant(type.name, span,
                                                       "array element type");
            const auto packed_idx = emit_string_constant(packed, span,
                                                         "array literal data");
            if (!diags_.empty())
            {
                return;
            }
            chunk_.emit(OpCode::ArrayFromPacked, span);
            chunk_.emit_u16(type_idx, span);
            chunk_.emit_u16(packed_idx, span);
            chunk_.emit_local(OpCode::StoreLocal, slot, span);
            return;
        }

        constexpr std::uint64_t kVmConstantCeiling = (65536 - 3) / 2; // 32766
        const std::uint64_t count = arr.list_elements.size();
        if (count > kVmConstantCeiling)
        {
            const std::string n(name);
            const std::string msg =
                "array '" + n + "': " + std::to_string(count) +
                " elements exceeds the VM constant-pool ceiling of " +
                std::to_string(kVmConstantCeiling) + " for this lowering";
            diags_.push_back(error_at(span, msg));
            return;
        }

        chunk_.emit_constant(Value::int_v(0), span);
        const auto count_i = static_cast<std::int64_t>(count);
        chunk_.emit_constant(Value::int_v(count_i), span);
        const auto elem_idx =
            emit_string_constant(type.name, span, "array element type");
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit(OpCode::ArrayNew, span);
        chunk_.emit_u16(elem_idx, span);
        chunk_.emit_local(OpCode::StoreLocal, slot, span);

        for (std::size_t i = 0; i < arr.list_elements.size(); ++i)
        {
            chunk_.emit_local(OpCode::LoadLocal, slot, span);
            const auto idx_i = static_cast<std::int64_t>(i);
            chunk_.emit_constant(Value::int_v(idx_i), span);
            emit_expr(arr.list_elements[i]);
            if (!diags_.empty())
            {
                return;
            }
            chunk_.emit(OpCode::ArraySet, span);
            chunk_.emit(OpCode::Pop, span);
        }
    }

    void emit_expr(const Expr& expr)
    {
        // Node types do not carry their own id; TypeInfo is keyed by it.
        current_expr_id_ = expr.id;
        std::visit([&](const auto& node) { emit_expr_node(node, expr.span); }, expr.node);
    }

    // The value of an integer literal as written: decimal, or `0x` hex,
    // either with `_` separators (`0xFD00_0000`, `1_000`) — the forms the
    // verifier and the emitted C already accept. nullopt when it does not
    // fit an int64.
    static std::optional<long long> int_literal_value(std::string_view lexeme)
    {
        std::string digits;
        for (const char c : lexeme)
        {
            if (c != '_')
            {
                digits.push_back(c);
            }
        }
        int base = 10;
        if (digits.size() > 2 && digits[0] == '0' &&
            (digits[1] == 'x' || digits[1] == 'X'))
        {
            base = 16;
            digits.erase(0, 2);
        }
        long long value = 0;
        const auto end = digits.data() + digits.size();
        const auto [ptr, ec] = std::from_chars(digits.data(), end, value, base);
        if (ec != std::errc{} || ptr != end)
        {
            return std::nullopt;
        }
        return value;
    }

    void emit_expr_node(const curlee::parser::IntExpr& expr, Span span)
    {
        const auto value = int_literal_value(expr.lexeme);
        if (!value.has_value())
        {
            diags_.push_back(error_at(span, "integer literal '" +
                                                std::string(expr.lexeme) +
                                                "' does not fit a 64-bit "
                                                "signed integer"));
            return;
        }
        chunk_.emit_constant(Value::int_v(*value), span);
    }

    // True when the expression's checked type is F32/F64 (issue #305). With no
    // TypeInfo (direct emitter unit tests) the fallback recognises a float
    // literal, or a unary/binary/grouping expression built from one; a
    // float-typed *name* is only recognised through TypeInfo.
    [[nodiscard]] bool is_float_expr(const Expr& expr) const
    {
        if (type_info_ != nullptr)
        {
            const auto t = type_info_->type_of(expr.id);
            if (t.has_value())
            {
                return types::is_float_kind(t->kind);
            }
        }

        return std::visit(
            [this](const auto& node) -> bool
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node, curlee::parser::FloatExpr>)
                {
                    return true;
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
                {
                    return node.inner != nullptr && is_float_expr(*node.inner);
                }
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
                {
                    return node.rhs != nullptr && is_float_expr(*node.rhs);
                }
                else if constexpr (std::is_same_v<Node, BinaryExpr>)
                {
                    return (node.lhs != nullptr && is_float_expr(*node.lhs)) ||
                           (node.rhs != nullptr && is_float_expr(*node.rhs));
                }
                else
                {
                    return false;
                }
            },
            expr.node);
    }

    // A float literal's width comes from its contextual type (the checker
    // records F32/F64 for the literal, defaulting to F64 with no float
    // context). The payload is parsed at the literal's own width so no double
    // rounding can occur, then stored (F32 already rounded to binary32).
    void emit_expr_node(const curlee::parser::FloatExpr& expr, Span span)
    {
        bool as_f32 = false;
        if (type_info_ != nullptr)
        {
            // The literal's contextual type was recorded against the enclosing
            // Expr's id (emit_expr sets current_expr_id_ before dispatching).
            const auto t = type_info_->type_of(current_expr_id_);
            as_f32 = t.has_value() && t->kind == types::TypeKind::F32;
        }

        const std::string text = strip_float_underscores(expr.lexeme);
        if (as_f32)
        {
            const float value = std::strtof(text.c_str(), nullptr);
            if (!std::isfinite(value))
            {
                diags_.push_back(error_at(span, "float literal '" + std::string(expr.lexeme) +
                                                    "' is not a finite F32 value"));
                return;
            }
            chunk_.emit_constant(Value::f32_v(value), span);
            return;
        }

        const double value = std::strtod(text.c_str(), nullptr);
        if (!std::isfinite(value))
        {
            diags_.push_back(error_at(span, "float literal '" + std::string(expr.lexeme) +
                                                "' is not a finite F64 value"));
            return;
        }
        chunk_.emit_constant(Value::f64_v(value), span);
    }

    void emit_expr_node(const BoolExpr& expr, Span span)
    {
        chunk_.emit_constant(Value::bool_v(expr.value), span);
    }

    [[nodiscard]] static std::optional<std::string> decode_string_literal(std::string_view lexeme,
                                                                          std::string& error)
    {
        if (lexeme.size() < 2 || lexeme.front() != '"' || lexeme.back() != '"')
        {
            error = "malformed string literal";
            return std::nullopt;
        }

        std::string out;
        out.reserve(lexeme.size() - 2);
        for (std::size_t i = 1; i + 1 < lexeme.size(); ++i)
        {
            const char c = lexeme[i];
            if (c != '\\')
            {
                out.push_back(c);
                continue;
            }

            if (i + 1 >= lexeme.size() - 1)
            {
                error = "unterminated escape in string literal";
                return std::nullopt;
            }

            const char esc = lexeme[++i];
            switch (esc)
            {
            case 'n':
                out.push_back('\n');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case '\\':
                out.push_back('\\');
                break;
            case '"':
                out.push_back('"');
                break;
            default:
                error = std::string("unsupported escape \\") + esc + "'";
                return std::nullopt;
            }
        }

        return out;
    }

    void emit_expr_node(const curlee::parser::StringExpr& expr, Span span)
    {
        std::string err;
        auto decoded = decode_string_literal(expr.lexeme, err);
        if (!decoded.has_value())
        {
            diags_.push_back(error_at(span, err));
            return;
        }
        chunk_.emit_constant(Value::string_v(std::move(*decoded)), span);
    }

    void emit_expr_node(const NameExpr& expr, Span span)
    {
        const auto slot = find_slot(expr.name);
        if (!slot)
        {
            diags_.push_back(error_at(
                span, "unknown name '" + std::string(expr.name) + "'"));
            return;
        }
        chunk_.emit_local(OpCode::LoadLocal, *slot, span);
    }

    void emit_expr_node(const MemberExpr& expr, Span span)
    {
        if (expr.base == nullptr)
        {
            diags_.push_back(error_at(span, "invalid member access in runnable code"));
            return;
        }

        emit_expr(*expr.base);
        if (!diags_.empty())
        {
            return;
        }

        const auto field_idx = emit_string_constant(expr.member, span, "struct field");
        if (!diags_.empty())
        {
            return;
        }

        chunk_.emit(OpCode::GetField, span);
        chunk_.emit_u16(field_idx, span);
    }

    void emit_expr_node(const ScopedNameExpr& expr, Span span)
    {
        emit_enum_constructor(expr.lhs, expr.rhs, nullptr, span);
    }

    void emit_expr_node(const StructLiteralExpr& expr, Span span)
    {
        const auto struct_it = structs_.find(expr.type_name);
        if (struct_it == structs_.end())
        {
            diags_.push_back(error_at(span, "unknown struct '" + std::string(expr.type_name) +
                                                "' in runnable code"));
            return;
        }

        const auto* decl = struct_it->second;
        std::unordered_map<std::string_view, const curlee::parser::StructLiteralExprField*>
            provided_fields;
        provided_fields.reserve(expr.fields.size());
        for (const auto& field : expr.fields)
        {
            const auto [_, inserted] = provided_fields.emplace(field.name, &field);
            if (!inserted)
            {
                diags_.push_back(error_at(field.span, "duplicate field '" + std::string(field.name) +
                                                          "' in struct literal"));
                return;
            }
        }

        std::unordered_set<std::string_view> declared_fields;
        declared_fields.reserve(decl->fields.size());
        for (const auto& field : decl->fields)
        {
            declared_fields.insert(field.name);
        }

        for (const auto& field : expr.fields)
        {
            if (!declared_fields.contains(field.name))
            {
                diags_.push_back(error_at(field.span, "unknown field '" + std::string(field.name) +
                                                          "' for struct '" +
                                                      std::string(expr.type_name) + "'"));
                return;
            }
        }

        if (decl->fields.size() != expr.fields.size())
        {
            diags_.push_back(error_at(span, "struct literal for '" + std::string(expr.type_name) +
                                                "' has incorrect field count"));
            return;
        }

        if (decl->fields.size() > std::numeric_limits<std::uint16_t>::max())
        {
            diags_.push_back(
                error_at(span, "struct field count exceeds 16-bit runnable bytecode limit"));
            return;
        }

        for (const auto& declared : decl->fields)
        {
            const auto literal_field_it = provided_fields.find(declared.name);
            // Unreachable with current invariants: we already validated that every
            // literal field name is declared and the field counts are equal.
            // Keeping this diagnostic as a defensive guard for future parser/AST changes.
            // GCOVR_EXCL_START
            if (literal_field_it == provided_fields.end())
            {
                diags_.push_back(error_at(span, "missing field '" + std::string(declared.name) +
                                                    "' in struct literal for '" +
                                                std::string(expr.type_name) + "'"));
                return;
            }
            // GCOVR_EXCL_STOP

            const auto* literal_field = literal_field_it->second;
            if (literal_field->value == nullptr)
            {
                diags_.push_back(error_at(literal_field->span,
                                          "missing struct field value in runnable code"));
                return;
            }

            emit_expr(*literal_field->value);
            if (!diags_.empty())
            {
                return;
            }
        }

        const auto struct_idx = emit_string_constant(expr.type_name, span, "struct name");
        if (!diags_.empty())
        {
            return;
        }

        chunk_.emit(OpCode::MakeStruct, span);
        chunk_.emit_u16(struct_idx, span);
        chunk_.emit_u16(static_cast<std::uint16_t>(decl->fields.size()), span);
        for (const auto& declared : decl->fields)
        {
            const auto field_idx = emit_string_constant(declared.name, declared.span, "struct field");
            if (!diags_.empty())
            {
                return;
            }
            chunk_.emit_u16(field_idx, declared.span);
        }
    }

    void emit_expr_node(const curlee::parser::UnaryExpr& expr, Span span)
    {
        using curlee::lexer::TokenKind;

        emit_expr(*expr.rhs);
        if (!diags_.empty())
        {
            return;
        }

        switch (expr.op)
        {
        case TokenKind::Bang:
            chunk_.emit(OpCode::Not, span);
            return;
        case TokenKind::Minus:
            // A float negation is a float opcode; mixing F32/F64 is a type
            // error the checker has already rejected (issue #305 phase F2).
            chunk_.emit(is_float_expr(*expr.rhs) ? OpCode::NegFloat : OpCode::Neg, span);
            return;
        case TokenKind::Tilde:
            chunk_.emit(OpCode::BitNot, span);
            return;
        default:
            diags_.push_back(error_at(span, "unsupported unary operator in emitter"));
            return;
        }
    }

    void emit_expr_node(const BinaryExpr& expr, Span span)
    {
        using curlee::lexer::TokenKind;

        if (expr.op == TokenKind::AndAnd)
        {
            // Short-circuit: if lhs is false, result is false without evaluating rhs.
            emit_expr(*expr.lhs);
            if (!diags_.empty())
            {
                return;
            }

            chunk_.emit(OpCode::JumpIfFalseLong, span);
            const auto false_patch = emit_u32_placeholder(span);

            emit_expr(*expr.rhs);
            if (!diags_.empty())
            {
                return;
            }

            chunk_.emit(OpCode::JumpLong, span);
            const auto end_patch = emit_u32_placeholder(span);

            patch_u32(false_patch, static_cast<std::uint32_t>(ip()));
            chunk_.emit_constant(Value::bool_v(false), span);
            patch_u32(end_patch, static_cast<std::uint32_t>(ip()));
            return;
        }

        if (expr.op == TokenKind::OrOr)
        {
            // Short-circuit: if lhs is true, result is true without evaluating rhs.
            emit_expr(*expr.lhs);
            if (!diags_.empty())
            {
                return;
            }

            chunk_.emit(OpCode::Not, span);
            chunk_.emit(OpCode::JumpIfFalseLong, span);
            const auto true_patch = emit_u32_placeholder(span);

            emit_expr(*expr.rhs);
            if (!diags_.empty())
            {
                return;
            }

            chunk_.emit(OpCode::JumpLong, span);
            const auto end_patch = emit_u32_placeholder(span);

            patch_u32(true_patch, static_cast<std::uint32_t>(ip()));
            chunk_.emit_constant(Value::bool_v(true), span);
            patch_u32(end_patch, static_cast<std::uint32_t>(ip()));
            return;
        }

        emit_expr(*expr.lhs);
        emit_expr(*expr.rhs);
        if (!diags_.empty())
        {
            return;
        }

        // Float arithmetic/comparison selects the float opcode family (issue
        // #305 phase F2). The VM dispatches on the operands' F32/F64 kind, and
        // the comparisons push Bool, matching the type checker's rules.
        if (is_float_expr(*expr.lhs) || is_float_expr(*expr.rhs))
        {
            switch (expr.op)
            {
            case TokenKind::Plus:
                chunk_.emit(OpCode::AddFloat, span);
                return;
            case TokenKind::Minus:
                chunk_.emit(OpCode::SubFloat, span);
                return;
            case TokenKind::Star:
                chunk_.emit(OpCode::MulFloat, span);
                return;
            case TokenKind::Slash:
                chunk_.emit(OpCode::DivFloat, span);
                return;
            case TokenKind::EqualEqual:
                chunk_.emit(OpCode::EqualFloat, span);
                return;
            case TokenKind::BangEqual:
                chunk_.emit(OpCode::NotEqualFloat, span);
                return;
            case TokenKind::Less:
                chunk_.emit(OpCode::LessFloat, span);
                return;
            case TokenKind::LessEqual:
                chunk_.emit(OpCode::LessEqualFloat, span);
                return;
            case TokenKind::Greater:
                chunk_.emit(OpCode::GreaterFloat, span);
                return;
            case TokenKind::GreaterEqual:
                chunk_.emit(OpCode::GreaterEqualFloat, span);
                return;
            default:
                diags_.push_back(error_at(span, "unsupported float operator in emitter"));
                return;
            }
        }

        switch (expr.op)
        {
        case TokenKind::Plus:
            chunk_.emit(OpCode::Add, span);
            return;
        case TokenKind::Minus:
            chunk_.emit(OpCode::Sub, span);
            return;
        case TokenKind::Star:
            chunk_.emit(OpCode::Mul, span);
            return;
        case TokenKind::Slash:
            chunk_.emit(OpCode::Div, span);
            return;
        case TokenKind::Percent:
            chunk_.emit(OpCode::Mod, span);
            return;
        case TokenKind::Amp:
            chunk_.emit(OpCode::BitAnd, span);
            return;
        case TokenKind::Pipe:
            chunk_.emit(OpCode::BitOr, span);
            return;
        case TokenKind::Caret:
            chunk_.emit(OpCode::BitXor, span);
            return;
        case TokenKind::ShiftLeft:
            chunk_.emit(OpCode::ShiftLeft, span);
            return;
        case TokenKind::ShiftRight:
            chunk_.emit(OpCode::ShiftRight, span);
            return;
        case TokenKind::EqualEqual:
            chunk_.emit(OpCode::Equal, span);
            return;
        case TokenKind::BangEqual:
            chunk_.emit(OpCode::NotEqual, span);
            return;
        case TokenKind::Less:
            chunk_.emit(OpCode::Less, span);
            return;
        case TokenKind::LessEqual:
            chunk_.emit(OpCode::LessEqual, span);
            return;
        case TokenKind::Greater:
            chunk_.emit(OpCode::Greater, span);
            return;
        case TokenKind::GreaterEqual:
            chunk_.emit(OpCode::GreaterEqual, span);
            return;
        default:
            diags_.push_back(error_at(span, "unsupported binary operator in emitter"));
            return;
        }
    }

    void emit_call(std::string_view callee, Span span)
    {
        chunk_.emit(OpCode::CallLong, span);
        const auto pos = emit_u32_placeholder(span);
        pending_calls_[callee].push_back(pos);
    }

    void emit_expr_node(const CallExpr& expr, Span span)
    {
        if (const auto* callee_name = std::get_if<curlee::parser::NameExpr>(&expr.callee->node);
            callee_name != nullptr)
        {
            const auto emit_intrinsic = [&](OpCode op, std::size_t arity,
                                            const char* display_name) -> bool
            {
                if (expr.args.size() != arity)
                {
                    diags_.push_back(error_at(span, std::string(display_name) + " expects exactly " +
                                                        std::to_string(arity) + " argument(s)"));
                    return true;
                }
                for (const auto& arg : expr.args)
                {
                    emit_expr(arg);
                    if (!diags_.empty())
                    {
                        return true;
                    }
                }
                chunk_.emit(op, span);
                return true;
            };

            if (callee_name->name == "__read_line")
            {
                emit_intrinsic(OpCode::ReadLine, 1, "__read_line");
                return;
            }
            if (callee_name->name == "__fs_read_text")
            {
                emit_intrinsic(OpCode::FsReadText, 2, "__fs_read_text");
                return;
            }
            if (callee_name->name == "__fs_write_text")
            {
                emit_intrinsic(OpCode::FsWriteText, 3, "__fs_write_text");
                return;
            }
            if (callee_name->name == "__tty_clear")
            {
                emit_intrinsic(OpCode::TtyClear, 1, "__tty_clear");
                return;
            }
            if (callee_name->name == "__tty_write_at")
            {
                emit_intrinsic(OpCode::TtyWriteAt, 4, "__tty_write_at");
                return;
            }
            if (callee_name->name == "__tty_flush")
            {
                emit_intrinsic(OpCode::TtyFlush, 1, "__tty_flush");
                return;
            }
            if (callee_name->name == "__rng_next_int")
            {
                emit_intrinsic(OpCode::RngNextInt, 2, "__rng_next_int");
                return;
            }
            if (callee_name->name == "__vec_new_int")
            {
                emit_intrinsic(OpCode::VecNew, 1, "__vec_new_int");
                return;
            }
            if (callee_name->name == "__vec_len_int")
            {
                emit_intrinsic(OpCode::VecLen, 1, "__vec_len_int");
                return;
            }
            if (callee_name->name == "__vec_push_int")
            {
                emit_intrinsic(OpCode::VecPush, 2, "__vec_push_int");
                return;
            }
            if (callee_name->name == "__vec_get_int")
            {
                emit_intrinsic(OpCode::VecGet, 2, "__vec_get_int");
                return;
            }
            if (callee_name->name == "__vec_set_int")
            {
                emit_intrinsic(OpCode::VecSet, 3, "__vec_set_int");
                return;
            }
            if (callee_name->name == "__vec_new_bool")
            {
                emit_intrinsic(OpCode::VecNewBool, 1, "__vec_new_bool");
                return;
            }
            if (callee_name->name == "__vec_len_bool")
            {
                emit_intrinsic(OpCode::VecLenBool, 1, "__vec_len_bool");
                return;
            }
            if (callee_name->name == "__vec_push_bool")
            {
                emit_intrinsic(OpCode::VecPushBool, 2, "__vec_push_bool");
                return;
            }
            if (callee_name->name == "__vec_get_bool")
            {
                emit_intrinsic(OpCode::VecGetBool, 2, "__vec_get_bool");
                return;
            }
            if (callee_name->name == "__vec_set_bool")
            {
                emit_intrinsic(OpCode::VecSetBool, 3, "__vec_set_bool");
                return;
            }
            if (callee_name->name == "__set_new_int")
            {
                emit_intrinsic(OpCode::SetNewInt, 0, "__set_new_int");
                return;
            }
            if (callee_name->name == "__set_has_int")
            {
                emit_intrinsic(OpCode::SetHasInt, 2, "__set_has_int");
                return;
            }
            if (callee_name->name == "__set_insert_int")
            {
                emit_intrinsic(OpCode::SetInsertInt, 2, "__set_insert_int");
                return;
            }

            // Explicit float conversions (issue #305 §5.2): `f32(e)`/`f64(e)`
            // accept an Int, F32 or F64 operand and produce F32/F64. The
            // operand's own opcode is emitted by the recursive emit_expr.
            if (callee_name->name == "f32" || callee_name->name == "f64")
            {
                const bool to_f32 = (callee_name->name == "f32");
                if (expr.args.size() != 1)
                {
                    diags_.push_back(error_at(
                        span, std::string(callee_name->name) + " expects exactly one argument"));
                    return;
                }
                emit_expr(expr.args[0]);
                if (!diags_.empty())
                {
                    return;
                }
                chunk_.emit(to_f32 ? OpCode::ToF32 : OpCode::ToF64, span);
                return;
            }

            const auto emit_variant_predicate = [&](OpCode op,
                                                    const char* display_name) -> bool
            {
                if (expr.args.size() != 2)
                {
                    diags_.push_back(error_at(span, std::string(display_name) +
                                                        " expects exactly 2 argument(s)"));
                    return true;
                }

                const auto* variant = std::get_if<ScopedNameExpr>(&expr.args[1].node);
                if (variant == nullptr)
                {
                    diags_.push_back(error_at(
                        span,
                        std::string(display_name) +
                            " expects enum variant tag as second argument"));
                    return true;
                }

                emit_expr(expr.args[0]);
                if (!diags_.empty())
                {
                    return true;
                }

                const auto enum_idx = emit_string_constant(variant->lhs, span, display_name);
                const auto variant_idx =
                    emit_string_constant(variant->rhs, span, display_name);
                chunk_.emit(op, span);
                chunk_.emit_u16(enum_idx, span);
                chunk_.emit_u16(variant_idx, span);
                return true;
            };

            if (callee_name->name == "variant_is")
            {
                emit_variant_predicate(OpCode::EnumIs, "variant_is");
                return;
            }

            if (callee_name->name == "variant_unwrap")
            {
                emit_variant_predicate(OpCode::EnumUnwrap, "variant_unwrap");
                return;
            }
        }

        if (const auto* callee_scoped = std::get_if<ScopedNameExpr>(&expr.callee->node);
            callee_scoped != nullptr)
        {
            if (expr.args.size() > 1)
            {
                diags_.push_back(error_at(
                    span,
                    "enum constructors in runnable code accept at most one payload argument"));
                return;
            }

            const Expr* payload_expr = expr.args.empty() ? nullptr : &expr.args[0];
            emit_enum_constructor(callee_scoped->lhs, callee_scoped->rhs, payload_expr, span);
            return;
        }

        // Builtin: print(<expr>)
        if (const auto* callee_name = std::get_if<curlee::parser::NameExpr>(&expr.callee->node);
            callee_name != nullptr && callee_name->name == "print")
        {
            if (expr.args.size() != 1)
            {
                diags_.push_back(error_at(span, "print expects exactly 1 argument"));
                return;
            }
            emit_expr(expr.args[0]);
            if (!diags_.empty())
            {
                return;
            }
            chunk_.emit(OpCode::Print, span);
            return;
        }

        std::string_view callee_fn_name;
        if (const auto* callee_member = std::get_if<MemberExpr>(&expr.callee->node);
            callee_member != nullptr)
        {
            if (callee_member->base == nullptr)
            {
                diags_.push_back(error_at(span, "only name calls and module-qualified calls are "
                                                "supported in runnable code"));
                return;
            }

            const auto* base_name =
                std::get_if<curlee::parser::NameExpr>(&callee_member->base->node);
            if (base_name != nullptr && base_name->name == "python_ffi" &&
                callee_member->member == "call")
            {
                chunk_.emit(OpCode::PythonCall, span);
                return;
            }

            // Module-qualified call: either `alias.fn(...)` or `foo.bar.fn(...)`.
            std::vector<std::string_view> parts;
            if (!collect_member_chain(*expr.callee, parts))
            {
                diags_.push_back(error_at(span, "only name calls and module-qualified calls are "
                                                "supported in runnable code"));
                return;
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
                diags_.push_back(error_at(span, "unknown module qualifier in runnable call: '" +
                                                    join_path(qualifier) + "'"));
                return;
            }

            callee_fn_name = member;
        }
        else
        {
            const auto* callee_name = std::get_if<curlee::parser::NameExpr>(&expr.callee->node);
            if (callee_name == nullptr)
            {
                diags_.push_back(error_at(span, "only name calls and module-qualified calls are "
                                                "supported in runnable code"));
                return;
            }
            callee_fn_name = callee_name->name;
        }

        auto fn_it = functions_.find(callee_fn_name);
        if (fn_it == functions_.end())
        {
            diags_.push_back(
                error_at(span, "unknown function '" + std::string(callee_fn_name) + "'"));
            return;
        }

        const auto* callee_decl = fn_it->second;
        if (callee_decl->is_ghost)
        {
            // Ghost functions are verification-only and erased from the bytecode:
            // a runnable function must never call one (the call would dangle).
            diags_.push_back(error_at(span, "cannot call ghost function '" +
                                                std::string(callee_fn_name) +
                                                "' from runnable code"));
            return;
        }
        if (expr.args.size() != callee_decl->params.size())
        {
            diags_.push_back(
                error_at(span, "call to '" + std::string(callee_fn_name) + "' expects " +
                                   std::to_string(callee_decl->params.size()) + " argument(s)"));
            return;
        }

        for (const auto& arg : expr.args)
        {
            emit_expr(arg);
            if (!diags_.empty())
            {
                return;
            }
        }

        emit_call(callee_fn_name, span);
    }

    void emit_expr_node(const curlee::parser::GroupExpr& expr, Span) { emit_expr(*expr.inner); }

    void emit_expr_node(const curlee::parser::PhysExpr&, Span span)
    {
        diags_.push_back(error_at(span, "Phys is freestanding-only and not supported in the VM"));
    }

    void emit_expr_node(const curlee::parser::PhysReadExpr&, Span span)
    {
        diags_.push_back(error_at(span, "Phys is freestanding-only and not supported in the VM"));
    }

    void emit_expr_node(const curlee::parser::PhysWriteExpr&, Span span)
    {
        diags_.push_back(error_at(span, "Phys is freestanding-only and not supported in the VM"));
    }

    void emit_expr_node(const curlee::parser::PortIOExpr&, Span span)
    {
        diags_.push_back(
            error_at(span, "port I/O is freestanding-only and not supported in the VM"));
    }

    void emit_expr_node(const curlee::parser::RuntimePhysReadExpr&, Span span)
    {
        diags_.push_back(
            error_at(span, "physical memory reads are freestanding-only and not supported in the VM"));
    }

    void emit_expr_node(const curlee::parser::RuntimePhysWriteExpr&, Span span)
    {
        diags_.push_back(error_at(
            span, "physical memory writes are freestanding-only and not supported in the VM"));
    }

    void emit_expr_node(const curlee::parser::AddrOfExpr&, Span span)
    {
        diags_.push_back(error_at(
            span, "address-of (addr_of) is freestanding-only and not supported in the VM"));
    }

    void emit_expr_node(const curlee::parser::RefArgExpr& expr, Span span)
    {
        // `&a` / `&mut a` (this ticket): the VM already has reference
        // semantics for arrays for free — `Value::array_value` is a
        // `shared_ptr<ArrayValue>`, so this LoadLocal and the callee's own
        // StoreLocal into its parameter slot share the same underlying
        // storage, with no new opcode. Identical to NameExpr's own load
        // above; the only difference is that this node's name is a raw
        // field rather than a nested Expr.
        const auto slot = find_slot(expr.name);
        if (!slot)
        {
            diags_.push_back(error_at(
                span, "unknown name '" + std::string(expr.name) + "'"));
            return;
        }
        chunk_.emit_local(OpCode::LoadLocal, *slot, span);
    }

    void emit_expr_node(const curlee::parser::IndexExpr& expr, Span span)
    {
        // `q[i]` element read (issue #300): load the array binding, evaluate
        // the index, then ArrayGet — which bounds-checks at the access site.
        if (expr.base == nullptr || expr.index == nullptr)
        {
            diags_.push_back(error_at(span, "invalid array index expression"));
            return;
        }

        emit_expr(*expr.base);
        if (!diags_.empty())
        {
            return;
        }
        emit_expr(*expr.index);
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit(OpCode::ArrayGet, span);
    }

    void emit_expr_node(const curlee::parser::ArrayLiteralExpr&, Span span)
    {
        // `[v; N]` in a value position. Like the freestanding target, the
        // repeat literal is only supported as a `let`/`static` initializer
        // (handled by emit_array_initializer); the front-end rejects it
        // anywhere else, so this is defense in depth.
        diags_.push_back(error_at(
            span, "array literals are only supported as 'let' initializers in the VM"));
    }
};

} // namespace

EmitResult emit_bytecode(const curlee::parser::Program& program,
                         const curlee::types::TypeInfo* type_info)
{
    Emitter emitter;
    emitter.set_type_info(type_info);
    return emitter.run(program);
}

} // namespace curlee::compiler
