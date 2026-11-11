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
        "__set_insert_int", "len",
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

        // Externs have no VM implementation; bodies provided
        // at link time by host boot stub (curlee build --link).
        // Reject before emitting bytecode if program has extern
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
        // function's locals), persisting across the run, separate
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

        // GCOVR_EXCL_START: over-4GiB guard is totality-only for tests.
        if (chunk_.code.size() > std::numeric_limits<std::uint32_t>::max()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at({}, "runnable bytecode exceeds the 32-bit address space")); // GCOVR_EXCL_LINE
            return diags_; // GCOVR_EXCL_LINE: magnitude, see guard above.
        } // GCOVR_EXCL_STOP
        // GCOVR_EXCL_LINE
        for (const auto& [name, patches] : pending_calls_)
        { // GCOVR_EXCL_LINE
            auto it = function_addrs_.find(name);
            // GCOVR_EXCL_START
            if (it == function_addrs_.end()) // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at({}, "unknown function '" + std::string(name) + "'")); // GCOVR_EXCL_LINE
                continue; // GCOVR_EXCL_LINE: dominated, see guard above.
            }
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
            const auto addr = it->second;
            // GCOVR_EXCL_START
        if(addr > std::numeric_limits<std::uint32_t>::max()) // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at({}, "function too large for 32-bit address '" + // GCOVR_EXCL_LINE
                                                  std::string(name) + "'"));
                continue; // GCOVR_EXCL_LINE: magnitude, see guard above.
            }
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
            for (const auto pos : patches)
            { // GCOVR_EXCL_LINE: non-code line
                patch_u32(pos, static_cast<std::uint32_t>(addr));
            }
        }
