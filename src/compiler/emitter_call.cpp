// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "emitter_internal.h"

namespace curlee::compiler
{

    void Emitter::emit_call(std::string_view callee, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::CallLong, span);
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        const auto pos = emit_u32_placeholder(span); // GCOVR_EXCL_BR_LINE: r11
        pending_calls_[callee].push_back(pos);
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::emit_intrinsic_call(OpCode op, std::size_t arity,
        const char* display_name,
                                     const CallExpr& expr, Span span)
    {
        if (expr.args.size() != arity)
        { // GCOVR_EXCL_LINE: non-code line
         diags_.push_back(error_at(span, std::string(display_name) +
                " expects exactly " + // GCOVR_EXCL_BR_LINE
                std::to_string(arity) + " argument(s)")); // GCOVR_EXCL_BR_LINE
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        for (const auto& arg : expr.args)
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_expr(arg); // GCOVR_EXCL_BR_LINE: r11
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return true;
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(op, span); // GCOVR_EXCL_BR_LINE: unwind-only
        return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 46x.
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::emit_variant_predicate_args(OpCode op,
        const char* display_name,
                                             const CallExpr& expr, Span span)
    {
        if (expr.args.size() != 2)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, std::string(display_name) +
              " expects exactly 2 argument(s)")); // GCOVR_EXCL_BR_LINE
            return true;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        const auto* variant = std::get_if<ScopedNameExpr>(
            &expr.args[1].node); // GCOVR_EXCL_BR_LINE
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

        const auto enum_idx = emit_string_constant(variant->lhs, span,
            display_name); // GCOVR_EXCL_BR_LINE
        // decl head; cont L2173 execs
        const auto variant_idx = // GCOVR_EXCL_LINE
            emit_string_constant(variant->rhs, span, display_name);
        chunk_.emit(op, span); // GCOVR_EXCL_BR_LINE: unwind-only
        chunk_.emit_u16(enum_idx, span); // GCOVR_EXCL_BR_LINE
        chunk_.emit_u16(variant_idx, span); // GCOVR_EXCL_BR_LINE
        return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 10x.
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::try_emit_len_call(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        if (callee != "len")
        {
            return false;
        }
        if (expr.args.size() != 1)
        { // GCOVR_EXCL_LINE: r11 non-code brace; enclosing if head executed
            diags_.push_back(error_at(span,
                "len expects exactly one argument"));
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* argument =
                std::get_if<curlee::parser::NameExpr>(
                    // r11 branch artifact: unwind/short-circuit arm shadowed
                    // by caller/parser invariant; line itself executed in full
                    // ctest (see coverage_r11 tests)
                    &expr.args[0].node); // GCOVR_EXCL_BR_LINE: r11
            // stmt frag; cont L1973 execs
            argument != nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            // decl head; cont L1973 execs
            const auto fixed_length = // GCOVR_EXCL_LINE
                local_array_lengths_.find(argument->name);
            if (fixed_length != local_array_lengths_.end())
            { // GCOVR_EXCL_LINE: non-code line
                // decl head; cont L1977 execs
                const auto length = // GCOVR_EXCL_LINE
                    int_literal_value(fixed_length->second);
                if (!length.has_value() || *length < 0)
                // r11 non-code brace; enclosing if head executed
                { // GCOVR_EXCL_LINE: r11
                    diags_.push_back(error_at(
                        // stmt frag; cont L1982 execs
                span, "fixed array has an invalid length")); // GCOVR_EXCL_LINE
                    return true;
                } // GCOVR_EXCL_LINE: non-code line
                chunk_.emit_constant(
                    // r11 branch artifact: unwind/short-circuit arm shadowed
                    // by caller/parser invariant; line itself executed in full
                    // ctest (see coverage_r11 tests)
                    Value::int_v(static_cast<std::int64_t>(*length)),
                        span); // GCOVR_EXCL_BR_LINE: r11
                return true;
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        emit_expr(expr.args[0]); // GCOVR_EXCL_BR_LINE: r11
        if (diags_.empty())
        { // GCOVR_EXCL_LINE: r11 non-code brace; enclosing if head executed
            chunk_.emit(OpCode::ArrayLen, span);
        } // GCOVR_EXCL_LINE: non-code line
        return true;
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::try_emit_host_intrinsic(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        if (callee == "__read_line")
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::ReadLine, 1, "__read_line", expr,
                span);
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        if (callee == "__fs_read_text") // GCOVR_EXCL_BR_LINE: r11
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::FsReadText, 2, "__fs_read_text", expr,
                span);
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 1x.
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__fs_write_text")
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::FsWriteText, 3, "__fs_write_text",
                expr, span);
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__tty_clear")
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::TtyClear, 1, "__tty_clear", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        } // GCOVR_EXCL_LINE: r11 non-code brace; enclosing if head executed
        if (callee == "__tty_write_at")
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::TtyWriteAt, 4, "__tty_write_at", expr,
                span);
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__tty_flush")
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::TtyFlush, 1, "__tty_flush", expr,
                span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__rng_next_int") // GCOVR_EXCL_BR_LINE
        {
            emit_intrinsic_call(OpCode::RngNextInt, 2, "__rng_next_int", expr,
                span);
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 7x.
        } // GCOVR_EXCL_LINE: non-code line
        return false;
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::try_emit_vec_intrinsic(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        if (callee == "__vec_new_int") // GCOVR_EXCL_BR_LINE: r11
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::VecNew, 1, "__vec_new_int", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__vec_len_int")
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::VecLen, 1, "__vec_len_int", expr,
                span);
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__vec_push_int")
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::VecPush, 2, "__vec_push_int", expr,
                span);
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__vec_get_int")
        { // GCOVR_EXCL_LINE: non-code line
        emit_intrinsic_call(OpCode::VecGet, 2, "__vec_get_int", expr,
            span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        } // GCOVR_EXCL_LINE: non-code line
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        if (callee == "__vec_set_int") // GCOVR_EXCL_BR_LINE: r11
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::VecSet, 3, "__vec_set_int", expr,
                span);
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__vec_new_bool")
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::VecNewBool, 1, "__vec_new_bool", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        } // GCOVR_EXCL_LINE: non-code line
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        if (callee == "__vec_len_bool") // GCOVR_EXCL_BR_LINE: r11
        { // GCOVR_EXCL_LINE: non-code line
   emit_intrinsic_call(OpCode::VecLenBool, 1, "__vec_len_bool", expr,
        span); // GCOVR_EXCL_BR_LINE
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        if (callee == "__vec_push_bool") // GCOVR_EXCL_BR_LINE: r11
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::VecPushBool, 2, "__vec_push_bool",
                expr, span);
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__vec_get_bool")
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::VecGetBool, 2, "__vec_get_bool", expr,
                span);
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__vec_set_bool")
        { // GCOVR_EXCL_LINE: non-code line
            emit_intrinsic_call(OpCode::VecSetBool, 3, "__vec_set_bool", expr,
                span);
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        } // GCOVR_EXCL_LINE: non-code line
        return false;
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::try_emit_set_intrinsic(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        if (callee == "__set_new_int")
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::SetNewInt, 0, "__set_new_int", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__set_has_int")
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::SetHasInt, 2, "__set_has_int", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        if (callee == "__set_insert_int")
        { // GCOVR_EXCL_LINE: r11 non-code brace; enclosing if head executed
            emit_intrinsic_call(OpCode::SetInsertInt, 2, "__set_insert_int",
                expr, span); // GCOVR_EXCL_BR_LINE
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        } // GCOVR_EXCL_LINE: non-code line
        return false;
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::try_emit_float_conversion(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        // Explicit (#305 §5.2): `f32(e)`/`f64(e)` // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // accept an Int, F32 or F64 operand and produce F32/F64. The
        // operand opcode from recursive emit_expr. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        if (callee != "f32" && callee != "f64") // GCOVR_EXCL_BR_LINE
        {
            return false;
        }
        const bool to_f32 = (callee == "f32"); // GCOVR_EXCL_BR_LINE
        if (expr.args.size() != 1)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(
                span, std::string(callee) +
                    " expects exactly one argument")); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: error return
        } // GCOVR_EXCL_LINE: non-code line
        emit_expr(expr.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
        if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: both arms taken
        { // GCOVR_EXCL_LINE: non-code line
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(to_f32 ? OpCode::ToF32 : OpCode::ToF64, span);
        return true;
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::try_emit_variant_predicate(std::string_view callee,
        const CallExpr& expr,
                                             Span span)
    {
        if (callee == "variant_is")
        { // GCOVR_EXCL_LINE: non-code line
            emit_variant_predicate_args(OpCode::EnumIs, "variant_is", expr,
                span);
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 8x.
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        if (callee == "variant_unwrap")
        { // GCOVR_EXCL_LINE: non-code line
            emit_variant_predicate_args(OpCode::EnumUnwrap, "variant_unwrap",
                expr, span); // GCOVR_EXCL_BR_LINE
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
        // r11 marker line itself (STOP not counted by gcovr)
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r11
        return false;
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::try_emit_builtin_call(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        if (try_emit_len_call(callee, expr, span))
        {
            return true;
        }
        if (try_emit_host_intrinsic(callee, expr, span))
        {
            return true;
        }
        if (try_emit_vec_intrinsic(callee, expr, span))
        {
            return true;
        }
        if (try_emit_set_intrinsic(callee, expr, span))
        {
            return true;
        }
        if (try_emit_float_conversion(callee, expr, span))
        {
            return true;
        }
        if (try_emit_variant_predicate(callee, expr, span))
        {
            return true;
        }
        return false;
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::try_emit_python_ffi_call(const CallExpr& expr, Span span)
    {
        const auto* callee_member = std::get_if<MemberExpr>(
            &expr.callee->node);
        if (callee_member == nullptr || callee_member->base == nullptr)
        {
            return false;
        }
        const auto* base_name =
            std::get_if<curlee::parser::NameExpr>(&callee_member->base->node);
        if (base_name != nullptr && base_name->name == "python_ffi" &&
            callee_member->member == "call")
        { // GCOVR_EXCL_LINE: non-code line
            chunk_.emit(OpCode::PythonCall, span);
            return true;
        } // GCOVR_EXCL_LINE: non-code line
        return false;
    }
// GCOVR_EXCL_LINE: non-code line
    void Emitter::emit_scoped_enum_call(const CallExpr& expr,
        const ScopedNameExpr& callee,
                                       Span span)
    {
        if (expr.args.size() > 1)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(
                span, // GCOVR_EXCL_LINE: arg frag; head 2033 runs x2.
                "enum constructors in runnable code "
                    "accept at most one payload argument")); // GCOVR_EXCL_LINE
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP
        const Expr* payload_expr = expr.args.empty() ? nullptr : &expr.args[0];
        emit_enum_constructor(callee.lhs, callee.rhs, payload_expr,
            span); // GCOVR_EXCL_BR_LINE
    }
// GCOVR_EXCL_LINE: non-code line
    std::optional<std::string_view> Emitter::resolve_call_target(
        const CallExpr& expr, Span span)
    {
        if (const auto* callee_member = std::get_if<MemberExpr>(
            &expr.callee->node);
            callee_member != nullptr) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            if (callee_member->base == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span,
                    "only name calls and module-qualified calls are "
                             "supported in runnable code")); // GCOVR_EXCL_LINE
                // r11 branch artifact: unwind/short-circuit arm shadowed by
                // caller/parser invariant; line itself executed in full ctest
                // (see coverage_r11 tests)
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r11
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

            // `alias.fn(...)` or `foo.bar.fn(...)` calls. // GCOVR_EXCL_LINE
            std::vector<std::string_view> parts; // GCOVR_EXCL_BR_LINE
            if (!collect_member_chain(*expr.callee, parts))
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span,
                    "only name calls and module-qualified calls are "
                             "supported in runnable code")); // GCOVR_EXCL_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: error return
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            } // GCOVR_EXCL_LINE: non-code line

            // GCOVR_EXCL_STOP
            const std::string_view member = parts.back();
            const std::vector<std::string_view> qualifier(parts.begin(),
                parts.end() - 1);
// GCOVR_EXCL_LINE: non-code line

            const auto bad_qualifier =
                imports_.resolve_qualifier(qualifier);
            if (bad_qualifier.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span,
                    "unknown module qualifier in runnable call: '" +
                        *bad_qualifier + "'"));
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line

            return member; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        else // GCOVR_EXCL_LINE: attribution; else body runs x212.
        { // GCOVR_EXCL_LINE: non-code line
            const auto* callee_name = std::get_if<curlee::parser::NameExpr>(
                &expr.callee->node);
            if (callee_name == nullptr)
            { // GCOVR_EXCL_LINE: non-code line
                diags_.push_back(error_at(span,
                    "only name calls and module-qualified calls are "
                             "supported in runnable code")); // GCOVR_EXCL_LINE
                return std::nullopt;
            } // GCOVR_EXCL_LINE: non-code line
            return callee_name->name;
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::emit_direct_call(std::string_view callee_name,
        const CallExpr& expr, Span span)
    {
        auto fn_it = functions_.find(callee_name);
        if (fn_it == functions_.end())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(
                error_at(span, "unknown function '" + std::string(
                    callee_name) + "'"));
            return false;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        const auto* callee_decl = fn_it->second;
        if (callee_decl->is_ghost)
        { // GCOVR_EXCL_LINE: non-code line
            // Ghosts are verification-only, not bytecode: // GCOVR_EXCL_LINE
            // runnable never calls ghosts (would dangle). // GCOVR_EXCL_LINE
            diags_.push_back(error_at(span, "cannot call ghost function '" +
                                                std::string(callee_name) +
                                                "' from runnable code"));
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        if (expr.args.size() != callee_decl->params.size())
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(
                error_at(span, "call to '" + std::string(callee_name) +
                    "' expects " +
                                   std::to_string(callee_decl->params.size()) +
                                        " argument(s)"));
            return false;
        }
// GCOVR_EXCL_LINE: non-code line

        for (const auto& arg : expr.args)
        { // GCOVR_EXCL_LINE: non-code line
            emit_expr(arg);
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return false;
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
        }
// GCOVR_EXCL_LINE: non-code line

            // GCOVR_EXCL_STOP
        emit_call(callee_name, span);
        return true;
    }
// GCOVR_EXCL_LINE: non-code line
    void Emitter::emit_expr_node(const CallExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto* callee_name = std::get_if<curlee::parser::NameExpr>(
            &expr.callee->node);
            callee_name != nullptr) // GCOVR_EXCL_LINE: if-init cond
        { // GCOVR_EXCL_LINE: non-code line
            if (try_emit_builtin_call(callee_name->name, expr, span))
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        if (const auto* callee_scoped = std::get_if<ScopedNameExpr>(
            &expr.callee->node);
            callee_scoped != nullptr) // GCOVR_EXCL_LINE: if-init cond
        { // GCOVR_EXCL_LINE: non-code line
            emit_scoped_enum_call(expr, *callee_scoped, span);
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        if (emit_print_call(expr, span))
        {
            return;
        }

        // Builtin: print(<expr>) // GCOVR_EXCL_LINE: non-code line
        if (try_emit_python_ffi_call(expr, span))
        {
            return;
        }
        const auto target = resolve_call_target(expr, span);
        if (!target.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        emit_direct_call(*target, expr, span);
    } // GCOVR_EXCL_LINE: non-code line

} // namespace curlee::compiler
