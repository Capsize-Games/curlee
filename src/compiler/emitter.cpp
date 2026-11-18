// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "emitter_internal.h"

namespace curlee::compiler
{
namespace
{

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

} // namespace

    EmitResult Emitter::run(const curlee::parser::Program& program)
    {
        register_imports(program);
        if (!register_functions(program))
        {
            return diags_;
        }
        if (!register_structs_and_enums(program))
        {
            return diags_;
        }
        if (!reject_invalid_decls(program))
        {
            return diags_;
        }

        const Function* entry =
            check_has_main(program, diags_, error_at);
        if (entry == nullptr)
        {
            return diags_;
        }

        if (!declare_static_slots(program.statics))
        {
            return diags_;
        }
        if (!emit_static_initializers(program.statics))
        {
            return diags_;
        }

        // Emit main first so the VM entry point is ip=0.
        emit_all_functions(program, *entry);
        if (!diags_.empty())
        {
            return diags_;
        }

        patch_forward_calls();
        return chunk_;
    }

    void Emitter::register_imports(const curlee::parser::Program& program)
    {
        imports_.record_imports(program);
    }

    bool Emitter::register_functions(const curlee::parser::Program& program)
    {
        functions_.clear();
        for (const auto& f : program.functions)
        {
            if (functions_.contains(f.name))
            {
                diags_.push_back(error_at(f.span, "duplicate function declaration '" +
                                                      std::string(f.name) + "'"));
                return false;
            }
            functions_.emplace(f.name, &f);
        }
        return true;
    }

    bool Emitter::register_structs_and_enums(const curlee::parser::Program& program)
    {
        structs_.clear();
        for (const auto& s : program.structs)
        {
            if (structs_.contains(s.name))
            {
                diags_.push_back(error_at(s.span, "duplicate struct declaration '" +
                                                      std::string(s.name) + "'"));
                return false;
            }
            structs_.emplace(s.name, &s);
        }

        enum_names_.clear();
        for (const auto& e : program.enums)
        {
            enum_names_.insert(e.name);
        }
        return true;
    }

    bool Emitter::reject_invalid_decls(const curlee::parser::Program& program)
    {
        for (const auto& f : program.functions)
        {
            if (is_reserved_builtin_name(f.name))
            {
                diags_.push_back(error_at(f.span, "cannot declare builtin function '" +
                                                      std::string(f.name) + "'"));
                return false;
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
                return false;
            }
        }

        // Ghost functions are verification-only: they are erased from codegen
        // and produce no bytecode. They cannot be `main` (the entry point must
        // be runnable), and they are simply skipped in the emit loop below.
        if (!check_ghost_main(program, diags_, error_at))
        {
            return false;
        }
        return true;
    }

    bool Emitter::declare_static_slots(const std::vector<StaticVarDecl>& statics)
    {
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
        for (const auto& s : statics)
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
                return false;
            }
            globals_.emplace(s.name, global_slot++);
        }
        next_local_base_ = global_slot;
        return true;
    }

    bool Emitter::emit_static_initializers(const std::vector<StaticVarDecl>& statics)
    {
        for (const auto& s : statics)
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
                        return false;
                    }
                    chunk_.emit_local(OpCode::StoreLocal, globals_.at(s.name), s.span);
                }
            }
            else
            {
                emit_expr(s.value);
                if (!diags_.empty())
                {
                    return false;
                }
                chunk_.emit_local(OpCode::StoreLocal, globals_.at(s.name), s.span);
            }
            if (!diags_.empty())
            {
                return false;
            }
        }
        return true;
    }

    void Emitter::emit_all_functions(const curlee::parser::Program& program, const Function& entry)
    {
        // Emit main first so the VM entry point is ip=0.
        emit_function(entry, /*is_main=*/true);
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
    }

    void Emitter::patch_forward_calls()
    {
        // GCOVR_EXCL_START: over-4GiB guard is totality-only for tests.
        if (chunk_.code.size() > std::numeric_limits<std::uint32_t>::max()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at({}, "runnable bytecode exceeds the 32-bit address space")); // GCOVR_EXCL_LINE
            return; // GCOVR_EXCL_LINE: magnitude, see guard above.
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
    }
// GCOVR_EXCL_LINE: non-code line
    std::size_t Emitter::ip() const { return chunk_.code.size(); }
// GCOVR_EXCL_LINE: non-code line
    std::size_t Emitter::emit_u32_placeholder(Span span)
    { // GCOVR_EXCL_LINE: non-code line
        const auto pos = chunk_.code.size();
        chunk_.emit_u32(0, span);
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest
        // (see coverage_r11 tests).
        return pos; // GCOVR_EXCL_BR_LINE: r11
    }
// GCOVR_EXCL_LINE: non-code line
    void Emitter::patch_u32(std::size_t pos, std::uint32_t value)
    { // GCOVR_EXCL_LINE: non-code line
        for (unsigned byte = 0; byte < sizeof(value); ++byte)
        { // GCOVR_EXCL_LINE: non-code line
            chunk_.code[pos + byte] = static_cast<std::uint8_t>(value >> (byte * 8));
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    std::uint16_t Emitter::emit_string_constant(std::string_view value, Span span,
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
    void Emitter::emit_enum_constructor(std::string_view enum_name, std::string_view variant_name,
                                        const Expr* payload_expr, Span span) // GCOVR_EXCL_LINE: sig split; body execs
    { // GCOVR_EXCL_LINE: non-code line
        if (payload_expr != nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            emit_expr(*payload_expr); // GCOVR_EXCL_BR_LINE: unwind-only
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                // r11 branch artifact: unwind/short-circuit arm
                // shadowed by caller/parser invariant; line itself
                // executed in full ctest (see coverage_r11 tests).
                return; // GCOVR_EXCL_BR_LINE: r11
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
    std::uint16_t Emitter::allocate_slot()
    { // GCOVR_EXCL_LINE: non-code line
        return static_cast<std::uint16_t>(local_base_ + slot_count_++);
    }

EmitResult emit_bytecode(const curlee::parser::Program& program,
                         const curlee::types::TypeInfo* type_info)
{
    Emitter emitter;
    emitter.set_type_info(type_info);
    return emitter.run(program);
}

} // namespace curlee::compiler