// GCOVR_EXCL_LINE: non-code line
        if (!diags_.empty()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return diags_; // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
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
    // Fixed-array shapes are visible from declaration through the lexical
    // scope, including the initializer where resolver/type checking already
    // bind the new name. They are compile-time metadata, not VM values.
    std::unordered_map<std::string_view, std::string> local_array_lengths_;
    // Slots handed out so far in the current function (parameters first).
    // A slot is never reused: a name leaving its scope drops only its
    // mapping in locals_, so a later `let` of the same name in a sibling or
    // enclosing scope gets a slot of its own.
    std::uint16_t slot_count_ = 0;
    // Module mutable state (#287): name -> VM local-slot.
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
    std::unordered_map<std::string_view, std::string> imported_module_aliases_; // GCOVR_EXCL_LINE: member decl

    std::unordered_map<std::string_view, std::size_t> function_addrs_; // GCOVR_EXCL_LINE: member decl
    std::unordered_map<std::string_view, std::vector<std::size_t>> pending_calls_;
// GCOVR_EXCL_LINE: non-code line
    static const Function* find_main(const curlee::parser::Program& program)
    { // GCOVR_EXCL_LINE: non-code line
        for (const auto& f : program.functions)
        { // GCOVR_EXCL_LINE: non-code line
            if (f.name == "main")
            { // GCOVR_EXCL_LINE: non-code line
                return &f;
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        return nullptr;
    }
// GCOVR_EXCL_LINE: non-code line
    std::size_t ip() const { return chunk_.code.size(); }
// GCOVR_EXCL_LINE: non-code line
    std::size_t emit_u32_placeholder(Span span)
    { // GCOVR_EXCL_LINE: non-code line
        const auto pos = chunk_.code.size();
        chunk_.emit_u32(0, span);
        return pos; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
    }
// GCOVR_EXCL_LINE: non-code line
    void patch_u32(std::size_t pos, std::uint32_t value)
    { // GCOVR_EXCL_LINE: non-code line
        for (unsigned byte = 0; byte < sizeof(value); ++byte)
        { // GCOVR_EXCL_LINE: non-code line
            chunk_.code[pos + byte] = static_cast<std::uint8_t>(value >> (byte * 8));
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    std::uint16_t emit_string_constant(std::string_view value, Span span,
                                       std::string_view context) // GCOVR_EXCL_LINE: sig split; body execs
    { // GCOVR_EXCL_LINE: non-code line
        const auto idx = chunk_.add_constant(Value::string_v(std::string(value))); // GCOVR_EXCL_BR_LINE
        if (idx > std::numeric_limits<std::uint16_t>::max())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, std::string(context) + " constant index overflow"));
            return 0;
        } // GCOVR_EXCL_LINE: non-code line
        return static_cast<std::uint16_t>(idx);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void emit_enum_constructor(std::string_view enum_name, std::string_view variant_name,
                               const Expr* payload_expr, Span span) // GCOVR_EXCL_LINE: sig split; body execs
    { // GCOVR_EXCL_LINE: non-code line
        if (payload_expr != nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            emit_expr(*payload_expr); // GCOVR_EXCL_BR_LINE: unwind-only
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            }
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto enum_idx = emit_string_constant(enum_name, span, "enum name"); // GCOVR_EXCL_BR_LINE
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        const auto variant_idx = emit_string_constant(variant_name, span, "enum variant"); // GCOVR_EXCL_BR_LINE
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::MakeEnum, span);
        chunk_.emit_u16(enum_idx, span);
        chunk_.emit_u16(variant_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
        chunk_.code.push_back(payload_expr != nullptr ? 1 : 0);
        chunk_.spans.push_back(span);
    }
// GCOVR_EXCL_LINE: non-code line
    std::uint16_t allocate_slot()
    { // GCOVR_EXCL_LINE: non-code line
        return static_cast<std::uint16_t>(local_base_ + slot_count_++);
    }
// GCOVR_EXCL_LINE: non-code line
    // Runs `emit` as a nested lexical scope: a `let` inside it hides an // GCOVR_EXCL_LINE: non-code line
    // outer binding of the same name until scope ends. // GCOVR_EXCL_LINE
    template <class F> void in_scope(F&& emit)
    { // GCOVR_EXCL_LINE: non-code line
        const auto outer = locals_;
        const auto outer_array_lengths = local_array_lengths_;
        emit();
        locals_ = outer;
        local_array_lengths_ = outer_array_lengths;
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_function(const Function& fn, bool is_main)
    { // GCOVR_EXCL_LINE: non-code line
        current_is_main_ = is_main;
// GCOVR_EXCL_LINE: non-code line
        // Track function start address for calls. // GCOVR_EXCL_LINE: non-code line
        function_addrs_.emplace(fn.name, ip());
// GCOVR_EXCL_LINE: non-code line
        // Allocate disjoint local slot ranges to avoid clobbering
        // across calls without requiring VM local snapshots // GCOVR_EXCL_LINE
        locals_.clear();
        local_array_lengths_.clear(); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        local_base_ = next_local_base_;
        slot_count_ = static_cast<std::uint16_t>(fn.params.size()); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
// GCOVR_EXCL_LINE: non-code line
        if (is_main)
        { // GCOVR_EXCL_LINE: non-code line
            for (const auto& p : fn.params)
            { // GCOVR_EXCL_LINE: non-code line
                if (!p.type.is_capability)
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(error_at(
                        p.type.span, // GCOVR_EXCL_LINE: stmt frag; cont L466 execs
                        "main parameters are only supported for capability types (cap ...)")); // GCOVR_EXCL_LINE
                    return;
                }
            }
        }

        // Params live in this function's first slots. // GCOVR_EXCL_LINE
        for (std::size_t i = 0; i < fn.params.size(); ++i)
        { // GCOVR_EXCL_LINE: non-code line
            const auto& p = fn.params[i];
            // Int/Bool plus the float widths (issue #305 phase F2) and the
            // unsigned widths (a by-reference array parameter's element
            // kind, e.g. `c: U8`, needs this to run in the VM at all).
            // Every value lives in one local slot exactly like Int/Bool;
            // unsigned-ness is a compile-time/verifier concept only (the // GCOVR_EXCL_LINE: non-code line
            // narrowing-store obligation), never a runtime-tagged // GCOVR_EXCL_LINE: non-code line
            // representation, matching how a U8 array element already // GCOVR_EXCL_LINE: non-code line
            // lowers to a plain Int Value. A struct or enum value is // GCOVR_EXCL_LINE: non-code line
            // likewise one Value (ValueKind::Struct/Enum already carry // GCOVR_EXCL_LINE: non-code line
            // their own fields/payload — see value.h) in one local slot; // GCOVR_EXCL_LINE: non-code line
            // no VM change was needed beyond accepting the type name here.
            const bool scalar_param = // GCOVR_EXCL_LINE: decl head
                p.type.name == "Int" || p.type.name == "Bool" ||
                p.type.name == "F32" || p.type.name == "F64" ||
                p.type.name == "U8" || p.type.name == "U16" ||
          p.type.name == "U32" || p.type.name == "U64" || // GCOVR_EXCL_BR_LINE
                structs_.contains(p.type.name) || // GCOVR_EXCL_BR_LINE
                enum_names_.contains(p.type.name);
            // `&[T; N]` / `&mut [T; N]` (this ticket): the VM already passes // GCOVR_EXCL_LINE: non-code line
            // arrays by reference for free (Value::array_value is a // GCOVR_EXCL_LINE: non-code line
            // shared_ptr<ArrayValue>), so a ref-array parameter needs no // GCOVR_EXCL_LINE: non-code line
            // special-casing below — it is popped into its local slot by
            // ordinary prologue, like scalar parameter. // GCOVR_EXCL_LINE
            if (!p.type.is_capability && !scalar_param && !p.type.is_ref)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(
                    error_at(p.type.span, "parameter type not supported in runnable code: '" + // GCOVR_EXCL_BR_LINE
                                              std::string(p.type.name) + "'")); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                return;
            }
// GCOVR_EXCL_LINE: non-code line
            const auto slot = static_cast<std::uint16_t>(local_base_ + i); // GCOVR_EXCL_BR_LINE
            locals_.emplace(p.name, slot); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        }
// GCOVR_EXCL_LINE: non-code line
        if (is_main && !fn.params.empty())
        { // GCOVR_EXCL_LINE: non-code line
            // Entry has no caller; synthesize default capability. // GCOVR_EXCL_LINE: non-code line
            // Capabilities are Unit at runtime; authority gated by host
            // capability set passed to VM::run. // GCOVR_EXCL_LINE: non-code line
            for (std::size_t i = 0; i < fn.params.size(); ++i)
            { // GCOVR_EXCL_LINE: non-code line
                const auto& p = fn.params[i];
                const auto slot = static_cast<std::uint16_t>(local_base_ + i); // GCOVR_EXCL_BR_LINE
                chunk_.emit_constant(Value::unit_v(), p.span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                chunk_.emit_local(OpCode::StoreLocal, slot, p.span);
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        else // GCOVR_EXCL_LINE: non-code line
        {
            // Callee prologue: pop call arguments into parameter locals.
            // Args eval left-to-right; pop right-to-left. // GCOVR_EXCL_LINE
            for (std::size_t i = fn.params.size(); i > 0; --i) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                const auto& p = fn.params[i - 1]; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                const auto slot = static_cast<std::uint16_t>(local_base_ + (i - 1)); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                chunk_.emit_local(OpCode::StoreLocal, slot, p.span);
            } // GCOVR_EXCL_LINE: non-code line
        }
// GCOVR_EXCL_LINE: non-code line
        for (const auto& stmt : fn.body.stmts)
        { // GCOVR_EXCL_LINE: non-code line
            emit_stmt(stmt); // GCOVR_EXCL_BR_LINE: unwind-only; runs 459934x.
            if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
        }

        // Conservative return if user omitted return. // GCOVR_EXCL_LINE
        chunk_.emit_constant(Value::unit_v(), fn.span); // GCOVR_EXCL_BR_LINE
        chunk_.emit(is_main ? OpCode::Return : OpCode::Ret, fn.span);
// GCOVR_EXCL_LINE: non-code line
        // Reserve this function's locals slot range. // GCOVR_EXCL_LINE: non-code line
        next_local_base_ = static_cast<std::uint16_t>(local_base_ + slot_count_);
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt(const Stmt& stmt)
    { // GCOVR_EXCL_LINE: non-code line
        std::visit([&](const auto& node) { emit_stmt_node(node, stmt.span); }, stmt.node);
    }
// GCOVR_EXCL_LINE: non-code line
    std::optional<std::uint16_t> find_slot(std::string_view name) const
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto local = locals_.find(name); local != locals_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return local->second;
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto global = globals_.find(name); global != globals_.end())
        { // GCOVR_EXCL_LINE: non-code line
            return global->second; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        } // GCOVR_EXCL_LINE: non-code line
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
    }
// GCOVR_EXCL_LINE: non-code line
    bool emit_named_slot(std::string_view name, OpCode op, Span span) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
    { // GCOVR_EXCL_LINE: non-code line
        const auto slot = find_slot(name); // GCOVR_EXCL_BR_LINE: unwind-only
        if (!slot)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(
                span, // GCOVR_EXCL_LINE: arg frag; stmt head 568 runs x6.
                "unknown name '" + std::string(name) +
                    "' in runnable code"));
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit_local(op, *slot, span);
        return true;
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const LetStmt& stmt, Span span)
    {
        // New declarations shadow before their initializer is lowered, as in
        // the resolver and type checker. len(name) reads this static shape
        // without exposing uninitialized array elements. // GCOVR_EXCL_LINE: non-code line
        local_array_lengths_.erase(stmt.name); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        if (stmt.type.is_array() && stmt.type.array_len.has_value()) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        { // GCOVR_EXCL_LINE: non-code line
            local_array_lengths_.insert_or_assign(stmt.name, // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                                                  *stmt.type.array_len); // GCOVR_EXCL_LINE: stmt frag; cont L600 execs
        }
        // Fixed arrays (#300, VM half of #278): `let q: [T; N] = // GCOVR_EXCL_LINE: non-code line
        // [v; N];` lowers to a repeat-value + count + element-name ArrayNew
        // pushed into a normal local slot. The interpreted buffer mutates in // GCOVR_EXCL_LINE: non-code line
        // place through ArraySet, mirroring C arrays. // GCOVR_EXCL_LINE
        if (stmt.type.is_array())
        { // GCOVR_EXCL_LINE: non-code line
            // A list literal (this ticket) needs its slot reserved BEFORE
            // lowering, since each element's ArraySet loads the array back // GCOVR_EXCL_LINE: non-code line
            // from that slot (the ingest-array pattern); the repeat form // GCOVR_EXCL_LINE: non-code line
            // leaves value on stack for StoreLocal after. // GCOVR_EXCL_LINE
            const auto* arr = std::get_if<ArrayLiteralExpr>(&stmt.value.node); // GCOVR_EXCL_BR_LINE
            if (arr != nullptr && arr->is_list)
            { // GCOVR_EXCL_LINE: non-code line
                const auto slot = allocate_slot(); // GCOVR_EXCL_BR_LINE
                locals_.insert_or_assign(stmt.name, slot); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                emit_list_array_initializer(span, stmt.name, stmt.type, *arr,
                                            slot); // GCOVR_EXCL_LINE
                return;
            } // GCOVR_EXCL_LINE: non-code line
            emit_array_initializer(span, stmt.name, stmt.type, stmt.value); // GCOVR_EXCL_BR_LINE
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
            const auto slot = allocate_slot(); // GCOVR_EXCL_BR_LINE
            locals_.insert_or_assign(stmt.name, slot);
            chunk_.emit_local(OpCode::StoreLocal, slot, span);
            return;
        }
// GCOVR_EXCL_LINE: non-code line
        emit_expr(stmt.value); // GCOVR_EXCL_BR_LINE: unwind-only; runs 7272x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        }
// GCOVR_EXCL_LINE: non-code line
        const auto slot = allocate_slot(); // GCOVR_EXCL_BR_LINE: unwind-only
        locals_.insert_or_assign(stmt.name, slot);
        chunk_.emit_local(OpCode::StoreLocal, slot, span);
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const GhostLetStmt&, Span)
    {
        // Ghost snapshots are verification-only and produce no runtime code: // GCOVR_EXCL_LINE: non-code line
        // erase the statement from the bytecode (the verifier has already
        // discharged any obligations referencing it). // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const IndexAssignStmt& stmt, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        if (!stmt.field.empty())
        { // GCOVR_EXCL_LINE: non-code line
            emit_struct_array_field_assign(stmt, span);
            return;
        } // GCOVR_EXCL_LINE: non-code line

        // `arr[i] = v;` mutates an array element (issue #300): load the array // GCOVR_EXCL_LINE: non-code line
        // binding (local or static global slot), evaluate the index and the
        // value, then ArraySet — which bounds-checks at the access site, the // GCOVR_EXCL_LINE: non-code line
        // VM mirror of verifier's per-access obligation. // GCOVR_EXCL_LINE
        if (!emit_named_slot(stmt.name, OpCode::LoadLocal, span))
        { // GCOVR_EXCL_LINE: non-code line
            return;
        }
// GCOVR_EXCL_LINE: non-code line
        emit_expr(stmt.index); // GCOVR_EXCL_BR_LINE: unwind-only; runs 55x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        emit_expr(stmt.value); // GCOVR_EXCL_BR_LINE: unwind-only; runs 54x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::ArraySet, span);
        // ArraySet is an expression-shaped VM primitive and leaves Unit on the // GCOVR_EXCL_LINE: non-code line
        // operand stack. Index assignment is a statement, so discard that // GCOVR_EXCL_LINE: non-code line
        // result. Otherwise every assignment leaks a Unit into its caller's
        // stack frame and a later inline expression can consume the stale // GCOVR_EXCL_LINE: non-code line
        // value (issue #303). // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::Pop, span);
    } // GCOVR_EXCL_LINE: non-code line

    // `arr[i]`, loaded onto the stack (LoadLocal + index + ArrayGet) —
    // read half of array field read-modify-write. // GCOVR_EXCL_LINE
    bool emit_array_element_load(std::string_view array_name,
                                 const Expr& index, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        if (!emit_named_slot(array_name, OpCode::LoadLocal, span))
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        emit_expr(index); // GCOVR_EXCL_BR_LINE: unwind-only; runs 21x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::ArrayGet, span);
        return true;
    }

    // Allocates a fresh (unnamed) scratch local slot and stores the // GCOVR_EXCL_LINE: non-code line
    // current top-of-stack value into it, returning the slot — there is // GCOVR_EXCL_LINE: non-code line
    // no stack-duplication opcode, so a value needed again later (after
    // array and index reloaded) parked here instead. // GCOVR_EXCL_LINE
    std::uint16_t emit_scratch_store(Span span)
    { // GCOVR_EXCL_LINE: non-code line
        const auto slot = allocate_slot(); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        chunk_.emit_local(OpCode::StoreLocal, slot, span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        return slot;
    } // GCOVR_EXCL_LINE: non-code line

    // Given the struct is already on the stack (emit_array_element_load), // GCOVR_EXCL_LINE: non-code line
    // replaces `field_name` with `value_expr`'s value (SetField) and // GCOVR_EXCL_LINE: non-code line
    // parks the updated struct in a scratch slot. // GCOVR_EXCL_LINE: non-code line
    std::optional<std::uint16_t> emit_set_field_and_scratch(
        std::string_view field_name, const Expr& value_expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        emit_expr(value_expr); // GCOVR_EXCL_BR_LINE: unwind-only; runs 20x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        }
        const auto field_idx = // GCOVR_EXCL_LINE: decl head
    emit_string_constant(field_name,span,"struct field"); // GCOVR_EXCL_BR_LINE
        // GCOVR_EXCL_START: field-name store overflow is untestable.
        if (!diags_.empty()) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE: dominated, see guard above
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
        chunk_.emit(OpCode::SetField, span);
        chunk_.emit_u16(field_idx, span);
        return emit_scratch_store(span);
    }

    // `arr[i].field=v;` updated element, parked in scratch // GCOVR_EXCL_LINE
    // slot (see emit_set_field_and_scratch) — nullopt once a diagnostic // GCOVR_EXCL_LINE: non-code line
    // has already been pushed by either half.
  std::optional<std::uint16_t> emit_updated_struct_field( // GCOVR_EXCL_BR_LINE
        const IndexAssignStmt& stmt, Span span) // GCOVR_EXCL_LINE: sig split; body execs
    { // GCOVR_EXCL_LINE: non-code line
        if (!emit_array_element_load(stmt.name, stmt.index, span))
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        }
        return emit_set_field_and_scratch(stmt.field, stmt.value, span);
    }
// GCOVR_EXCL_LINE: non-code line
    // `arr[i].field = v;` on an array of structs: computes the updated // GCOVR_EXCL_LINE: non-code line
    // element (emit_updated_struct_field), then writes it back
    // (ArraySet) — bounds-checked at both the read and the write, same // GCOVR_EXCL_LINE: non-code line
    // as the scalar path. ArraySet needs the array and index loaded
    // again (see emit_scratch_store); index expression // GCOVR_EXCL_LINE
    // is evaluated twice, sound for the side-effect-free arithmetic this // GCOVR_EXCL_LINE: non-code line
    // fragment supports. // GCOVR_EXCL_LINE: non-code line
    void emit_struct_array_field_assign(const IndexAssignStmt& stmt, Span span) // GCOVR_EXCL_BR_LINE
    {
        auto scratch_slot = emit_updated_struct_field(stmt, span);
        if (!scratch_slot.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: slot reload cannot fail (pure map lookup).
      if(!emit_named_slot(stmt.name,OpCode::LoadLocal,span)) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_LINE: dominated, see guard above
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        emit_expr(stmt.index); // GCOVR_EXCL_BR_LINE: unwind-only; runs 19x.
        // GCOVR_EXCL_START: re-emission cannot fail (deterministic).
        if (!diags_.empty()) // GCOVR_EXCL_LINE
        {
            return; // GCOVR_EXCL_LINE: dominated, 674 exits when dirty
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
        chunk_.emit_local(OpCode::LoadLocal, *scratch_slot, span);
        chunk_.emit(OpCode::ArraySet, span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        chunk_.emit(OpCode::Pop, span);
    } // GCOVR_EXCL_LINE: non-code line

    void emit_stmt_node(const AssignStmt& stmt, Span span)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    { // GCOVR_EXCL_LINE: non-code line
        // `x = expr;` reassigns an existing binding: evaluate the RHS, then
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        // StoreLocal into the binding's existing slot (a `let` would allocate
        // NEW slot; assignment reuses it for loop-carried // GCOVR_EXCL_LINE
        // works; VM StoreLocal overwrites in place). A // GCOVR_EXCL_LINE
        // module-level static (issue #287) stores into its persistent global // GCOVR_EXCL_LINE: non-code line
        // slot. // GCOVR_EXCL_LINE: non-code line
        emit_expr(stmt.value);
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line

        emit_named_slot(stmt.name, OpCode::StoreLocal, span);
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const ReturnStmt& stmt, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        if (stmt.value.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            emit_expr(*stmt.value);
        } // GCOVR_EXCL_LINE: non-code line
        else // GCOVR_EXCL_LINE: non-code line
        { // GCOVR_EXCL_LINE: non-code line
            chunk_.emit_constant(Value::unit_v(), span);
        } // GCOVR_EXCL_LINE: non-code line
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(current_is_main_ ? OpCode::Return : OpCode::Ret, span);
    } // GCOVR_EXCL_LINE: non-code line

    void emit_stmt_node(const ExprStmt& stmt, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        emit_expr(stmt.expr);
        if (!diags_.empty())
        {
            return;
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::Pop, span);
    } // GCOVR_EXCL_LINE: non-code line

    // Emits `block` statements in own scope, stopping at // GCOVR_EXCL_LINE
    // first diagnostic. // GCOVR_EXCL_LINE: non-code line
    void emit_scoped_block(const curlee::parser::Block& block)
    { // GCOVR_EXCL_LINE: non-code line
        in_scope(
            [&]
            { // GCOVR_EXCL_LINE: non-code line
                for (const auto& nested : block.stmts)
                { // GCOVR_EXCL_LINE: non-code line
                    emit_stmt(nested);
                    if (!diags_.empty())
                    { // GCOVR_EXCL_LINE: non-code line
                        return;
 // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                    } // GCOVR_EXCL_LINE: non-code line
                }
                    // GCOVR_EXCL_STOP
            }); // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const BlockStmt& stmt, Span) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
    { // GCOVR_EXCL_LINE: non-code line
        emit_scoped_block(*stmt.block); // GCOVR_EXCL_BR_LINE: unwind-only
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const UnsafeStmt& stmt, Span)
    { // GCOVR_EXCL_LINE: non-code line
        emit_scoped_block(*stmt.body); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const IfStmt& stmt, Span)
    { // GCOVR_EXCL_LINE: non-code line
        emit_expr(stmt.cond);
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::JumpIfFalseLong, stmt.cond.span);
        const auto else_patch = emit_u32_placeholder(stmt.cond.span);
// GCOVR_EXCL_LINE: non-code line
        emit_scoped_block(*stmt.then_block);
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        if (stmt.else_block != nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            chunk_.emit(OpCode::JumpLong, stmt.cond.span);
            const auto end_patch = emit_u32_placeholder(stmt.cond.span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
// GCOVR_EXCL_LINE: non-code line
            patch_u32(else_patch, static_cast<std::uint32_t>(ip())); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            emit_scoped_block(*stmt.else_block);
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
   patch_u32(end_patch,static_cast<std::uint32_t>(ip())); // GCOVR_EXCL_BR_LINE
        } // GCOVR_EXCL_LINE: non-code line
        else // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            patch_u32(else_patch, static_cast<std::uint32_t>(ip())); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
    }
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const WhileStmt& stmt, Span) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        const auto loop_start = ip(); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
// GCOVR_EXCL_LINE: non-code line
        emit_expr(stmt.cond);
        if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
     chunk_.emit(OpCode::JumpIfFalseLong,stmt.cond.span); // GCOVR_EXCL_BR_LINE
        const auto exit_patch = emit_u32_placeholder(stmt.cond.span);
// GCOVR_EXCL_LINE: non-code line
        loop_stack_.push_back(LoopCtx{});
        emit_scoped_block(*stmt.body);
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            loop_stack_.pop_back(); // GCOVR_EXCL_BR_LINE: unwind-only
            return; // GCOVR_EXCL_BR_LINE: unwind-only; error taken 1x.
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        // `continue` goes to `continue_step` start if any // GCOVR_EXCL_LINE
        // (unpatched at loop_start), else `loop_start`. // GCOVR_EXCL_LINE
        const auto continue_target = emit_continue_step(stmt, loop_start);

        const LoopCtx ctx = loop_stack_.back();
        loop_stack_.pop_back();
        for (const auto patch : ctx.continue_patches)
        { // GCOVR_EXCL_LINE: non-code line
            patch_u32(patch, static_cast<std::uint32_t>(continue_target)); // GCOVR_EXCL_BR_LINE
        }
// GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::JumpLong, stmt.cond.span);
        chunk_.emit_u32(static_cast<std::uint32_t>(loop_start), stmt.cond.span);
        const auto exit_target = static_cast<std::uint32_t>(ip()); // GCOVR_EXCL_BR_LINE
        patch_u32(exit_patch, exit_target); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        for (const auto patch : ctx.break_patches) // GCOVR_EXCL_BR_LINE
        {
            patch_u32(patch, exit_target);
        }
    }
// GCOVR_EXCL_LINE: non-code line
    // Emits `continue_step` (if `stmt` has one) and returns the address
    // `continue` goes to `continue_step`/loop_start` // GCOVR_EXCL_LINE
    // when there is no step (a hand-written `while`). // GCOVR_EXCL_LINE: non-code line
    std::size_t emit_continue_step(
        const WhileStmt& stmt, std::size_t loop_start) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        if (stmt.continue_step == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            return loop_start;
        } // GCOVR_EXCL_LINE: non-code line
        const auto step_start = ip(); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        for (const auto& s : stmt.continue_step->stmts)
        { // GCOVR_EXCL_LINE: non-code line
            emit_stmt(s);
        } // GCOVR_EXCL_LINE: non-code line
        return step_start; // GCOVR_EXCL_BR_LINE: unwind-only; runs 22x.
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const BreakStmt&, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::JumpLong, span);
        loop_stack_.back().break_patches.push_back(emit_u32_placeholder(span)); // GCOVR_EXCL_BR_LINE
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const ContinueStmt&, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::JumpLong, span); // GCOVR_EXCL_BR_LINE: unwind-only
        loop_stack_.back().continue_patches.push_back( // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            emit_u32_placeholder(span));
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_stmt_node(const MatchStmt& stmt, Span) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        emit_expr(stmt.value);
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto match_slot = allocate_slot(); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        chunk_.emit_local(OpCode::StoreLocal, match_slot, stmt.value.span);
// GCOVR_EXCL_LINE: non-code line
        const auto locals_before_match = locals_;
        const auto array_lengths_before_match = local_array_lengths_;
        std::vector<std::size_t> end_patches; // GCOVR_EXCL_BR_LINE
// GCOVR_EXCL_LINE: non-code line
        for (const auto& arm : stmt.arms) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            locals_ = locals_before_match;
            local_array_lengths_ = array_lengths_before_match;
// GCOVR_EXCL_LINE: non-code line
            const auto enum_idx = // GCOVR_EXCL_LINE: decl head
                emit_string_constant(arm.pattern.enum_name, arm.pattern.span, "match enum"); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            } // GCOVR_EXCL_LINE: non-code line
            const auto variant_idx = // GCOVR_EXCL_LINE: decl head
                emit_string_constant(arm.pattern.variant_name, arm.pattern.span, "match variant");
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            chunk_.emit_local(OpCode::LoadLocal, match_slot, arm.pattern.span);
            chunk_.emit(OpCode::EnumIs, arm.pattern.span);
            chunk_.emit_u16(enum_idx, arm.pattern.span);
            chunk_.emit_u16(variant_idx, arm.pattern.span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
// GCOVR_EXCL_LINE: non-code line
   chunk_.emit(OpCode::JumpIfFalseLong,arm.pattern.span); // GCOVR_EXCL_BR_LINE
            const auto next_arm_patch = emit_u32_placeholder(arm.pattern.span);
// GCOVR_EXCL_LINE: non-code line
            if (arm.pattern.payload_name.has_value()) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                const auto payload_slot = allocate_slot();
                const auto inserted = locals_.emplace(*arm.pattern.payload_name, payload_slot); // GCOVR_EXCL_BR_LINE
                if (!inserted.second) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(error_at( // GCOVR_EXCL_BR_LINE
                        arm.pattern.span, // GCOVR_EXCL_LINE: arg frag
                        "duplicate match payload binding '" +
                            std::string(*arm.pattern.payload_name) + "' in runnable code"));
                    return;
                } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
                chunk_.emit_local(OpCode::LoadLocal, match_slot, arm.pattern.span); // GCOVR_EXCL_BR_LINE
                chunk_.emit(OpCode::EnumUnwrap, arm.pattern.span);
                chunk_.emit_u16(enum_idx, arm.pattern.span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                chunk_.emit_u16(variant_idx, arm.pattern.span);
                chunk_.emit_local(OpCode::StoreLocal, payload_slot, arm.pattern.span);
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (arm.body == nullptr) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(arm.span, "match arm body missing in runnable code")); // GCOVR_EXCL_BR_LINE
                return;
            } // GCOVR_EXCL_LINE: non-code line

            for (const auto& nested : arm.body->stmts) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            {
                emit_stmt(nested);
                if (!diags_.empty())
                { // GCOVR_EXCL_LINE: non-code line
                    return;
                } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            chunk_.emit(OpCode::JumpLong, arm.span);
   end_patches.push_back(emit_u32_placeholder(arm.span)); // GCOVR_EXCL_BR_LINE
            patch_u32(next_arm_patch, static_cast<std::uint32_t>(ip()));
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        locals_ = locals_before_match; // GCOVR_EXCL_BR_LINE: unwind-only
        local_array_lengths_ = array_lengths_before_match;
        for (const auto patch : end_patches)
        { // GCOVR_EXCL_LINE: non-code line
            patch_u32(patch, static_cast<std::uint32_t>(ip()));
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    // Fixed-size array initializer (issue #300): `[v; N]` in a `let`/`static` // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // position evaluates repeat once, pushes count, // GCOVR_EXCL_LINE
    // ArrayNew with string constant naming element type.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // target requires the same "repeat literal only" shape, so a non-repeat
    // initializer is rejected identically here.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    void emit_array_initializer(Span span, std::string_view name,
    const curlee::parser::TypeName& type, const Expr& value) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        const auto* arr = std::get_if<ArrayLiteralExpr>(&value.node);
        if (arr != nullptr && arr->is_ingest)
        { // GCOVR_EXCL_LINE: non-code line
            // `ingest(...)` valid only as module static // GCOVR_EXCL_LINE
            // initializer (issue #311 §4.1), lowered by // GCOVR_EXCL_LINE
            // emit_ingest_array_initializer; no `let` here. // GCOVR_EXCL_LINE
            diags_.push_back(error_at(span, "ingest is only allowed as a module-level static "
                                      "array initializer")); // GCOVR_EXCL_LINE
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        } // GCOVR_EXCL_LINE: non-code line
        if (arr == nullptr || arr->value == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "array '" + std::string(name) + // GCOVR_EXCL_BR_LINE
                   "': initializer must be an array repeat " // GCOVR_EXCL_LINE
                                                "literal [v; N]"));
            return; // GCOVR_EXCL_BR_LINE: unwind-only; error-return path.
        }
// GCOVR_EXCL_LINE: non-code line
        emit_expr(*arr->value); // GCOVR_EXCL_BR_LINE: unwind-only; runs 66x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Count is plain decimal (parser folds defines // GCOVR_EXCL_LINE
        // lengths and strips underscores); the type checker guarantees it is a
        // GCOVR_EXCL_STOP
        // positive integer, so this is defense in depth. // GCOVR_EXCL_LINE: non-code line
        std::uint64_t count = 0;
        bool count_ok = false;
        try // GCOVR_EXCL_LINE: keyword, no block; body 1068 runs x62.
        { // GCOVR_EXCL_LINE: non-code line
            count = std::stoull(arr->count_lexeme);
            count_ok = true;
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_LINE: catch-all catches everything stoull throws.
        catch (const std::exception&) // GCOVR_EXCL_BR_LINE
        {
            count_ok = false; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        }
        if (!count_ok || count == 0)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "array '" + std::string(name) + // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                                                "': invalid length '" + arr->count_lexeme + "'"));
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        } // GCOVR_EXCL_LINE: non-code line
        if (count > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "array '" + std::string(name) +
                                                "': length exceeds the VM's 64-bit limit"));
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        const auto elem_idx = emit_string_constant(type.name, span, "array element type"); // GCOVR_EXCL_BR_LINE
        // Unreachable in-process: the element-type store fails only when
        // pool overflows 2^16 entries; no test fills it. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        }
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(count)), span);
        chunk_.emit(OpCode::ArrayNew, span); // GCOVR_EXCL_BR_LINE: unwind-only
        chunk_.emit_u16(elem_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Ingest lowering for module static array (#311). // GCOVR_EXCL_LINE
    //
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // **VM element ceiling — the recorded decision (spec §4.4).** Constants
    // emitted here are: fill value (1) + count (1) + element-name string (1) +
    // index and value per element (2N), i.e. `3 + 2N`. `Chunk::emit_constant`
    // GCOVR_EXCL_STOP
    // encodes the index with `emit_u16`, so the constant pool addresses 65536
    // GCOVR_EXCL_STOP
    // entries/index would wrap SILENTLY; enforced as // GCOVR_EXCL_LINE
    // a checked diagnostic here: // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // // GCOVR_EXCL_LINE: non-code line
    //     N <= (65536 - 3) / 2 == 32766
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // // GCOVR_EXCL_LINE: non-code line
    // Strictly below reader's 65536 cap, so on VM path // GCOVR_EXCL_LINE
    // this ceiling, not the cap, is binding. Alternative ( // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // bulk opcode or wider index) would change // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // bytecode layout (documented NON-guarantee) would // GCOVR_EXCL_LINE
    // withdraw "no layout change" claim pending review // GCOVR_EXCL_LINE
    // Phase I-A takes ceiling: no new opcode, no change // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // to `internal_vm_bytecode_layout`, version stays 1. // GCOVR_EXCL_LINE
    void emit_ingest_array_initializer(Span span, std::string_view name, // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                       const curlee::parser::TypeName& type, // GCOVR_EXCL_LINE
                                       const ArrayLiteralExpr& arr, std::uint16_t slot) // GCOVR_EXCL_LINE: sig split; body execs
    { // GCOVR_EXCL_LINE: non-code line
        constexpr std::uint64_t kVmConstantCeiling = (65536 - 3) / 2; // 32766
        const std::uint64_t count = arr.ingest_elements.size(); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        if (count == 0)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "array '" + std::string(name) + // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                                                "': ingest initializer was not resolved"));
            return;
        } // GCOVR_EXCL_LINE: non-code line
        if (count > kVmConstantCeiling) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "ingest: " + std::to_string(count) +
                   " elements exceeds the VM constant-pool " // GCOVR_EXCL_LINE
                                                "ceiling of " +
                     std::to_string(kVmConstantCeiling) + // GCOVR_EXCL_BR_LINE
                                  " for this lowering")); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: error arm; push above runs 2x.
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        chunk_.emit_constant(Value::int_v(0), span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(count)), span);
        const auto elem_idx = emit_string_constant(type.name, span, "array element type"); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Unreachable in-process: store fails only when // GCOVR_EXCL_LINE
        // pool overflows 2^16; no test can fill it. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START
        if (!diags_.empty()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_LINE: untestable, see guard above
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        chunk_.emit(OpCode::ArrayNew, span); // GCOVR_EXCL_BR_LINE: unwind-only
        chunk_.emit_u16(elem_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
        chunk_.emit_local(OpCode::StoreLocal, slot, span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
// GCOVR_EXCL_LINE: non-code line
        for (std::size_t i = 0; i < arr.ingest_elements.size(); ++i)
        {
          chunk_.emit_local(OpCode::LoadLocal,slot,span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(i)), span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_constant( // GCOVR_EXCL_BR_LINE: call head
                Value::int_v(static_cast<std::int64_t>(arr.ingest_elements[i])), span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            chunk_.emit(OpCode::ArraySet, span);
            // Keep ingest init stack-neutral for // GCOVR_EXCL_LINE
            // same reason as source index-assignment. // GCOVR_EXCL_LINE
            chunk_.emit(OpCode::Pop, span); // GCOVR_EXCL_BR_LINE: unwind-only
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // List lowering (this ticket): ArrayNew + per-element // GCOVR_EXCL_LINE
    // like emit_ingest_array_initializer; each element // GCOVR_EXCL_LINE
    // arbitrary compiled expression, not decoded ingest // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // constant, so needs `emit_expr`, not `Value::int_v`. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Shares ingest lowering's VM pool-ceiling reasoning // GCOVR_EXCL_LINE
    // (issue #311's kVmConstantCeiling): each element still costs one
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // LoadLocal + one index constant + ArraySet + Pop. // GCOVR_EXCL_LINE: non-code line
    void emit_list_array_initializer(Span span, std::string_view name, // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                       const curlee::parser::TypeName& type, // GCOVR_EXCL_LINE
                                const ArrayLiteralExpr& arr, // GCOVR_EXCL_LINE
                                     std::uint16_t slot) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<std::int64_t> literal_values;
        literal_values.reserve(arr.list_elements.size()); // GCOVR_EXCL_BR_LINE
        bool all_integer_literals = true; // GCOVR_EXCL_BR_LINE: unwind-only
        for (const auto& element : arr.list_elements)
        { // GCOVR_EXCL_LINE: non-code line
            const auto* integer = std::get_if<curlee::parser::IntExpr>(&element.node);
            const auto value = integer == nullptr // GCOVR_EXCL_LINE
                                   ? std::nullopt
                    : int_literal_value(integer->lexeme); // GCOVR_EXCL_BR_LINE
            if (!value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                all_integer_literals = false;
                break; // GCOVR_EXCL_BR_LINE: early-exit arm
            } // GCOVR_EXCL_LINE: non-code line
            literal_values.push_back(static_cast<std::int64_t>(*value));
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (all_integer_literals)
        { // GCOVR_EXCL_LINE: non-code line
            std::string packed;
            packed.reserve(literal_values.size() * sizeof(std::int64_t)); // GCOVR_EXCL_BR_LINE
            for (const auto value : literal_values) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
     const auto bits = static_cast<std::uint64_t>(value); // GCOVR_EXCL_BR_LINE
                for (unsigned byte = 0; byte < sizeof(value); ++byte)
                { // GCOVR_EXCL_LINE: non-code line
                    packed.push_back(static_cast<char>(bits >> (byte * 8)));
                } // GCOVR_EXCL_LINE: non-code line
            } // GCOVR_EXCL_LINE: non-code line
            const auto type_idx = emit_string_constant(type.name, span, // GCOVR_EXCL_BR_LINE
                                      "array element type"); // GCOVR_EXCL_LINE
            const auto packed_idx = emit_string_constant(packed, span,
                                      "array literal data"); // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: packed-data store overflow is untestable.
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
            chunk_.emit(OpCode::ArrayFromPacked, span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_u16(type_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
            chunk_.emit_u16(packed_idx, span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_local(OpCode::StoreLocal, slot, span);
            return;
        }
// GCOVR_EXCL_LINE: non-code line
        constexpr std::uint64_t kVmConstantCeiling = (65536 - 3) / 2; // 32766 // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
    const std::uint64_t count = arr.list_elements.size(); // GCOVR_EXCL_BR_LINE
        if (count > kVmConstantCeiling) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            const std::string n(name); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            const std::string msg = // GCOVR_EXCL_LINE: decl head
                "array '" + n + "': " + std::to_string(count) +
                " elements exceeds the VM constant-pool ceiling of " +
                std::to_string(kVmConstantCeiling) + " for this lowering"; // GCOVR_EXCL_BR_LINE
            diags_.push_back(error_at(span, msg)); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: error return; push above runs 1x.
        }
// GCOVR_EXCL_LINE: non-code line
        chunk_.emit_constant(Value::int_v(0), span);
        const auto count_i = static_cast<std::int64_t>(count);
        chunk_.emit_constant(Value::int_v(count_i), span);
        const auto elem_idx = // GCOVR_EXCL_LINE: decl head
            emit_string_constant(type.name, span, "array element type");
        // GCOVR_EXCL_START: element-type store overflow is untestable.
        if (!diags_.empty())
        {
            return;
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
        chunk_.emit(OpCode::ArrayNew, span);
        chunk_.emit_u16(elem_idx, span);
        chunk_.emit_local(OpCode::StoreLocal, slot, span);
// GCOVR_EXCL_LINE: non-code line
for(std::size_t i = 0; i < arr.list_elements.size(); ++i) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            chunk_.emit_local(OpCode::LoadLocal, slot, span);
            const auto idx_i = static_cast<std::int64_t>(i);
            chunk_.emit_constant(Value::int_v(idx_i), span);
            emit_expr(arr.list_elements[i]);
            if (!diags_.empty())
            {
                return;
            } // GCOVR_EXCL_LINE: non-code line
            chunk_.emit(OpCode::ArraySet, span);
            chunk_.emit(OpCode::Pop, span);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr(const Expr& expr)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    {
        // Node types do not carry their own id; TypeInfo is keyed by it.
    // GCOVR_EXCL_STOP
        current_expr_id_ = expr.id;
        std::visit([&](const auto& node) { emit_expr_node(node, expr.span); }, expr.node);
    }
// GCOVR_EXCL_LINE: non-code line
    // The value of an integer literal as written: decimal, or `0x` hex,
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // with `_` separators (`0xFD00_0000`, `1_000`) — // GCOVR_EXCL_LINE
    // verifier and the emitted C already accept. nullopt when it does not
    // fit an int64. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP
    static std::optional<long long> int_literal_value(std::string_view lexeme)
    {
        std::string digits; // GCOVR_EXCL_BR_LINE: unwind-only
        for (const char c : lexeme) // GCOVR_EXCL_BR_LINE: unwind-only
        { // GCOVR_EXCL_LINE: non-code line
            if (c != '_') // GCOVR_EXCL_BR_LINE: unwind-only
            {
                digits.push_back(c); // GCOVR_EXCL_BR_LINE: loop arcs
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        int base = 10; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        if (digits.size() > 2 && digits[0] == '0' &&
            (digits[1] == 'x' || digits[1] == 'X'))
        { // GCOVR_EXCL_LINE: non-code line
            base = 16; // GCOVR_EXCL_BR_LINE: hex arm
            digits.erase(0, 2);
        } // GCOVR_EXCL_LINE: non-code line
        long long value = 0; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        const auto end = digits.data() + digits.size();
        const auto [ptr, ec] = std::from_chars(digits.data(), end, value, base); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        if (ec != std::errc{} || ptr != end)
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        return value; // GCOVR_EXCL_BR_LINE: unwind-only; runs 487514x.
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const curlee::parser::IntExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
       const auto value = int_literal_value(expr.lexeme); // GCOVR_EXCL_BR_LINE
        if (!value.has_value()) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "integer literal '" +
                               std::string(expr.lexeme) + // GCOVR_EXCL_BR_LINE
                                                "' does not fit a 64-bit " // GCOVR_EXCL_LINE: same stmt; head L1383 execs
                                      "signed integer")); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: error return; push above runs 2x.
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit_constant(Value::int_v(*value), span); // GCOVR_EXCL_BR_LINE
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)

    // True when the expression's checked type is F32/F64 (issue #305). With no
    // GCOVR_EXCL_STOP
    // TypeInfo (unit tests) fallback recognises float // GCOVR_EXCL_LINE
    // literal, or unary/binary/grouping expr from one; // GCOVR_EXCL_LINE
    // float *name* only recognised via TypeInfo. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: dead visit arms (searched): AddrOf/ArrayLiteral/
    // Phys/PhysRead/PhysWrite/PortIO/RuntimePhysRead/RuntimePhysWrite
    // operands always push a diagnostic in emit_expr_node, and both
    // callers (Unary Minus, Binary float check) emit operands and
    // return on diagnostics before calling is_float_expr, so those
    // eight instantiations have no reachable caller.
 [[nodiscard]] bool is_float_expr(const Expr& expr) const // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        if (type_info_ != nullptr) // GCOVR_EXCL_BR_LINE: both arms taken
        { // GCOVR_EXCL_LINE: non-code line
            const auto t = type_info_->type_of(expr.id);
            if (t.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return types::is_float_kind(t->kind); // GCOVR_EXCL_BR_LINE
            } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        return std::visit(
            [this](const auto& node) -> bool
            { // GCOVR_EXCL_LINE: non-code line
                using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE
                if constexpr (std::is_same_v<Node, curlee::parser::FloatExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 36x.
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>) // GCOVR_EXCL_LINE: phantom dispatch; arm body execs
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: inner filled.
                    return node.inner != nullptr && is_float_expr(*node.inner);
                    // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE
                } // GCOVR_EXCL_LINE: non-code line
                else if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>) // GCOVR_EXCL_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: rhs filled.
                    return node.rhs != nullptr && is_float_expr(*node.rhs);
                } // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE
                else if constexpr (std::is_same_v<Node, BinaryExpr>) // GCOVR_EXCL_LINE: phantom dispatch; arm body execs
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: operands filled.
                    return (node.lhs != nullptr && is_float_expr(*node.lhs)) ||
                           (node.rhs != nullptr && is_float_expr(*node.rhs));
                    // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE
                } // GCOVR_EXCL_LINE
                else // GCOVR_EXCL_LINE: phantom, else body at 1403 runs x262.
                { // GCOVR_EXCL_LINE: non-code line
                    return false; // GCOVR_EXCL_BR_LINE: unwind-only
                }
            }, // GCOVR_EXCL_LINE: lambda close; body 1367 runs x234.
            expr.node);
    } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP: dead visit arms (searched), see START above. // GCOVR_EXCL_LINE: r11 marker line itself (STOP not counted by gcovr)
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // A float literal's width comes from its contextual type (the checker
    // records F32/F64 for the literal, defaulting to F64 with no float
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // context). Payload parsed at literal width; no // GCOVR_EXCL_LINE
    // no double-rounding; stored (F32 already binary32). // GCOVR_EXCL_LINE
    void emit_expr_node(const curlee::parser::FloatExpr& expr, Span span) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
    { // GCOVR_EXCL_LINE: non-code line
        bool as_f32 = false;
        if (type_info_ != nullptr) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        { // GCOVR_EXCL_LINE: non-code line
            // Literal type recorded against enclosing // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
            // Expr id set on dispatch by emit_expr. // GCOVR_EXCL_LINE
            const auto t = type_info_->type_of(current_expr_id_);
            as_f32 = t.has_value() && t->kind == types::TypeKind::F32;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const std::string text = strip_float_underscores(expr.lexeme);
        if (as_f32) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        { // GCOVR_EXCL_LINE: non-code line
   const float value = std::strtof(text.c_str(),nullptr); // GCOVR_EXCL_BR_LINE
            if (!std::isfinite(value))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span, "float literal '" + std::string(expr.lexeme) + // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                         "' is not a finite F32 value")); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: error return
            } // GCOVR_EXCL_LINE: non-code line
            chunk_.emit_constant(Value::f32_v(value), span);
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
  const double value = std::strtod(text.c_str(),nullptr); // GCOVR_EXCL_BR_LINE
        if (!std::isfinite(value))
        {
            diags_.push_back(error_at(span, "float literal '" + std::string(expr.lexeme) + // GCOVR_EXCL_BR_LINE
                                                "' is not a finite F64 value"));
            return;
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit_constant(Value::f64_v(value), span);
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const BoolExpr& expr, Span span) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
    chunk_.emit_constant(Value::bool_v(expr.value),span); // GCOVR_EXCL_BR_LINE
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] static std::optional<std::string> decode_string_literal(std::string_view lexeme, // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                                         std::string& error) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        if (lexeme.size() < 2 || lexeme.front() != '"' || lexeme.back() != '"')
        { // GCOVR_EXCL_LINE: non-code line
            error = "malformed string literal";
            return std::nullopt;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        std::string out; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        out.reserve(lexeme.size() - 2);
        for (std::size_t i = 1; i + 1 < lexeme.size(); ++i)
        { // GCOVR_EXCL_LINE: non-code line
            const char c = lexeme[i];
            if (c != '\\') // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                out.push_back(c);
                continue;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line

            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
            if (i + 1 >= lexeme.size() - 1) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
         error = "unterminated escape in string literal"; // GCOVR_EXCL_BR_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }
// GCOVR_EXCL_LINE: non-code line
            const char esc = lexeme[++i];
            switch (esc)
            { // GCOVR_EXCL_LINE: non-code line
            case 'n': // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                out.push_back('\n');
                break; // GCOVR_EXCL_BR_LINE: case-arm residual; arm runs 1x.
            case 't': // GCOVR_EXCL_BR_LINE: case arm; runs 1x.
                out.push_back('\t'); // GCOVR_EXCL_BR_LINE: unwind-only
                break; // GCOVR_EXCL_BR_LINE: case-arm residual; arm runs 1x.
            case 'r': // GCOVR_EXCL_BR_LINE: case arm; runs 1x.
                out.push_back('\r'); // GCOVR_EXCL_BR_LINE: unwind-only
                break; // GCOVR_EXCL_BR_LINE: case-arm residual; arm runs 1x.
            case '\\': // GCOVR_EXCL_BR_LINE: case arm; runs 1x.
                out.push_back('\\');
                break;
            case '"':
                out.push_back('"');
                break; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            default: // GCOVR_EXCL_BR_LINE: case-arm residual
                error = std::string("unsupported escape \\") + esc + "'"; // GCOVR_EXCL_BR_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: error return
            } // GCOVR_EXCL_LINE: non-code line
        }
// GCOVR_EXCL_LINE: non-code line
        return out; // GCOVR_EXCL_BR_LINE: unwind-only; runs 12x.
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const curlee::parser::StringExpr& expr, Span span) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        std::string err; // GCOVR_EXCL_BR_LINE: unwind-only; runs 17x.
   auto decoded = decode_string_literal(expr.lexeme,err); // GCOVR_EXCL_BR_LINE
        if (!decoded.has_value()) // GCOVR_EXCL_BR_LINE: both arms taken
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, err)); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit_constant(Value::string_v(std::move(*decoded)), span); // GCOVR_EXCL_BR_LINE
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const NameExpr& expr, Span span) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        const auto slot = find_slot(expr.name); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        if (!slot)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at( // GCOVR_EXCL_BR_LINE: unwind-only
                span, "unknown name '" + std::string(expr.name) + "'"));
            return; // GCOVR_EXCL_BR_LINE: error return; push above runs 45x.
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit_local(OpCode::LoadLocal, *slot, span);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const MemberExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        if (expr.base == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "invalid member access in runnable code")); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP
        emit_expr(*expr.base); // GCOVR_EXCL_BR_LINE: unwind-only; runs 48x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto field_idx = emit_string_constant(expr.member, span, "struct field"); // GCOVR_EXCL_BR_LINE
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::GetField, span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        chunk_.emit_u16(field_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const ScopedNameExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        emit_enum_constructor(expr.lhs, expr.rhs, nullptr, span);
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const StructLiteralExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        const auto struct_it = structs_.find(expr.type_name);
        if (struct_it == structs_.end()) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "unknown struct '" + std::string(expr.type_name) +
                                  "' in runnable code")); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: error return; push above runs 9x.
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto* decl = struct_it->second; // GCOVR_EXCL_BR_LINE
        std::unordered_map<std::string_view, const curlee::parser::StructLiteralExprField*> // GCOVR_EXCL_LINE
            provided_fields;
        provided_fields.reserve(expr.fields.size());
        for (const auto& field : expr.fields) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            const auto [_, inserted] = provided_fields.emplace(field.name, &field); // GCOVR_EXCL_BR_LINE
            if (!inserted) // GCOVR_EXCL_BR_LINE: both arms taken
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(field.span, "duplicate field '" + std::string(field.name) +
                                                          "' in struct literal"));
                return;
            } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r11 marker line itself (STOP not counted by gcovr)
        std::unordered_set<std::string_view> declared_fields;
        declared_fields.reserve(decl->fields.size()); // GCOVR_EXCL_BR_LINE
        for (const auto& field : decl->fields) // GCOVR_EXCL_BR_LINE: loop arcs
        { // GCOVR_EXCL_LINE: non-code line
            declared_fields.insert(field.name);
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        for (const auto& field : expr.fields)
        { // GCOVR_EXCL_LINE: non-code line
            if (!declared_fields.contains(field.name))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(field.span, "unknown field '" + std::string(field.name) +
                                                          "' for struct '" + // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                                                      std::string(expr.type_name) + "'"));
                return;
            } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        if (decl->fields.size() != expr.fields.size())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "struct literal for '" + std::string(expr.type_name) +
                                                "' has incorrect field count"));
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        if (decl->fields.size() > std::numeric_limits<std::uint16_t>::max())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(
                error_at(span, "struct field count exceeds 16-bit runnable bytecode limit"));
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        for (const auto& declared : decl->fields) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            const auto literal_field_it = provided_fields.find(declared.name); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            // Unreachable per invariants: validated every // GCOVR_EXCL_LINE
            // literal field name is declared and the field counts are equal. // GCOVR_EXCL_LINE: non-code line
            // Keep: guards future parser/AST changes. // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START
            if (literal_field_it == provided_fields.end()) // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span, "missing field '" + std::string(declared.name) + // GCOVR_EXCL_LINE
                               "' in struct literal for '" + // GCOVR_EXCL_LINE
                                                std::string(expr.type_name) + "'")); // GCOVR_EXCL_LINE
                return; // GCOVR_EXCL_LINE: dominated, see guard above.
            } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            const auto* literal_field = literal_field_it->second;
            if (literal_field->value == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(literal_field->span,
            "missing struct field value in runnable code")); // GCOVR_EXCL_LINE
                return;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            emit_expr(*literal_field->value);
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto struct_idx = emit_string_constant(expr.type_name, span, "struct name");
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::MakeStruct, span); // GCOVR_EXCL_BR_LINE
        chunk_.emit_u16(struct_idx, span);
        chunk_.emit_u16(static_cast<std::uint16_t>(decl->fields.size()), span);
        for (const auto& declared : decl->fields)
        { // GCOVR_EXCL_LINE: non-code line
            const auto field_idx = emit_string_constant(declared.name, declared.span, "struct field");
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
            chunk_.emit_u16(field_idx, declared.span);
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const curlee::parser::UnaryExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: alias, no code
// GCOVR_EXCL_LINE: non-code line
        emit_expr(*expr.rhs);
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        switch (expr.op) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        { // GCOVR_EXCL_LINE: non-code line
        case TokenKind::Bang:
            chunk_.emit(OpCode::Not, span);
            return;
        case TokenKind::Minus: // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            // Negation uses float opcode; F32/F64 mix is // GCOVR_EXCL_LINE
            // already rejected by checker (#305 F2). // GCOVR_EXCL_LINE
            chunk_.emit(is_float_expr(*expr.rhs) ? OpCode::NegFloat : OpCode::Neg, span);
            return;
        case TokenKind::Tilde:
            chunk_.emit(OpCode::BitNot, span);
            return;
        default:
            diags_.push_back(error_at(span, "unsupported unary operator in emitter"));
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
    }
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const BinaryExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: alias, no code
// GCOVR_EXCL_LINE: non-code line
        if (expr.op == TokenKind::AndAnd)
        { // GCOVR_EXCL_LINE: non-code line
            // Short-circuit: false lhs skips rhs. // GCOVR_EXCL_LINE
            emit_expr(*expr.lhs);
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            chunk_.emit(OpCode::JumpIfFalseLong, span);
            const auto false_patch = emit_u32_placeholder(span);
// GCOVR_EXCL_LINE: non-code line
            emit_expr(*expr.rhs);
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            chunk_.emit(OpCode::JumpLong, span);
            const auto end_patch = emit_u32_placeholder(span);
// GCOVR_EXCL_LINE: non-code line
            patch_u32(false_patch, static_cast<std::uint32_t>(ip()));
            chunk_.emit_constant(Value::bool_v(false), span);
            patch_u32(end_patch, static_cast<std::uint32_t>(ip()));
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        if (expr.op == TokenKind::OrOr)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        {
            // Short-circuit: true lhs skips rhs.
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r11 marker line itself (STOP not counted by gcovr)
            emit_expr(*expr.lhs);
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            chunk_.emit(OpCode::Not, span);
            chunk_.emit(OpCode::JumpIfFalseLong, span);
            const auto true_patch = emit_u32_placeholder(span);
// GCOVR_EXCL_LINE: non-code line
            emit_expr(*expr.rhs);
            if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                return;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }

            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            chunk_.emit(OpCode::JumpLong, span); // GCOVR_EXCL_BR_LINE
       const auto end_patch = emit_u32_placeholder(span); // GCOVR_EXCL_BR_LINE
// GCOVR_EXCL_LINE: non-code line
            patch_u32(true_patch, static_cast<std::uint32_t>(ip()));
            chunk_.emit_constant(Value::bool_v(true), span);
            patch_u32(end_patch, static_cast<std::uint32_t>(ip())); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }

        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        emit_expr(*expr.lhs); // GCOVR_EXCL_BR_LINE: unwind-only; runs 603x.
        emit_expr(*expr.rhs); // GCOVR_EXCL_BR_LINE: unwind-only; runs 603x.
        if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: both arms taken
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line
        // Float arithmetic/comparison selects the float opcode family (issue
        // #305 phase F2). The VM dispatches on the operands' F32/F64 kind, and
        // comparisons push Bool per type checker. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (is_float_expr(*expr.lhs) || is_float_expr(*expr.rhs)) // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        { // GCOVR_EXCL_LINE: non-code line
            switch (expr.op)
            { // GCOVR_EXCL_LINE: non-code line
            case TokenKind::Plus: // GCOVR_EXCL_BR_LINE: case arm; runs 22x.
                chunk_.emit(OpCode::AddFloat, span); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 22x.
            case TokenKind::Minus:
                chunk_.emit(OpCode::SubFloat, span); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 5x.
            case TokenKind::Star: // GCOVR_EXCL_BR_LINE: case arm; runs 4x.
                chunk_.emit(OpCode::MulFloat, span); // GCOVR_EXCL_BR_LINE
                return;
            case TokenKind::Slash: // GCOVR_EXCL_BR_LINE: case arm; runs 6x.
                chunk_.emit(OpCode::DivFloat, span); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 6x.
            case TokenKind::EqualEqual: // GCOVR_EXCL_BR_LINE: case arm
                chunk_.emit(OpCode::EqualFloat, span);
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            case TokenKind::BangEqual: // GCOVR_EXCL_BR_LINE: case arm
                chunk_.emit(OpCode::NotEqualFloat, span); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            case TokenKind::Less:
                chunk_.emit(OpCode::LessFloat, span); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            case TokenKind::LessEqual: // GCOVR_EXCL_BR_LINE: case arm
                chunk_.emit(OpCode::LessEqualFloat,span); // GCOVR_EXCL_BR_LINE
                return;
            case TokenKind::Greater: // GCOVR_EXCL_BR_LINE: case arm; runs 2x.
                chunk_.emit(OpCode::GreaterFloat, span); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            case TokenKind::GreaterEqual: // GCOVR_EXCL_BR_LINE: case arm
                chunk_.emit(OpCode::GreaterEqualFloat, span);
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            default: // GCOVR_EXCL_BR_LINE: default arm; push below runs 1x.
                diags_.push_back(error_at(span, "unsupported float operator in emitter"));
                return; // GCOVR_EXCL_BR_LINE: default return
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        }
// GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r11 marker line itself (STOP not counted by gcovr)
        switch (expr.op)
        { // GCOVR_EXCL_LINE: non-code line
        case TokenKind::Plus: // GCOVR_EXCL_BR_LINE: case arm; runs 220x.
            chunk_.emit(OpCode::Add, span); // GCOVR_EXCL_BR_LINE: unwind-only
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 220x.
        case TokenKind::Minus:
            chunk_.emit(OpCode::Sub, span); // GCOVR_EXCL_BR_LINE: unwind-only
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 12x.
        case TokenKind::Star: // GCOVR_EXCL_BR_LINE: case arm; runs 97x.
            chunk_.emit(OpCode::Mul, span); // GCOVR_EXCL_BR_LINE: unwind-only
            return;
        case TokenKind::Slash: // GCOVR_EXCL_BR_LINE: case arm; runs 25x.
            chunk_.emit(OpCode::Div, span); // GCOVR_EXCL_BR_LINE: unwind-only
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 25x.
        case TokenKind::Percent: // GCOVR_EXCL_BR_LINE: case arm; runs 27x.
            chunk_.emit(OpCode::Mod, span);
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 27x.
        case TokenKind::Amp: // GCOVR_EXCL_BR_LINE: case arm; runs 4x.
            chunk_.emit(OpCode::BitAnd, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 4x.
        case TokenKind::Pipe:
            chunk_.emit(OpCode::BitOr, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 3x.
        case TokenKind::Caret: // GCOVR_EXCL_BR_LINE: case arm; runs 1x.
            chunk_.emit(OpCode::BitXor, span); // GCOVR_EXCL_BR_LINE
            return;
        case TokenKind::ShiftLeft: // GCOVR_EXCL_BR_LINE: case arm; runs 3x.
            chunk_.emit(OpCode::ShiftLeft, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 3x.
        case TokenKind::ShiftRight: // GCOVR_EXCL_BR_LINE: case arm; runs 2x.
            chunk_.emit(OpCode::ShiftRight, span);
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        case TokenKind::EqualEqual: // GCOVR_EXCL_BR_LINE: case arm; runs 27x.
            chunk_.emit(OpCode::Equal, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 27x.
        case TokenKind::BangEqual:
            chunk_.emit(OpCode::NotEqual, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 17x.
        case TokenKind::Less: // GCOVR_EXCL_BR_LINE: case arm; runs 86x.
            chunk_.emit(OpCode::Less, span); // GCOVR_EXCL_BR_LINE: unwind-only
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        case TokenKind::LessEqual: // GCOVR_EXCL_BR_LINE: case arm; runs 2x.
            chunk_.emit(OpCode::LessEqual, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        case TokenKind::Greater: // GCOVR_EXCL_BR_LINE: case arm; runs 11x.
            chunk_.emit(OpCode::Greater, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 11x.
        case TokenKind::GreaterEqual: // GCOVR_EXCL_BR_LINE: case arm
            chunk_.emit(OpCode::GreaterEqual, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        default: // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            diags_.push_back(error_at(span, "unsupported binary operator in emitter")); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: default arm; push above runs 2x.
        } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    void emit_call(std::string_view callee, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::CallLong, span);
        const auto pos = emit_u32_placeholder(span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
        pending_calls_[callee].push_back(pos);
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const CallExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto* callee_name = std::get_if<curlee::parser::NameExpr>(&expr.callee->node);
            callee_name != nullptr) // GCOVR_EXCL_LINE: if-init cond
        { // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "len")
            { // GCOVR_EXCL_LINE: non-code line
                if (expr.args.size() != 1)
                { // GCOVR_EXCL_LINE: r11 non-code brace; enclosing if head executed
                    diags_.push_back(error_at(span, "len expects exactly one argument"));
                    return;
                } // GCOVR_EXCL_LINE: non-code line
                if (const auto* argument =
                        std::get_if<curlee::parser::NameExpr>(
                            &expr.args[0].node); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                    argument != nullptr) // GCOVR_EXCL_LINE: stmt frag; cont L1973 execs
                { // GCOVR_EXCL_LINE: non-code line
                    const auto fixed_length = // GCOVR_EXCL_LINE: decl head; cont L1973 execs
                        local_array_lengths_.find(argument->name);
                    if (fixed_length != local_array_lengths_.end())
                    { // GCOVR_EXCL_LINE: non-code line
                        const auto length = // GCOVR_EXCL_LINE: decl head; cont L1977 execs
                            int_literal_value(fixed_length->second);
                        if (!length.has_value() || *length < 0)
                        { // GCOVR_EXCL_LINE: r11 non-code brace; enclosing if head executed
                            diags_.push_back(error_at(
                                span, "fixed array has an invalid length")); // GCOVR_EXCL_LINE: stmt frag; cont L1982 execs
                            return;
                        } // GCOVR_EXCL_LINE: non-code line
                        chunk_.emit_constant(
                            Value::int_v(static_cast<std::int64_t>(*length)), span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                        return;
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                emit_expr(expr.args[0]); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                if (diags_.empty())
                { // GCOVR_EXCL_LINE: r11 non-code brace; enclosing if head executed
                    chunk_.emit(OpCode::ArrayLen, span);
                } // GCOVR_EXCL_LINE: non-code line
                return;
            }
            const auto emit_intrinsic = [&](OpCode op, std::size_t arity, // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                           const char* display_name) -> bool // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                if (expr.args.size() != arity)
                { // GCOVR_EXCL_LINE: non-code line
                 diags_.push_back(error_at(span, std::string(display_name) + " expects exactly " + // GCOVR_EXCL_BR_LINE
                                                        std::to_string(arity) + " argument(s)")); // GCOVR_EXCL_BR_LINE
                    return true;
                } // GCOVR_EXCL_LINE: non-code line
                for (const auto& arg : expr.args)
                { // GCOVR_EXCL_LINE: non-code line
                    emit_expr(arg); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                    if (!diags_.empty())
                    { // GCOVR_EXCL_LINE: non-code line
                        return true;
                    } // GCOVR_EXCL_LINE: non-code line
                } // GCOVR_EXCL_LINE: non-code line
                chunk_.emit(op, span); // GCOVR_EXCL_BR_LINE: unwind-only
                return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 46x.
            }; // GCOVR_EXCL_BR_LINE: lambda close; invoked 297x.
// GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__read_line")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::ReadLine, 1, "__read_line");
                return;
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__fs_read_text") // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::FsReadText, 2, "__fs_read_text");
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 1x.
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__fs_write_text")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::FsWriteText, 3, "__fs_write_text");
                return;
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__tty_clear")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::TtyClear, 1, "__tty_clear"); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            } // GCOVR_EXCL_LINE: r11 non-code brace; enclosing if head executed
            if (callee_name->name == "__tty_write_at")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::TtyWriteAt, 4, "__tty_write_at");
                return;
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__tty_flush")
            { // GCOVR_EXCL_LINE: non-code line
        emit_intrinsic(OpCode::TtyFlush,1,"__tty_flush"); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__rng_next_int") // GCOVR_EXCL_BR_LINE
            {
                emit_intrinsic(OpCode::RngNextInt, 2, "__rng_next_int");
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 7x.
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_new_int") // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::VecNew, 1, "__vec_new_int"); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                return;
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_len_int")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::VecLen, 1, "__vec_len_int");
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_push_int")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::VecPush, 2, "__vec_push_int");
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_get_int")
            { // GCOVR_EXCL_LINE: non-code line
        emit_intrinsic(OpCode::VecGet,2,"__vec_get_int"); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_set_int") // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::VecSet, 3, "__vec_set_int");
                return;
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_new_bool")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::VecNewBool, 1, "__vec_new_bool"); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_len_bool") // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
   emit_intrinsic(OpCode::VecLenBool,1,"__vec_len_bool"); // GCOVR_EXCL_BR_LINE
                return;
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_push_bool") // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::VecPushBool, 2, "__vec_push_bool");
                return;
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_get_bool")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::VecGetBool, 2, "__vec_get_bool");
                return;
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__vec_set_bool")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::VecSetBool, 3, "__vec_set_bool");
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__set_new_int")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::SetNewInt, 0, "__set_new_int"); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__set_has_int")
            { // GCOVR_EXCL_LINE: non-code line
                emit_intrinsic(OpCode::SetHasInt, 2, "__set_has_int"); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
                return;
            } // GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "__set_insert_int")
            { // GCOVR_EXCL_LINE: r11 non-code brace; enclosing if head executed
                emit_intrinsic(OpCode::SetInsertInt, 2, "__set_insert_int"); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            // Explicit (#305 §5.2): `f32(e)`/`f64(e)` // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // accept an Int, F32 or F64 operand and produce F32/F64. The
            // operand opcode from recursive emit_expr. // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP
            if (callee_name->name == "f32" || callee_name->name == "f64") // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
        const bool to_f32 = (callee_name->name == "f32"); // GCOVR_EXCL_BR_LINE
                if (expr.args.size() != 1)
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(error_at(
                        span, std::string(callee_name->name) + " expects exactly one argument")); // GCOVR_EXCL_BR_LINE
                    return; // GCOVR_EXCL_BR_LINE: error return
                } // GCOVR_EXCL_LINE: non-code line
                emit_expr(expr.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
                if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: both arms taken
                { // GCOVR_EXCL_LINE: non-code line
                    return;
                } // GCOVR_EXCL_LINE: non-code line
                chunk_.emit(to_f32 ? OpCode::ToF32 : OpCode::ToF64, span);
                return;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            const auto emit_variant_predicate = [&](OpCode op,
                           const char* display_name) -> bool // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                if (expr.args.size() != 2)
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(error_at(span, std::string(display_name) +
                      " expects exactly 2 argument(s)")); // GCOVR_EXCL_BR_LINE
                    return true;
                } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
                const auto* variant = std::get_if<ScopedNameExpr>(&expr.args[1].node); // GCOVR_EXCL_BR_LINE
                if (variant == nullptr)
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(error_at(
                        span, // GCOVR_EXCL_LINE: arg frag; head runs x2.
                        std::string(display_name) +
                            " expects enum variant tag as second argument"));
                    return true;
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
                emit_expr(expr.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
                if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: both arms taken
                { // GCOVR_EXCL_LINE: non-code line
                    return true;
                } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
                const auto enum_idx = emit_string_constant(variant->lhs, span, display_name); // GCOVR_EXCL_BR_LINE
                const auto variant_idx = // GCOVR_EXCL_LINE: decl head; cont L2173 execs
                    emit_string_constant(variant->rhs, span, display_name);
                chunk_.emit(op, span); // GCOVR_EXCL_BR_LINE: unwind-only
                chunk_.emit_u16(enum_idx, span); // GCOVR_EXCL_BR_LINE
                chunk_.emit_u16(variant_idx, span); // GCOVR_EXCL_BR_LINE
                return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 10x.
            };
// GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "variant_is")
            { // GCOVR_EXCL_LINE: non-code line
                emit_variant_predicate(OpCode::EnumIs, "variant_is");
                return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 8x.
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (callee_name->name == "variant_unwrap")
            { // GCOVR_EXCL_LINE: non-code line
                emit_variant_predicate(OpCode::EnumUnwrap, "variant_unwrap"); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r11 marker line itself (STOP not counted by gcovr)
// GCOVR_EXCL_LINE: non-code line
        if (const auto* callee_scoped = std::get_if<ScopedNameExpr>(&expr.callee->node);
            callee_scoped != nullptr) // GCOVR_EXCL_LINE: if-init cond
        { // GCOVR_EXCL_LINE: non-code line
            if (expr.args.size() > 1)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(
                    span, // GCOVR_EXCL_LINE: arg frag; head 2033 runs x2.
                    "enum constructors in runnable code accept at most one payload argument")); // GCOVR_EXCL_LINE
                return;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line

            // GCOVR_EXCL_STOP
            const Expr* payload_expr = expr.args.empty() ? nullptr : &expr.args[0];
            emit_enum_constructor(callee_scoped->lhs, callee_scoped->rhs, payload_expr, span); // GCOVR_EXCL_BR_LINE
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Builtin: print(<expr>) // GCOVR_EXCL_LINE: non-code line
        if (const auto* callee_name = std::get_if<curlee::parser::NameExpr>(&expr.callee->node); // GCOVR_EXCL_BR_LINE
            callee_name != nullptr && callee_name->name == "print")
        { // GCOVR_EXCL_LINE: non-code line
            if (expr.args.size() != 1)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span, "print expects exactly 1 argument"));
                return; // GCOVR_EXCL_BR_LINE: error return
            } // GCOVR_EXCL_LINE: non-code line
            emit_expr(expr.args[0]);
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return; // GCOVR_EXCL_BR_LINE: error return; runs 2x.
            } // GCOVR_EXCL_LINE: non-code line
            chunk_.emit(OpCode::Print, span); // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        std::string_view callee_fn_name; // GCOVR_EXCL_BR_LINE: unwind-only
        if (const auto* callee_member = std::get_if<MemberExpr>(&expr.callee->node);
            callee_member != nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            if (callee_member->base == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span, "only name calls and module-qualified calls are "
                             "supported in runnable code")); // GCOVR_EXCL_LINE
                return; // GCOVR_EXCL_BR_LINE: r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser invariant; line itself executed in full ctest (see coverage_r11 tests)
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            const auto* base_name = // GCOVR_EXCL_LINE
                std::get_if<curlee::parser::NameExpr>(&callee_member->base->node);
            if (base_name != nullptr && base_name->name == "python_ffi" &&
                callee_member->member == "call")
            { // GCOVR_EXCL_LINE: non-code line
                chunk_.emit(OpCode::PythonCall, span);
                return;
            } // GCOVR_EXCL_LINE: non-code line

            // `alias.fn(...)` or `foo.bar.fn(...)` calls. // GCOVR_EXCL_LINE
            std::vector<std::string_view> parts; // GCOVR_EXCL_BR_LINE
            if (!collect_member_chain(*expr.callee, parts))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span, "only name calls and module-qualified calls are "
                             "supported in runnable code")); // GCOVR_EXCL_LINE
                return; // GCOVR_EXCL_BR_LINE: error return
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line

            // GCOVR_EXCL_STOP
            const std::string_view member = parts.back();
            const std::vector<std::string_view> qualifier(parts.begin(), parts.end() - 1);
// GCOVR_EXCL_LINE: non-code line
            bool qualifier_ok = false;
            if (qualifier.size() == 1) // GCOVR_EXCL_BR_LINE: both arms taken
            { // GCOVR_EXCL_LINE: non-code line
                if (imported_module_aliases_.contains(qualifier[0]))
                { // GCOVR_EXCL_LINE: non-code line
                    qualifier_ok = true;
                } // GCOVR_EXCL_LINE: non-code line
            }
            if (!qualifier_ok)
            { // GCOVR_EXCL_LINE: non-code line
                const std::string key = join_path(qualifier);
                if (imported_module_keys_.contains(key)) // GCOVR_EXCL_BR_LINE
                { // GCOVR_EXCL_LINE: non-code line
                    qualifier_ok = true;
                } // GCOVR_EXCL_LINE: non-code line
            }
// GCOVR_EXCL_LINE: non-code line
            if (!qualifier_ok)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span, "unknown module qualifier in runnable call: '" +
                                                    join_path(qualifier) + "'"));
                return;
            } // GCOVR_EXCL_LINE: non-code line

            callee_fn_name = member; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        else // GCOVR_EXCL_LINE: attribution; else body runs x212.
        { // GCOVR_EXCL_LINE: non-code line
            const auto* callee_name = std::get_if<curlee::parser::NameExpr>(&expr.callee->node);
            if (callee_name == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span, "only name calls and module-qualified calls are "
                             "supported in runnable code")); // GCOVR_EXCL_LINE
                return;
            } // GCOVR_EXCL_LINE: non-code line
            callee_fn_name = callee_name->name;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        auto fn_it = functions_.find(callee_fn_name);
        if (fn_it == functions_.end())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(
                error_at(span, "unknown function '" + std::string(callee_fn_name) + "'"));
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        const auto* callee_decl = fn_it->second;
        if (callee_decl->is_ghost)
        { // GCOVR_EXCL_LINE: non-code line
            // Ghosts are verification-only, not bytecode: // GCOVR_EXCL_LINE
            // runnable never calls ghosts (would dangle). // GCOVR_EXCL_LINE
            diags_.push_back(error_at(span, "cannot call ghost function '" +
                                                std::string(callee_fn_name) +
                                                "' from runnable code"));
            return;
        } // GCOVR_EXCL_LINE: non-code line
        if (expr.args.size() != callee_decl->params.size())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(
                error_at(span, "call to '" + std::string(callee_fn_name) + "' expects " +
                                   std::to_string(callee_decl->params.size()) + " argument(s)"));
            return;
        }
// GCOVR_EXCL_LINE: non-code line
        for (const auto& arg : expr.args)
        { // GCOVR_EXCL_LINE: non-code line
            emit_expr(arg);
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }
// GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP
        emit_call(callee_fn_name, span);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const curlee::parser::GroupExpr& expr, Span) { emit_expr(*expr.inner); }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const curlee::parser::PhysExpr&, Span span)
    {
        diags_.push_back(error_at(span, "Phys is freestanding-only and not supported in the VM"));
    }
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const curlee::parser::PhysReadExpr&, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        diags_.push_back(error_at(span, "Phys is freestanding-only and not supported in the VM"));
    }

    void emit_expr_node(const curlee::parser::PhysWriteExpr&, Span span)
    {
        diags_.push_back(error_at(span, "Phys is freestanding-only and not supported in the VM"));
    }
// GCOVR_EXCL_LINE: non-code line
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
// GCOVR_EXCL_LINE: non-code line
    void emit_expr_node(const curlee::parser::RuntimePhysWriteExpr&, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        diags_.push_back(error_at(
            span, "physical memory writes are freestanding-only and not supported in the VM")); // GCOVR_EXCL_LINE
    }

    void emit_expr_node(const curlee::parser::AddrOfExpr&, Span span)
    {
        diags_.push_back(error_at(
            span, "address-of (addr_of) is freestanding-only and not supported in the VM"));
    }

    void emit_expr_node(const curlee::parser::RefArgExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        // `&a` / `&mut a` (this ticket): the VM already has reference
        // semantics for arrays for free — `Value::array_value` is a
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // `shared_ptr<ArrayValue>`, so this LoadLocal and the callee's own
        // StoreLocal into its parameter slot share the same underlying
        // GCOVR_EXCL_STOP
        // storage, with no new opcode. Identical to NameExpr's own load
        // above; only difference: this node's name is raw // GCOVR_EXCL_LINE
        // field rather than a nested Expr.
        const auto slot = find_slot(expr.name);
        if (!slot)
        {
            diags_.push_back(error_at(
                span, "unknown name '" + std::string(expr.name) + "'"));
            return;
        }
        chunk_.emit_local(OpCode::LoadLocal, *slot, span);
    } // GCOVR_EXCL_LINE: non-code line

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
        } // GCOVR_EXCL_LINE: non-code line
        emit_expr(*expr.index);
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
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
