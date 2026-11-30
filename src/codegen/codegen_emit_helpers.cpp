// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

    void CEmitter::push_error(Span span, std::string message)
    {
        diags_.push_back(
            error_at_function(current_function_name_, span,
                              std::move(message)));
    }

    void CEmitter::reject_float_for_no_sse(Span span)
    {
        if (!float_rejected() || float_reject_reported_)
        {
            return;
        }
        float_reject_reported_ = true;
        push_error(span,
                   "F32/F64 are not supported on the i386 freestanding "
                   "target: the boot path disables SSE and x87 computes "
                   "float/double at 80-bit excess precision, so the "
                   "single-rounding model does not hold, and int64_t "
                   "<-> double conversions would need libgcc soft-float "
                   "helpers this runtime does not ship; supported "
                   "freestanding float targets: x86_64");
    }

    void CEmitter::emit_bounds_guard_helper()
    {
        writer_.line("static inline int64_t curlee_bounds_guard(");
        writer_.line("    int64_t idx, int64_t len, const char* msg)");
        writer_.open_brace();
        writer_.line("if (!(idx >= 0 && idx < len))");
        writer_.open_brace();
        writer_.line("curlee_panic(msg);");
        writer_.close_brace();
        writer_.line("return idx;");
        writer_.close_brace();
        writer_.newline();
    }

    void CEmitter::emit_nonneg_guard_helper()
    {
        writer_.line("static inline int64_t curlee_nonneg_guard(");
        writer_.line("    int64_t v, const char* msg)");
        writer_.open_brace();
        writer_.line("if (!(v >= 0))");
        writer_.open_brace();
        writer_.line("curlee_panic(msg);");
        writer_.close_brace();
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
    }

    void CEmitter::emit_divmod_guard_helper()
    {
        writer_.line("static inline int64_t curlee_divmod_guard(int64_t lhs,");
        writer_.line("    int64_t rhs, const char* msg, int is_mod)");
        writer_.open_brace();
        writer_.line("if (rhs == 0 || (lhs == INT64_MIN && rhs == -1))");
        writer_.open_brace();
        writer_.line("curlee_panic(msg);");
        writer_.close_brace();
        writer_.line("return is_mod ? lhs % rhs : lhs / rhs;");
        writer_.close_brace();
        writer_.newline();
    }

    void CEmitter::emit_divmod_guard32_helper()
    {
        writer_.line(
            "static inline int32_t curlee_divmod_guard32(int32_t lhs,");
        writer_.line("    int32_t rhs, const char* msg, int is_mod)");
        writer_.open_brace();
        writer_.line("if (rhs == 0 || (lhs == INT32_MIN && rhs == -1))");
        writer_.open_brace();
        writer_.line("curlee_panic(msg);");
        writer_.close_brace();
        writer_.line("return is_mod ? lhs % rhs : lhs / rhs;");
        writer_.close_brace();
        writer_.newline();
    }

    void CEmitter::emit_port_io_helpers()
    {
        writer_.line("/* x86 port I/O builtins (constant or let-bound-base + "
                     "constant-offset ports). */");
        writer_.line("static inline uint8_t curlee_port_inb(uint16_t port)");
        writer_.open_brace();
        writer_.line("uint8_t v;");
        writer_.line("__asm__ volatile(\"inb %1, %0\" : \"=a\"(v) : "
                     "\"Nd\"(port));");
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline uint16_t curlee_port_inw(uint16_t port)");
        writer_.open_brace();
        writer_.line("uint16_t v;");
        writer_.line("__asm__ volatile(\"inw %1, %0\" : \"=a\"(v) : "
                     "\"Nd\"(port));");
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline uint32_t curlee_port_inl(uint16_t port)");
        writer_.open_brace();
        writer_.line("uint32_t v;");
        writer_.line("__asm__ volatile(\"inl %1, %0\" : \"=a\"(v) : "
                     "\"Nd\"(port));");
        writer_.line("return v;");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_port_outb(uint16_t port, "
                     "uint8_t value)");
        writer_.open_brace();
        writer_.line("__asm__ volatile(\"outb %0, %1\" ::\"a\"(value), "
                     "\"Nd\"(port));");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_port_outw(uint16_t port, "
                     "uint16_t value)");
        writer_.open_brace();
        writer_.line("__asm__ volatile(\"outw %0, %1\" ::\"a\"(value), "
                     "\"Nd\"(port));");
        writer_.close_brace();
        writer_.newline();
        writer_.line("static inline void curlee_port_outl(uint16_t port, "
                     "uint32_t value)");
        writer_.open_brace();
        writer_.line("__asm__ volatile(\"outl %0, %1\" ::\"a\"(value), "
                     "\"Nd\"(port));");
        writer_.close_brace();
        writer_.newline();
    }

    std::string CEmitter::bounds_guard_message(std::string_view array_name,
                                     Span span) const
    {
        return "array index out of bounds: '" + std::string(array_name) +
               "' in " + current_function_name_ + " (byte " +
               std::to_string(span.start) +
               "; not proven for every loop iteration)";
    }

    std::string CEmitter::guard_index(Span span, const std::string& base,
                            const std::string& index,
                            std::string_view array_name)
    {
        if (!is_unproven_access(span))
        {
            return index;
        }
        const std::string msg =
            escape_c_string(bounds_guard_message(array_name, span));
        const auto ref_len = ref_array_param_lens_.find(array_name);
        const std::string sizeof_expr =
            "(sizeof(" + base + ") / sizeof((" + base + ")[0]))";
        const std::string len_expr = ref_len != ref_array_param_lens_.end()
                                         ? ref_len->second
                                         : sizeof_expr; // GCOVR_EXCL_BR_LINE: sizeof fallback for locals/statics; recorded len for ref params
        return "curlee_bounds_guard(" + index + ", (int64_t)" + len_expr +
              ", \"" + msg + "\")";
    }

    std::string CEmitter::narrowing_guard_message(std::string_view array_name,
                                                  Span span,
                                        curlee::types::TypeKind kind) const
    {
        const std::string kind_name(curlee::types::to_string(kind));
        return "narrowing store out of range: '" + std::string(array_name) +
               "' does not fit " + kind_name + " in " +
               current_function_name_ + " (byte " +
               std::to_string(span.start) +
               "; not proven for every loop iteration)";
    }

    std::string CEmitter::guard_narrowing_value(Span span,
                                                const std::string& value,
                                      std::string_view array_name)
    {
        const auto kind = unproven_narrowing_kind(span);
        if (!kind.has_value())
        {
            return value;
        }
        const std::string msg =
            escape_c_string(narrowing_guard_message(array_name, span, *kind));
        if (*kind == curlee::types::TypeKind::U64)
        {
            return "curlee_nonneg_guard(" + value + ", \"" + msg + "\")";
        }
        const std::string bound = narrowing_bound_literal(*kind);
        return "curlee_bounds_guard(" + value + ", " + bound + ", \"" + msg +
               "\")";
    }

    std::string CEmitter::guard_divmod(Span span, const std::string& lhs,
                             const std::string& rhs, bool is_mod,
                             std::size_t expr_id)
    {
        if (codegen_detail::is_float_divmod(type_info_, expr_id))
        {
            // GCOVR_EXCL_BR_START: `/` and `%` outcomes are both covered;
            // the residual arcs are cold edges of the concatenation.
            return is_mod ? "(" + lhs + " % " + rhs + ")"
                          : "(" + lhs + " / " + rhs + ")";
            // GCOVR_EXCL_BR_STOP
        }
        // Int32 narrowing (issue #358): a `/`/`%` whose operands the
        // verifier proved stay in `int32_t` range lowers through the 32-bit
        // guard variant on the i386 target, so a fully narrowed loop
        // performs no 64-bit division at all. The operands already compute
        // in 32-bit C (every Int leaf narrowed or is a C-`int` literal),
        // which the verifier's use-site probe proved sound.
        if (i386_target_ && is_narrowed_divmod(span))
        {
            uses_divmod_guard32_ = true;
            const std::string msg = escape_c_string(
                divmod_guard_message(current_function_name_, span, is_mod));
            return divmod_guard_text(lhs, rhs, msg, is_mod,
                                     "curlee_divmod_guard32");
        }
        uses_divmod_guard_ = true;
        const std::string msg = escape_c_string(
            divmod_guard_message(current_function_name_, span, is_mod));
        return divmod_guard_text(lhs, rhs, msg, is_mod);
    }

} // namespace curlee::codegen
