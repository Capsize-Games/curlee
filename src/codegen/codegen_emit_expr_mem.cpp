// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

    std::string CEmitter::emit_phys_arg(const Expr& arg, Span span)
    {
        if (const auto* phys = std::get_if<PhysExpr>(&arg.node);
            phys != nullptr)
        {
            // A literal phys<U>(addr) value: cast the embedded address.
            return "(void*)(uintptr_t)(" + strip_underscores(phys->lexeme) +
                     ")";
        }
        if (const auto* name = std::get_if<NameExpr>(&arg.node);
            name != nullptr)
        {
            const auto it = phys_vars_.find(name->name);
            if (it == phys_vars_.end())
            {
                push_error(span,
                           "unknown Phys value '" + std::string(name->name) +
                                 "' in freestanding target");
                return "0";
            }
            if (!it->second.addr_text.empty())
            {
                // A phys<U>(addr) binding: pass the embedded address cast.
                return "(void*)(uintptr_t)(" + it->second.addr_text + ")";
            }
            // A Phys parameter (or a binding from one): the parameter is
            // already a `uintN_t*`; pass it as-is so the callee can
            // dereference it.
            return std::string(name->name);
        }
        push_error(span, "unsupported Phys argument in freestanding target");
        return "0";
    }

    std::string CEmitter::emit_expr_node(const PhysExpr& expr, Span span)
    {
        (void)span;
        return "(void*)(uintptr_t)(" + strip_underscores(expr.lexeme) + ")";
    }

    bool CEmitter::resolve_phys_base(const Expr& base, std::string_view verb,
                                     Span span,
                                     std::string_view& element_kind,
                                     std::string& deref_text)
    {
        if (const auto* phys = std::get_if<PhysExpr>(&base.node);
            phys != nullptr)
        {
            element_kind = phys->element_kind;
            // Tail of `(*(volatile uintN_t*)(uintptr_t)(ADDR))`.
            deref_text = "(uintptr_t)(" + strip_underscores(phys->lexeme);
            return true;
        }
        if (const auto* name = std::get_if<NameExpr>(&base.node);
            name != nullptr)
        {
            const auto it = phys_vars_.find(name->name);
            if (it == phys_vars_.end())
            {
                push_error(span,
                           std::string(verb) + "() on unknown Phys value '" +
                                 std::string(name->name) +
                                             "' in freestanding target");
                return false;
            }
            element_kind = it->second.element_kind;
            if (!it->second.addr_text.empty())
            {
                deref_text = "(uintptr_t)(" + it->second.addr_text;
            }
            else
            {
                // Phys parameter: dereference the pointer parameter.
                deref_text = "*(" + std::string(name->name) + ")";
            }
            return true;
        }
        push_error(span,
                   std::string(verb) + "() on a non-literal Phys value is "
                   "not supported in " + std::string(target_label()));
        return false;
    }

    bool CEmitter::is_param_deref_text(const std::string& deref_text)
    {
        return deref_text.rfind("*(", 0) == 0;
    }

    std::string CEmitter::emit_expr_node(const PhysReadExpr& expr, Span span)
    {
        if (expr.base == nullptr)
        {
            push_error(span, "missing Phys base in read()");
            return "0";
        }

        std::string_view element_kind;
        std::string deref_text;
        if (!resolve_phys_base(*expr.base, "read", span, element_kind,
            deref_text))
        {
            return "0";
        }

        const std::string c_type =
            std::string(c_type_for_phys_element(element_kind));
        if (is_param_deref_text(deref_text))
        {
            // Phys parameter: `*param` is already the typed lvalue.
            return "(" + deref_text + ")";
        }
        return "(*(volatile " + c_type + "*)" + deref_text + "))";
    }

    std::string CEmitter::emit_expr_node(const PhysWriteExpr& expr, Span span)
    {
        // executes 9x; null arms forged-only.
        if (expr.base == nullptr ||
            expr.value == nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            push_error(span, "missing Phys base or value in write()");
            return "0";
        }

        std::string_view element_kind;
        std::string deref_text;
        if (!resolve_phys_base(*expr.base, "write", span, element_kind,
            deref_text))
        {
            return "0";
        }

        const std::string value = emit_expr_as_text(*expr.value);
        if (!diags_.empty())
        {
            return "0";
        }

        const std::string c_type =
            std::string(c_type_for_phys_element(element_kind));
        if (is_param_deref_text(deref_text))
        {
            return "(" + deref_text + ") = (" + value + ")";
        }
        return "(*(volatile " + c_type + "*)" + deref_text + ")) = (" +
                 value + ")";
    }

    std::string CEmitter::emit_expr_node(const IndexExpr& expr, Span span)
    {
        // executes 166x; null arms forged-only.
        if (expr.base == nullptr ||
            expr.index == nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            push_error(span, "invalid array index expression");
            return "0";
        }
        const std::string_view box_name = index_base_name(*expr.base);
        if (const auto it = box_vars_.find(box_name); it != box_vars_.end())
        {
            const std::string index = emit_expr_as_text(*expr.index);
            if (!diags_.empty())
            {
                return "0";
            }
            return "curlee_box_get_" + box_suffix_for_elem(it->second) +
                   "(" + std::string(box_name) + ", " + index + ")";
        }
        const std::string base = emit_expr_as_text(*expr.base);
        const std::string index = emit_expr_as_text(*expr.index);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string_view name = index_base_name(*expr.base);
        const std::string guarded = guard_index(span, base, index, name);
        return "(" + base + ")[" + guarded + "]";
    }

    std::string CEmitter::emit_expr_node(const ArrayLiteralExpr&, Span span)
    {
        push_error(span,
            "array literals are only supported as 'let' initializers in the "
                         "freestanding target");
        return "{0}";
    }

    std::string CEmitter::emit_expr_node(const PortIOExpr& expr, Span span)
    {
        if (hosted_)
        {
            push_error(span, "builtin " + std::string(expr.op) +
                                 " is not supported in hosted target");
            return "0";
        }
        // A constant literal port (single IntExpr token) emits the stripped
        // lexeme, byte-identical to the pre-#276 output; a runtime port emits
        // the general expression text.
        const std::string port = emit_expr_as_text(*expr.port);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string helper = "curlee_" + std::string(expr.op);

        if (expr.op.rfind("port_in", 0) == 0)
        {
            return helper + "((uint16_t)(" + port + "))";
        }

        if (expr.value == nullptr)
        {
            push_error(span, "missing port I/O write value");
            return "0";
        }
        const std::string value = emit_expr_as_text(*expr.value);
        if (!diags_.empty())
        {
            return "0";
        }
        return helper + "((uint16_t)(" + port + "), (" + value + "))";
    }

    std::string CEmitter::emit_expr_node(const RuntimePhysReadExpr& expr,
                                         Span span)
    {
        if (hosted_)
        {
            push_error(span, "builtin " + std::string(expr.op) +
                                 " is not supported in hosted target");
            return "0";
        }
        if (expr.addr == nullptr)
        {
            push_error(span, "missing runtime phys read address");
            return "0";
        }
        std::string_view element_kind;
        if (expr.op == "phys_read_u8")
        {
            element_kind = "U8";
        }
        else if (expr.op == "phys_read_u16")
        {
            element_kind = "U16";
        }
        else if (expr.op == "phys_read_u32")
        {
            element_kind = "U32";
        }
        else if (expr.op == "phys_read_u64")
        {
            element_kind = "U64";
        }
        else
        {
            push_error(span,
                       "unknown runtime phys read builtin '" +
                           std::string(expr.op) + "'");
            return "0";
        }

        const std::string addr = emit_expr_as_text(*expr.addr);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string c_type =
            std::string(c_type_for_phys_element(element_kind));
        return "(*(volatile " + c_type + "*)(uintptr_t)(" + addr + "))";
    }

    std::string CEmitter::emit_expr_node(const RuntimePhysWriteExpr& expr,
                                         Span span)
    {
        if (hosted_)
        {
            push_error(span, "builtin " + std::string(expr.op) +
                                 " is not supported in hosted target");
            return "0";
        }
        // executes 11x; null arms forged-only.
        if (expr.addr == nullptr ||
            expr.value == nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            push_error(span, "missing runtime phys write address or value");
            return "0";
        }
        std::string_view element_kind;
        if (expr.op == "phys_write_u8")
        {
            element_kind = "U8";
        }
        else if (expr.op == "phys_write_u16")
        {
            element_kind = "U16";
        }
        else if (expr.op == "phys_write_u32")
        {
            element_kind = "U32";
        }
        else if (expr.op == "phys_write_u64")
        {
            element_kind = "U64";
        }
        else
        {
            push_error(span,
                       "unknown runtime phys write builtin '" +
                           std::string(expr.op) + "'");
            return "0";
        }

        const std::string addr = emit_expr_as_text(*expr.addr);
        const std::string value = emit_expr_as_text(*expr.value);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string c_type =
            std::string(c_type_for_phys_element(element_kind));
        return "(*(volatile " + c_type + "*)(uintptr_t)(" + addr + ")) = (" +
                 value + ")";
    }

    std::string CEmitter::emit_expr_node(const AddrOfExpr& expr, Span span)
    {
        if (expr.target == nullptr)
        {
            push_error(span, "missing addr_of target");
            return "0";
        }
        const std::string target = emit_expr_as_text(*expr.target);
        if (!diags_.empty())
        {
            return "0";
        }
        return "(int64_t)(uintptr_t)(" + target + ")";
    }

    std::string CEmitter::emit_expr_node(const PtrOfExpr& expr, Span span)
    {
        // `ptr_of(arr)` is the storage address as `int64_t` (issue #340),
        // exactly like `addr_of(arr)`: provenance is verification-only.
        // No `!diags_.empty()` early-out: every emitter that can reach
        // this node stops after an error, and the single child is a bare
        // array name whose emission cannot fail, so there is no failed
        // state to guard against (unlike nodes with fallible children).
        if (expr.target == nullptr)
        {
            push_error(span, "missing pointer target");
            return "0";
        }
        const std::string target = emit_expr_as_text(*expr.target);
        return "(int64_t)(uintptr_t)(" + target + ")";
    }

    std::string CEmitter::emit_expr_node(const PtrReadExpr& expr, Span span)
    {
        // Checked read (issue #340): a volatile element-sized load through
        // the pointer. The bounds were proved, so no guard is emitted —
        // like the runtime phys reads. The element C type comes from the
        // checked `Ptr<T>` type; without type information the emitter
        // cannot size the load and fails closed.
        if (expr.base == nullptr)
        {
            push_error(span, "missing pointer read base");
            return "0";
        }
        const std::string base = emit_expr_as_text(*expr.base);
        // The element C type comes from the checked `Ptr<T>` type. The
        // pipeline always sets type information (and the type checker
        // guarantees the base is a `Ptr` with an element kind); anything
        // else fails closed here instead of emitting a wrong-sized load.
        if (type_info_ == nullptr)
        {
            push_error(span, "cannot emit checked pointer read without type information");
            return "0";
        }
        const auto base_t = type_info_->type_of(expr.base->id);
        if (!base_t.has_value() || base_t->kind != curlee::types::TypeKind::Ptr)
        {
            push_error(span, "cannot emit checked pointer read without a checked pointer type");
            return "0";
        }
        const curlee::types::TypeKind elem_kind =
            base_t->element_kind.value_or(curlee::types::TypeKind::U8);
        const std::string c_type =
            std::string(c_type_for_ptr_element(elem_kind));
        return "(*(volatile " + c_type + "*)(uintptr_t)(" + base + "))";
    }

    std::string CEmitter::emit_expr_node(const PtrAddrExpr& expr, Span span)
    {
        // Explicit trusted conversion (issue #340): the pointer's address
        // text unchanged — provenance is already erased at this point.
        if (expr.base == nullptr)
        {
            push_error(span, "missing pointer address base");
            return "0";
        }
        const std::string base = emit_expr_as_text(*expr.base);
        return "(" + base + ")";
    }

    std::string CEmitter::emit_expr_node(const BoxNewExpr& expr, Span span)
    {
        if (expr.length == nullptr || expr.initial == nullptr)
        {
            push_error(span, "invalid box_new expression");
            return "0";
        }
        if (expr.element_name != "Int" && expr.element_name != "U8" &&
            expr.element_name != "U16" && expr.element_name != "U32" &&
            expr.element_name != "U64")
        {
            push_error(span, "unsupported box element type '" +
                                 std::string(expr.element_name) + "'");
            return "0";
        }
        const std::string length = emit_expr_as_text(*expr.length);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string initial = emit_expr_as_text(*expr.initial);
        if (!diags_.empty())
        {
            return "0";
        }
        return "curlee_box_new_" + box_suffix_for_elem(expr.element_name) +
               "(" + length + ", " + initial + ")";
    }

    std::string CEmitter::emit_expr_node(const RefArgExpr& expr, Span)
    {
        // `&a` / `&mut a` (this ticket): a C array already decays to a
        // pointer when passed to a function expecting one (params_c_list
        // emits a ref-array parameter as `T*`, mirroring the existing
        // Phys<T>* precedent), so the bare identifier is the whole
        // argument — no explicit `&`, no copy, identical for `&`/`&mut`.
        return std::string(expr.name);
    }

    std::string CEmitter::emit_expr_node(const TryExpr& expr, Span span)
    {
        // Issue #390: `operand?` unwraps hosted `Option<T>`/`Result<T>`
        // values, which have no C representation (like the `__vec_*`
        // builtins, rejected via is_builtin_call_name). Both C targets
        // reject it here; the VM is the only execution path. The operand
        // is still emitted for its side effects so a nested emission
        // failure is reported rather than shadowed.
        if (expr.operand != nullptr)
        {
            (void)emit_expr_as_text(*expr.operand);
        }
        push_error(span, std::string("`?` is not supported in ") +
                             std::string(target_label()));
        return "0";
    }

} // namespace curlee::codegen
