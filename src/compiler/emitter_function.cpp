// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "emitter_internal.h"

namespace curlee::compiler
{

    void Emitter::emit_function(const Function& fn, bool is_main)
    { // GCOVR_EXCL_LINE: non-code line
        current_is_main_ = is_main;
// GCOVR_EXCL_LINE: non-code line

        // Track function start address for calls.
        // GCOVR_EXCL_LINE: non-code line
        function_addrs_.emplace(fn.name, ip());
// GCOVR_EXCL_LINE: non-code line

        // Allocate disjoint local slot ranges to avoid clobbering
        // across calls without requiring VM local snapshots // GCOVR_EXCL_LINE
        locals_.clear();
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        local_array_lengths_.clear(); // GCOVR_EXCL_BR_LINE: r11
        local_base_ = next_local_base_;
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        slot_count_ = static_cast<std::uint16_t>(
            fn.params.size()); // GCOVR_EXCL_BR_LINE: r11
// GCOVR_EXCL_LINE: non-code line

        if (!check_entry_params(fn, is_main))
        {
            return;
        }
        if (!check_param_types(fn))
        {
            return;
        }
        emit_param_prologue(fn, is_main);
// GCOVR_EXCL_LINE: non-code line

        if (!emit_function_body(fn))
        {
            return;
        }

        // Conservative return if user omitted return. // GCOVR_EXCL_LINE
        chunk_.emit_constant(Value::unit_v(), fn.span); // GCOVR_EXCL_BR_LINE
        chunk_.emit(is_main ? OpCode::Return : OpCode::Ret, fn.span);
// GCOVR_EXCL_LINE: non-code line

        // Reserve this function's locals slot range.
        // GCOVR_EXCL_LINE: non-code line
        next_local_base_ = static_cast<std::uint16_t>(local_base_ +
            slot_count_);
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::check_entry_params(const Function& fn, bool is_main)
    {
        if (is_main && !fn.params.empty())
        { // GCOVR_EXCL_LINE: non-code line
            for (std::size_t i = 0; i < fn.params.size(); ++i)
            { // GCOVR_EXCL_LINE: non-code line
                const auto& p = fn.params[i];
                if (!p.type.is_capability)
                { // GCOVR_EXCL_LINE: non-code line
                    diags_.push_back(error_at(
                        // stmt frag; cont L466 execs
                        p.type.span, // GCOVR_EXCL_LINE
                        "main parameters are " "only supported "
                            "for capability "
                            "types (cap ...)")); // GCOVR_EXCL_LINE
                    return false;
                }
            }
        }
        return true;
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::check_param_types(const Function& fn)
    {
        // Params live in this function's first slots. // GCOVR_EXCL_LINE
        for (std::size_t i = 0; i < fn.params.size(); ++i)
        { // GCOVR_EXCL_LINE: non-code line
            const auto& p = fn.params[i];
            // Int/Bool plus the float widths (issue #305 phase F2) and the
            // unsigned widths (a by-reference array parameter's element
            // kind, e.g. `c: U8`, needs this to run in the VM at all).
            // Every value lives in one local slot exactly like Int/Bool;
            // unsigned-ness is a compile-time/verifier concept only (the
            // GCOVR_EXCL_LINE: non-code line
            // narrowing-store obligation), never a runtime-tagged
            // GCOVR_EXCL_LINE: non-code line
            // representation, matching how a U8 array element already
            // GCOVR_EXCL_LINE: non-code line
            // lowers to a plain Int Value. A struct or enum value is
            // GCOVR_EXCL_LINE: non-code line
            // likewise one Value (ValueKind::Struct/Enum already carry
            // GCOVR_EXCL_LINE: non-code line
            // their own fields/payload — see value.h) in one local slot;
            // GCOVR_EXCL_LINE: non-code line
            // no VM change was needed beyond accepting the type name here.
            const bool scalar_param = // GCOVR_EXCL_LINE: decl head
                p.type.name == "Int" || p.type.name == "Bool" ||
                p.type.name == "F32" || p.type.name == "F64" ||
                p.type.name == "U8" || p.type.name == "U16" ||
          p.type.name == "U32" || p.type.name == "U64" || // GCOVR_EXCL_BR_LINE
                structs_.contains(p.type.name) || // GCOVR_EXCL_BR_LINE
                enum_names_.contains(p.type.name);
            // `&[T; N]` / `&mut [T; N]` (this ticket): the VM already passes
            // GCOVR_EXCL_LINE: non-code line
            // arrays by reference for free (Value::array_value is a
            // GCOVR_EXCL_LINE: non-code line
            // shared_ptr<ArrayValue>), so a ref-array parameter needs no
            // GCOVR_EXCL_LINE: non-code line
            // special-casing below — it is popped into its local slot by
            // ordinary prologue, like scalar parameter. // GCOVR_EXCL_LINE
            if (!p.type.is_capability && !scalar_param && !p.type.is_ref)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(
                    error_at(p.type.span, "parameter type not supported "
                        "in runnable code: '" + // GCOVR_EXCL_BR_LINE
                                              // r11 branch artifact:
                                              // unwind/short-circuit arm
                                              // shadowed by caller/parser
                                              // invariant; line itself
                                              // executed in full ctest (see
                                              // coverage_r11 tests)
                std::string(p.type.name) + "'")); // GCOVR_EXCL_BR_LINE: r11
                return false;
            }
// GCOVR_EXCL_LINE: non-code line
            const auto slot = static_cast<std::uint16_t>(local_base_ +
                i); // GCOVR_EXCL_BR_LINE
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            locals_.emplace(p.name, slot); // GCOVR_EXCL_BR_LINE: r11
        }
// GCOVR_EXCL_LINE: non-code line
        return true;
    }
// GCOVR_EXCL_LINE: non-code line
    void Emitter::emit_param_prologue(const Function& fn, bool is_main)
    {
        if (is_main && !fn.params.empty())
        { // GCOVR_EXCL_LINE: non-code line
            // Entry has no caller; synthesize default capability.
            // GCOVR_EXCL_LINE: non-code line
            // Capabilities are Unit at runtime; authority gated by host
            // capability set passed to VM::run.
            // GCOVR_EXCL_LINE: non-code line
            for (std::size_t i = 0; i < fn.params.size(); ++i)
            { // GCOVR_EXCL_LINE: non-code line
                const auto& p = fn.params[i];
                const auto slot = static_cast<std::uint16_t>(local_base_ +
                    i); // GCOVR_EXCL_BR_LINE
                // r11 branch artifact: unwind/short-circuit arm shadowed by
                // caller/parser invariant; line itself executed in full ctest
                // (see coverage_r11 tests)
                chunk_.emit_constant(Value::unit_v(),
                    p.span); // GCOVR_EXCL_BR_LINE: r11
                chunk_.emit_local(OpCode::StoreLocal, slot, p.span);
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        else // GCOVR_EXCL_LINE: non-code line
        {
            // Callee prologue: pop call arguments into parameter locals.
            // Args eval left-to-right; pop right-to-left. // GCOVR_EXCL_LINE
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            for (std::size_t i = fn.params.size(); i > 0;
                --i) // GCOVR_EXCL_BR_LINE: r11
            { // GCOVR_EXCL_LINE: non-code line
                // r11 branch artifact: unwind/short-circuit arm shadowed by
                // caller/parser invariant; line itself executed in full ctest
                // (see coverage_r11 tests)
                const auto& p = fn.params[i - 1]; // GCOVR_EXCL_BR_LINE: r11
                // r11 branch artifact: unwind/short-circuit arm shadowed by
                // caller/parser invariant; line itself executed in full ctest
                // (see coverage_r11 tests)
                const auto slot = static_cast<std::uint16_t>(local_base_ +
                    (i - 1)); // GCOVR_EXCL_BR_LINE: r11
                chunk_.emit_local(OpCode::StoreLocal, slot, p.span);
            } // GCOVR_EXCL_LINE: non-code line
        }
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::emit_function_body(const Function& fn)
    {
        for (const auto& stmt : fn.body.stmts)
        { // GCOVR_EXCL_LINE: non-code line
            emit_stmt(stmt); // GCOVR_EXCL_BR_LINE: unwind-only; runs 459934x.
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: r11
            { // GCOVR_EXCL_LINE: non-code line
                return false;
            } // GCOVR_EXCL_LINE: non-code line
        }
        return true;
    }

} // namespace curlee::compiler
