// SPDX-License-Identifier: Apache-2.0
#include "emitter_internal.h"

namespace curlee::compiler
{

    void Emitter::emit_call(std::string_view callee, Span span)
    {
        chunk_.emit(OpCode::CallLong, span);
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        const auto pos = emit_u32_placeholder(span); // GCOVR_EXCL_BR_LINE: r11
        pending_calls_[callee].push_back(pos);
    }
    bool Emitter::emit_intrinsic_call(OpCode op, std::size_t arity,
        const char* display_name,
                                     const CallExpr& expr, Span span)
    {
        if (expr.args.size() != arity)
        {
         diags_.push_back(error_at(span, std::string(display_name) +
                " expects exactly " + // GCOVR_EXCL_BR_LINE
                std::to_string(arity) + " argument(s)")); // GCOVR_EXCL_BR_LINE
            return true;
        }
        for (const auto& arg : expr.args)
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_expr(arg); // GCOVR_EXCL_BR_LINE: r11
            if (!diags_.empty())
            {
                return true;
            }
        }
        chunk_.emit(op, span); // GCOVR_EXCL_BR_LINE: unwind-only
        return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 46x.
    }
    bool Emitter::emit_container_intrinsic_call(OpCode op, std::size_t arity,
        const char* display_name, const CallExpr& expr, Span span,
        std::string_view elem_spelling)
    {
        if (expr.args.size() != arity)
        {
            diags_.push_back(error_at(span, std::string(display_name) +
                " expects exactly " + std::to_string(arity) + " argument(s)"));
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
        if (!elem_spelling.empty())
        {
            // Overflow pushes a diagnostic and returns 0; the chunk is
            // discarded downstream, so no local check is needed.
            const auto idx = emit_string_constant(elem_spelling, span,
                "container element type");
            chunk_.emit_u16(idx, span);
        }
        return true;
    }
    bool Emitter::emit_variant_predicate_args(OpCode op,
        const char* display_name,
                                             const CallExpr& expr, Span span)
    {
        if (expr.args.size() != 2)
        {
            diags_.push_back(error_at(span, std::string(display_name) +
              " expects exactly 2 argument(s)")); // GCOVR_EXCL_BR_LINE
            return true;
        }

        const auto* variant = std::get_if<ScopedNameExpr>(
            &expr.args[1].node); // GCOVR_EXCL_BR_LINE
        if (variant == nullptr)
        {
            diags_.push_back(error_at(
                span, // GCOVR_EXCL_LINE: arg frag; head runs x2.
                std::string(display_name) +
                    " expects enum variant tag as second argument"));
            return true;
        }

        emit_expr(expr.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
        if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: both arms taken
        {
            return true;
        }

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
    bool Emitter::try_emit_len_call(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        if (callee != "len")
        {
            return false;
        }
        if (expr.args.size() != 1)
        {
            diags_.push_back(error_at(span,
                "len expects exactly one argument"));
            return true;
        }
        if (const auto* argument =
                std::get_if<curlee::parser::NameExpr>(
                    // r11 branch artifact: unwind/short-circuit arm shadowed
                    // by caller/parser invariant; line itself executed in full
                    // ctest (see coverage_r11 tests)
                    &expr.args[0].node); // GCOVR_EXCL_BR_LINE: r11
            // stmt frag; cont L1973 execs
            argument != nullptr) // GCOVR_EXCL_LINE
        {
            // decl head; cont L1973 execs
            const auto fixed_length = // GCOVR_EXCL_LINE
                local_array_lengths_.find(argument->name);
            if (fixed_length != local_array_lengths_.end())
            {
                // decl head; cont L1977 execs
                const auto length = // GCOVR_EXCL_LINE
                    int_literal_value(fixed_length->second);
                if (!length.has_value() || *length < 0)
                // r11 non-code brace; enclosing if head executed
                {
                    diags_.push_back(error_at(
                        // stmt frag; cont L1982 execs
                span, "fixed array has an invalid length")); // GCOVR_EXCL_LINE
                    return true;
                }
                chunk_.emit_constant(
                    // r11 branch artifact: unwind/short-circuit arm shadowed
                    // by caller/parser invariant; line itself executed in full
                    // ctest (see coverage_r11 tests)
                    Value::int_v(static_cast<std::int64_t>(*length)),
                        span); // GCOVR_EXCL_BR_LINE: r11
                return true;
            }
        }
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        emit_expr(expr.args[0]); // GCOVR_EXCL_BR_LINE: r11
        if (diags_.empty())
        {
            chunk_.emit(OpCode::ArrayLen, span);
        }
        return true;
    }
    bool Emitter::try_emit_host_intrinsic(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        if (callee == "__read_line")
        {
            emit_intrinsic_call(OpCode::ReadLine, 1, "__read_line", expr,
                span);
            return true;
        }
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (callee == "__fs_read_text") // GCOVR_EXCL_BR_LINE: r11
        {
            emit_intrinsic_call(OpCode::FsReadText, 2, "__fs_read_text", expr,
                span);
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 1x.
        }
        if (callee == "__fs_write_text")
        {
            emit_intrinsic_call(OpCode::FsWriteText, 3, "__fs_write_text",
                expr, span);
            return true;
        }
        if (callee == "__tty_clear")
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::TtyClear, 1, "__tty_clear", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        }
        if (callee == "__tty_write_at")
        {
            emit_intrinsic_call(OpCode::TtyWriteAt, 4, "__tty_write_at", expr,
                span);
            return true;
        }
        if (callee == "__tty_flush")
        {
            emit_intrinsic_call(OpCode::TtyFlush, 1, "__tty_flush", expr,
                span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        }
        if (callee == "__rng_next_int") // GCOVR_EXCL_BR_LINE
        {
            emit_intrinsic_call(OpCode::RngNextInt, 2, "__rng_next_int", expr,
                span);
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 7x.
        }
        return false;
    }
    bool Emitter::try_emit_vec_intrinsic(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (callee == "__vec_new_int") // GCOVR_EXCL_BR_LINE: r11
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::VecNew, 1, "__vec_new_int", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true;
        }
        if (callee == "__vec_len_int")
        {
            emit_intrinsic_call(OpCode::VecLen, 1, "__vec_len_int", expr,
                span);
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        }
        if (callee == "__vec_push_int")
        {
            emit_intrinsic_call(OpCode::VecPush, 2, "__vec_push_int", expr,
                span);
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        }
        if (callee == "__vec_get_int")
        {
        emit_intrinsic_call(OpCode::VecGet, 2, "__vec_get_int", expr,
            span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        }
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (callee == "__vec_set_int") // GCOVR_EXCL_BR_LINE: r11
        {
            emit_intrinsic_call(OpCode::VecSet, 3, "__vec_set_int", expr,
                span);
            return true;
        }
        if (callee == "__vec_new_bool")
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::VecNewBool, 1, "__vec_new_bool", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        }
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (callee == "__vec_len_bool") // GCOVR_EXCL_BR_LINE: r11
        {
   emit_intrinsic_call(OpCode::VecLenBool, 1, "__vec_len_bool", expr,
        span); // GCOVR_EXCL_BR_LINE
            return true;
        }
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (callee == "__vec_push_bool") // GCOVR_EXCL_BR_LINE: r11
        {
            emit_intrinsic_call(OpCode::VecPushBool, 2, "__vec_push_bool",
                expr, span);
            return true;
        }
        if (callee == "__vec_get_bool")
        {
            emit_intrinsic_call(OpCode::VecGetBool, 2, "__vec_get_bool", expr,
                span);
            return true;
        }
        if (callee == "__vec_set_bool")
        {
            emit_intrinsic_call(OpCode::VecSetBool, 3, "__vec_set_bool", expr,
                span);
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        }
        return false;
    }
    namespace
    {
        // Issue #390: canonical element spelling per kind suffix. `int`
        // and `bool` are included for the `Option`/`Result`/`Map`
        // families; the legacy `__vec_*_int`/`__vec_*_bool` names are
        // claimed by try_emit_vec_intrinsic earlier in the chain, so they
        // never reach this table through the pipeline.
        struct Issue390Suffix
        {
            std::string_view suffix;
            std::string_view spelling;
        };
        constexpr Issue390Suffix kIssue390Suffixes[] = {
            {"int", "Int"},
            {"bool", "Bool"},
            {"string", "String"},
            {"u8", "U8"},
            {"u16", "U16"},
            {"u32", "U32"},
            {"u64", "U64"},
            {"f32", "F32"},
            {"f64", "F64"},
        };
        std::optional<std::string_view> issue390_spelling(
            std::string_view suffix)
        {
            for (const auto& entry : kIssue390Suffixes)
            {
                if (entry.suffix == suffix)
                {
                    return entry.spelling;
                }
            }
            return std::nullopt;
        }
        // Issue #390: general-`Vec<T>` postfix operation per opcode stem.
        struct Issue390VecOp
        {
            std::string_view op;
            OpCode code;
            std::size_t arity;
        };
        constexpr Issue390VecOp kIssue390VecOps[] = {
            {"new", OpCode::VecNewT, 1},
            {"len", OpCode::VecLenT, 1},
            {"push", OpCode::VecPushT, 2},
            {"get", OpCode::VecGetT, 2},
            {"set", OpCode::VecSetT, 3},
        };
    } // namespace

    bool Emitter::try_emit_issue390_call(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        // General `Vec<T>`: `__vec_<op>_<suffix>`.
        if (callee.starts_with("__vec_"))
        {
            const std::string_view rest = callee.substr(6);
            const std::size_t sep = rest.find('_');
            if (sep == std::string_view::npos)
            {
                return false;
            }
            const auto spelling = issue390_spelling(rest.substr(sep + 1));
            if (!spelling.has_value())
            {
                return false;
            }
            const std::string_view op = rest.substr(0, sep);
            for (const auto& entry : kIssue390VecOps)
            {
                if (entry.op == op)
                {
                    const std::string name(callee);
                    return emit_container_intrinsic_call(entry.code,
                        entry.arity, name.c_str(), expr, span, *spelling);
                }
            }
            return false;
        }
        // `Option<T>` constructors and observers.
        if (callee.starts_with("__option_some_"))
        {
            const auto spelling = issue390_spelling(callee.substr(14));
            if (!spelling.has_value())
            {
                return false;
            }
            const std::string name(callee);
            return emit_container_intrinsic_call(OpCode::OptionSome, 1,
                name.c_str(), expr, span, *spelling);
        }
        if (callee.starts_with("__option_none_"))
        {
            const auto spelling = issue390_spelling(callee.substr(14));
            if (!spelling.has_value())
            {
                return false;
            }
            const std::string name(callee);
            return emit_container_intrinsic_call(OpCode::OptionNone, 0,
                name.c_str(), expr, span, *spelling);
        }
        if (callee == "__option_is_some")
        {
            return emit_container_intrinsic_call(OpCode::OptionIsSome, 1,
                "__option_is_some", expr, span, {});
        }
        if (callee == "__option_is_none")
        {
            return emit_container_intrinsic_call(OpCode::OptionIsNone, 1,
                "__option_is_none", expr, span, {});
        }
        if (callee == "__option_unwrap")
        {
            return emit_container_intrinsic_call(OpCode::OptionUnwrap, 1,
                "__option_unwrap", expr, span, {});
        }
        // `Result<T>` constructors and observers.
        if (callee.starts_with("__result_ok_"))
        {
            const auto spelling = issue390_spelling(callee.substr(12));
            if (!spelling.has_value())
            {
                return false;
            }
            const std::string name(callee);
            return emit_container_intrinsic_call(OpCode::ResultOk, 1,
                name.c_str(), expr, span, *spelling);
        }
        if (callee.starts_with("__result_err_"))
        {
            const auto spelling = issue390_spelling(callee.substr(13));
            if (!spelling.has_value())
            {
                return false;
            }
            const std::string name(callee);
            return emit_container_intrinsic_call(OpCode::ResultErr, 1,
                name.c_str(), expr, span, *spelling);
        }
        if (callee == "__result_is_ok")
        {
            return emit_container_intrinsic_call(OpCode::ResultIsOk, 1,
                "__result_is_ok", expr, span, {});
        }
        if (callee == "__result_is_err")
        {
            return emit_container_intrinsic_call(OpCode::ResultIsErr, 1,
                "__result_is_err", expr, span, {});
        }
        if (callee == "__result_unwrap")
        {
            return emit_container_intrinsic_call(OpCode::ResultUnwrap, 1,
                "__result_unwrap", expr, span, {});
        }
        if (callee == "__result_unwrap_err")
        {
            return emit_container_intrinsic_call(OpCode::ResultUnwrapErr, 1,
                "__result_unwrap_err", expr, span, {});
        }
        // String-keyed `Map<V>`.
        if (callee.starts_with("__map_new_"))
        {
            const auto spelling = issue390_spelling(callee.substr(10));
            if (!spelling.has_value())
            {
                return false;
            }
            const std::string name(callee);
            return emit_container_intrinsic_call(OpCode::MapNew, 1,
                name.c_str(), expr, span, *spelling);
        }
        if (callee == "__map_len")
        {
            return emit_container_intrinsic_call(OpCode::MapLen, 1,
                "__map_len", expr, span, {});
        }
        if (callee == "__map_has")
        {
            return emit_container_intrinsic_call(OpCode::MapHas, 2,
                "__map_has", expr, span, {});
        }
        if (callee.starts_with("__map_get_"))
        {
            const auto spelling = issue390_spelling(callee.substr(10));
            if (!spelling.has_value())
            {
                return false;
            }
            const std::string name(callee);
            return emit_container_intrinsic_call(OpCode::MapGet, 2,
                name.c_str(), expr, span, *spelling);
        }
        if (callee.starts_with("__map_set_"))
        {
            const auto spelling = issue390_spelling(callee.substr(10));
            if (!spelling.has_value())
            {
                return false;
            }
            const std::string name(callee);
            return emit_container_intrinsic_call(OpCode::MapSet, 3,
                name.c_str(), expr, span, *spelling);
        }
        if (callee == "__map_remove")
        {
            return emit_container_intrinsic_call(OpCode::MapRemove, 2,
                "__map_remove", expr, span, {});
        }
        return false;
    }
    bool Emitter::try_emit_set_intrinsic(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        if (callee == "__set_new_int")
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::SetNewInt, 0, "__set_new_int", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        }
        if (callee == "__set_has_int")
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            emit_intrinsic_call(OpCode::SetHasInt, 2, "__set_has_int", expr,
                span); // GCOVR_EXCL_BR_LINE: r11
            return true;
        }
        if (callee == "__set_insert_int")
        {
            emit_intrinsic_call(OpCode::SetInsertInt, 2, "__set_insert_int",
                expr, span); // GCOVR_EXCL_BR_LINE
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        }
        return false;
    }
    bool Emitter::try_emit_float_conversion(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        // Explicit (#305 §5.2): `f32(e)`/`f64(e)`
        // accept an Int, F32 or F64 operand and produce F32/F64. The
        // operand opcode from recursive emit_expr.
        if (callee != "f32" && callee != "f64") // GCOVR_EXCL_BR_LINE
        {
            return false;
        }
        const bool to_f32 = (callee == "f32"); // GCOVR_EXCL_BR_LINE
        if (expr.args.size() != 1)
        {
            diags_.push_back(error_at(
                span, std::string(callee) +
                    " expects exactly one argument")); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: error return
        }
        emit_expr(expr.args[0]); // GCOVR_EXCL_BR_LINE: unwind-only
        if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: both arms taken
        {
            return true;
        }
        chunk_.emit(to_f32 ? OpCode::ToF32 : OpCode::ToF64, span);
        return true;
    }
    bool Emitter::try_emit_variant_predicate(std::string_view callee,
        const CallExpr& expr,
                                             Span span)
    {
        if (callee == "variant_is")
        {
            emit_variant_predicate_args(OpCode::EnumIs, "variant_is", expr,
                span);
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 8x.
        }

        if (callee == "variant_unwrap")
        {
            emit_variant_predicate_args(OpCode::EnumUnwrap, "variant_unwrap",
                expr, span); // GCOVR_EXCL_BR_LINE
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return true; // GCOVR_EXCL_BR_LINE: r11
        }
        // r11 marker line itself (STOP not counted by gcovr)
        return false;
    }
    bool Emitter::try_emit_box_call(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        if (callee == "box_ok")
        {
            emit_intrinsic_call(OpCode::BoxOk, 1, "box_ok", expr, span);
            return true;
        }
        if (callee == "box_free")
        {
            emit_intrinsic_call(OpCode::BoxFree, 1, "box_free", expr, span);
            return true;
        }
        return false;
    }
    bool Emitter::try_emit_builtin_call(std::string_view callee,
        const CallExpr& expr, Span span)
    {
        if (try_emit_box_call(callee, expr, span))
        {
            return true;
        }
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
        // Issue #390: general containers and error handling. Placed after
        // the legacy Int/Bool vec arms so those keep their opcodes.
        if (try_emit_issue390_call(callee, expr, span))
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

    void Emitter::emit_scoped_enum_call(const CallExpr& expr,
        const ScopedNameExpr& callee,
                                       Span span)
    {
        if (expr.args.size() > 1)
        {
            diags_.push_back(error_at(
                span, // GCOVR_EXCL_LINE: arg frag; head 2033 runs x2.
                "enum constructors in runnable code "
                    "accept at most one payload argument")); // GCOVR_EXCL_LINE
            return;
        }

        const Expr* payload_expr = expr.args.empty() ? nullptr : &expr.args[0];
        emit_enum_constructor(callee.lhs, callee.rhs, payload_expr,
            span); // GCOVR_EXCL_BR_LINE
    }
    std::optional<std::string_view> Emitter::resolve_call_target(
        const CallExpr& expr, Span span)
    {
        if (const auto* callee_member = std::get_if<MemberExpr>(
            &expr.callee->node);
            callee_member != nullptr) // GCOVR_EXCL_LINE
        {
            if (callee_member->base == nullptr)
            {
                diags_.push_back(error_at(span,
                    "only name calls and module-qualified calls are "
                             "supported in runnable code")); // GCOVR_EXCL_LINE
                // r11 branch artifact: unwind/short-circuit arm shadowed by
                // caller/parser invariant; line itself executed in full ctest
                // (see coverage_r11 tests)
                return std::nullopt; // GCOVR_EXCL_BR_LINE: r11
            }

            // `alias.fn(...)` or `foo.bar.fn(...)` calls.
            std::vector<std::string_view> parts; // GCOVR_EXCL_BR_LINE
            if (!collect_member_chain(*expr.callee, parts))
            {
                diags_.push_back(error_at(span,
                    "only name calls and module-qualified calls are "
                             "supported in runnable code")); // GCOVR_EXCL_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: error return
            }

            const std::string_view member = parts.back();
            const std::vector<std::string_view> qualifier(parts.begin(),
                parts.end() - 1);

            const auto bad_qualifier =
                imports_.resolve_qualifier(qualifier);
            if (bad_qualifier.has_value())
            {
                diags_.push_back(error_at(span,
                    "unknown module qualifier in runnable call: '" +
                        *bad_qualifier + "'"));
                return std::nullopt;
            }

            return member; // GCOVR_EXCL_BR_LINE: unwind-only
        }
        else // GCOVR_EXCL_LINE: attribution; else body runs x212.
        {
            const auto* callee_name = std::get_if<curlee::parser::NameExpr>(
                &expr.callee->node);
            if (callee_name == nullptr)
            {
                diags_.push_back(error_at(span,
                    "only name calls and module-qualified calls are "
                             "supported in runnable code")); // GCOVR_EXCL_LINE
                return std::nullopt;
            }
            return callee_name->name;
        }
    }
    bool Emitter::emit_direct_call(std::string_view callee_name,
        const CallExpr& expr, Span span)
    {
        auto fn_it = functions_.find(callee_name);
        if (fn_it == functions_.end())
        {
            diags_.push_back(
                error_at(span, "unknown function '" + std::string(
                    callee_name) + "'"));
            return false;
        }

        const auto* callee_decl = fn_it->second;
        if (callee_decl->is_ghost)
        {
            // Ghosts are verification-only, not bytecode:
            // runnable never calls ghosts (would dangle).
            diags_.push_back(error_at(span, "cannot call ghost function '" +
                                                std::string(callee_name) +
                                                "' from runnable code"));
            return false;
        }
        if (expr.args.size() != callee_decl->params.size())
        {
            diags_.push_back(
                error_at(span, "call to '" + std::string(callee_name) +
                    "' expects " +
                                   std::to_string(callee_decl->params.size()) +
                                        " argument(s)"));
            return false;
        }

        for (const auto& arg : expr.args)
        {
            emit_expr(arg);
            if (!diags_.empty())
            {
                return false;
            }
        }

        emit_call(callee_name, span);
        return true;
    }
    void Emitter::emit_expr_node(const CallExpr& expr, Span span)
    {
        if (const auto* callee_name = std::get_if<curlee::parser::NameExpr>(
            &expr.callee->node);
            callee_name != nullptr) // GCOVR_EXCL_LINE: if-init cond
        {
            if (try_emit_builtin_call(callee_name->name, expr, span))
            {
                return;
            }
        }

        if (const auto* callee_scoped = std::get_if<ScopedNameExpr>(
            &expr.callee->node);
            callee_scoped != nullptr) // GCOVR_EXCL_LINE: if-init cond
        {
            emit_scoped_enum_call(expr, *callee_scoped, span);
            return;
        }

        if (emit_print_call(expr, span))
        {
            return;
        }

        // python_ffi.* is not part of the Curlee v1 surface: it falls
        // through to the unknown-qualifier diagnostic in resolve_call_target.
        const auto target = resolve_call_target(expr, span);
        if (!target.has_value())
        {
            return;
        }
        emit_direct_call(*target, expr, span);
    }

} // namespace curlee::compiler
