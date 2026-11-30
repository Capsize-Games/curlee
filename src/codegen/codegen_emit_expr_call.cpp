// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

    std::string CEmitter::emit_enum_constructor(const ScopedNameExpr& scoped,
                                                const Expr* payload,
                                      Span span)
    {
        const auto it = enums_.find(scoped.lhs);
        if (it == enums_.end())
        {
            push_error(span, "unknown enum '" + std::string(scoped.lhs) +
                             "' in freestanding target");
            return "0";
        }

        const std::string c_type = mangle_type_name(scoped.lhs);
        const std::string tag = mangle_variant_name(scoped.lhs, scoped.rhs);

        // Defense-in-depth: the front-end requires a payload argument for
        // payload-bearing variants, and emit_enum_decl rejects non-storable
        // payload types up front. Guard here so a rejected payload can never
        // be referenced through `.payload.X`.
        if (payload != nullptr)
        {
            const curlee::parser::TypeName* pt = variant_payload_type(scoped);
            // The declaration check rejects a non-storable payload first and
            // the run stops before any constructor emits, so the right-hand
            // arm cannot fire.
            // GCOVR_EXCL_BR_START
            if (pt == nullptr || !type_is_storable(*pt))
            // GCOVR_EXCL_BR_STOP
            {
                push_error(span,
                           "enum variant '" + std::string(scoped.lhs) + "::" +
                                 std::string(scoped.rhs) +
                                 "' has a payload type with no storable "
                                 "C representation");
                return "0";
            }
        }

        std::string out = "((" + c_type + "){ .tag = " + tag;
        if (payload != nullptr)
        {
            const std::string payload_text = emit_expr_as_text(*payload);
            if (!diags_.empty())
            {
                return "0";
            }
            out += ", .payload." + std::string(scoped.rhs) + " = " +
                                               payload_text;
        }
        out += " })";
        return out;
    }

    const curlee::parser::TypeName* CEmitter::variant_payload_type(
        const ScopedNameExpr& variant) const
    {
        const auto it = enums_.find(variant.lhs);
        // Unreachable: both callers verify the enum's presence in this same
        // map (has_payload / variant_has_payload) immediately before calling.
        // GCOVR_EXCL_START
        if (it == enums_.end())
        {
            return nullptr;
        }
        // GCOVR_EXCL_STOP
        for (const auto& v : it->second->variants)
        {
            if (v.name == variant.rhs && v.payload.has_value())
            {
                return &*v.payload;
            }
        }
        return nullptr;
    }

    std::optional<std::string> CEmitter::emit_len_call(const CallExpr& expr,
                                                       Span span)
    {
            if (expr.args.size() != 1)
            {
                push_error(span, "len expects exactly one argument");
                return "0";
            }
            const auto* name = std::get_if<NameExpr>(&expr.args[0].node);
            if (name == nullptr)
            {
                push_error(span, "len expects an array or slice binding name");
                return "0";
            }
            if (box_vars_.find(name->name) != box_vars_.end())
            {
                return "curlee_box_len(" + std::string(name->name) + ")";
            }
            const auto it = ref_array_param_lens_.find(name->name);
            if (it != ref_array_param_lens_.end())
            {
                // Curlee Int is signed 64-bit. Keep fixed local lengths
                // in that type before they participate in surrounding
                // arithmetic; a bare decimal literal is a C int.
                return "(int64_t)(" + it->second + ")";
            }
            const std::string array = std::string(name->name);
            return "(int64_t)(sizeof(" + array + ") / sizeof((" +
                   array + ")[0]))";
    }

    std::string CEmitter::emit_box_builtin_call(const NameExpr& callee_name,
                                      const CallExpr& expr, Span span)
    {
        if (expr.args.size() != 1)
        {
            push_error(span, std::string(callee_name.name) +
                                 " expects exactly one argument");
            return "0";
        }
        const Expr* arg = &expr.args[0];
        while (true)
        {
            const auto* group = std::get_if<GroupExpr>(&arg->node);
            if (group == nullptr || group->inner == nullptr)
            {
                break;
            }
            arg = group->inner.get();
        }
        const auto* name = std::get_if<NameExpr>(&arg->node);
        if (name == nullptr)
        {
            push_error(span, std::string(callee_name.name) +
                                 " expects a Box binding name");
            return "0";
        }
        if (callee_name.name == "box_ok")
        {
            return "curlee_box_is_ok(" + std::string(name->name) + ")";
        }
        return "curlee_box_free_owner(" + std::string(name->name) + ")";
    }

    std::optional<std::string> CEmitter::emit_float_conv_call(
        const NameExpr& callee_name, const CallExpr& expr, Span span)
    {
            reject_float_for_no_sse(span);
            if (float_rejected())
            {
                return "0";
            }
            if (expr.args.size() != 1)
            {
                push_error(span, std::string(callee_name.name) +
                                     " expects exactly one argument");
                return "0";
            }
            const std::string arg = emit_expr_as_text(expr.args[0]);
            if (!diags_.empty())
            {
                return "0";
            }
            const std::string c_type =
                (callee_name.name == "f32") ? "float" : "double";
            return "((" + c_type + ")(" + arg + "))";
    }

    std::string CEmitter::emit_variant_is_call(const CallExpr& expr, Span span)
    {
        if (expr.args.size() != 2)
        {
            push_error(span, "variant_is expects exactly 2 arguments");
            return "0";
        }
        const auto* variant = std::get_if<ScopedNameExpr>(&expr.args[1].node);
        if (variant == nullptr)
        {
            push_error(span,
                       "variant_is expects second argument Enum::Variant");
            return "0";
        }
        const std::string value = emit_expr_as_text(expr.args[0]);
        if (!diags_.empty())
        {
            return "0";
        }
        return "((" + value + ").tag == " + emit_variant_tag_ref(*variant) +
                 ")";
    }

    std::string CEmitter::emit_variant_unwrap_call(const CallExpr& expr,
                                                   Span span)
    {
        if (expr.args.size() != 2)
        {
            push_error(span, "variant_unwrap expects exactly 2 arguments");
            return "0";
        }
        const auto* variant = std::get_if<ScopedNameExpr>(&expr.args[1].node);
        if (variant == nullptr)
        {
            push_error(span,
                       "variant_unwrap expects second argument Enum::Variant");
            return "0";
        }
        // Defensive: the type checker rejects unwrapping a payload-less
        // variant; guard here anyway against future front-end changes.
        if (!variant_has_payload(*variant))
        {
            push_error(span,
                       "variant_unwrap requires a payload-bearing variant in "
                             "freestanding target");
            return "0";
        }
        // Defense-in-depth: an enum whose payload type was rejected is
        // replaced by a placeholder with no `.payload` member; emitting
        // `.payload.X` against it would be invalid C.
        {
            const curlee::parser::TypeName* pt =
                variant_payload_type(*variant);
            // Unreachable: same domination as the constructor tag path
            // above (the declaration check rejects the payload first).
            // GCOVR_EXCL_START
            if (pt == nullptr || !type_is_storable(*pt))
            {
                push_error(span,
                           "variant_unwrap on '" + std::string(variant->lhs) +
                               "::" +
                                 std::string(variant->rhs) +
                                 "' has a payload type with no storable "
                                 "C representation");
                return "0";
            }
            // GCOVR_EXCL_STOP
        }
        const std::string value = emit_expr_as_text(expr.args[0]);
        if (!diags_.empty())
        {
            return "0";
        }
        return "((" + value + ").payload." + std::string(variant->rhs) + ")";
    }

    std::optional<std::string> CEmitter::try_emit_named_builtin_call(
        const CallExpr& expr, Span span, const NameExpr& callee_name)
    {
        if (callee_name.name == "len")
        {
            return emit_len_call(expr, span).value();
        }
        if (callee_name.name == "box_ok" ||
            callee_name.name == "box_free")
        {
            return emit_box_builtin_call(callee_name, expr, span);
        }
        // Explicit float conversions (issue #305 §5.2): `f32(e)`/`f64(e)`
        // lower to a plain C cast. Handled before the builtin rejection
        // because f32/f64 are in the resolver's builtin call surface.
        if (callee_name.name == "f32" || callee_name.name == "f64")
        {
            return emit_float_conv_call(callee_name, expr, span).value();
        }
        if (callee_name.name == "variant_is" ||
            callee_name.name == "variant_unwrap")
        {
            // Handled below.
            return std::nullopt;
        }
        if (curlee::resolver::is_builtin_call_name(callee_name.name))
        {
            push_error(span, "builtin " + std::string(callee_name.name) +
                                 " is not supported in freestanding target");
            return "0";
        }
        return std::nullopt;
    }

    std::optional<std::string> CEmitter::try_emit_enum_ctor_call(
        const CallExpr& expr, Span span)
    {
        // Enum constructor: `Enum::Variant(payload)` or bare `Enum::Variant`.
        const auto* callee_scoped =
            std::get_if<ScopedNameExpr>(&expr.callee->node);
        if (callee_scoped == nullptr)
        {
            return std::nullopt;
        }
        if (expr.args.size() > 1)
        {
            push_error(span,
                "enum constructors in freestanding target accept at most one "
                             "payload argument");
            return "0";
        }
        const Expr* payload = expr.args.empty() ? nullptr : &expr.args[0];
        return emit_enum_constructor(*callee_scoped, payload, span);
    }

    void CEmitter::reject_python_ffi_call(const CallExpr& expr, Span span)
    {
        // python_ffi.call is a hosted-only builtin (defense-in-depth; the
        // resolver already rejects python_ffi at resolve time).
        if (const auto* recv = std::get_if<MemberExpr>(&expr.callee->node);
            // runs 419x.
            recv != nullptr && recv->base != nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            const auto* base_name = std::get_if<NameExpr>(&recv->base->node);
            // dead; 15x
            if (base_name != nullptr && // GCOVR_EXCL_BR_LINE: u/s
                base_name->name == "python_ffi" &&
                recv->member == "call")
            {
                push_error(span, "builtin python_ffi.call is not supported in "
                                 "freestanding target");
            }
        }
    }

    std::optional<std::string_view> CEmitter::resolve_freestanding_callee(
        const CallExpr& expr, Span span)
    {
        // Plain internal function call.
        if (const auto* callee_name =
                std::get_if<NameExpr>(&expr.callee->node);
            callee_name != nullptr)
        {
            return callee_name->name;
        }
        std::vector<std::string_view> parts;
        // unwind-only
        if (!collect_member_chain(*expr.callee, parts) || // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            parts.size() < 2) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            push_error(
                span,
                "only name calls and module-qualified calls are supported "
                "in freestanding target");
            return std::nullopt;
        }
        const std::vector<std::string_view> qualifier(parts.begin(),
                                                      parts.end() - 1);
        if (!is_import_qualifier(qualifier))
        {
            std::string name;
            for (const auto part : qualifier)
            {
                if (!name.empty())
                {
                    name += ".";
                }
                name += part;
            }
            push_error(span,
                       "unknown module qualifier in freestanding call: '" +
                           name + "'");
            return std::nullopt;
        }
        return parts.back();
    }

    const Function* CEmitter::check_call_target(
        std::string_view callee_fn_name,
                                      const CallExpr& expr, Span span)
    {
        if (!function_names_.contains(callee_fn_name))
        {
            push_error(span,
                       "unknown function '" + std::string(callee_fn_name) +
                                 "' in freestanding target");
            return nullptr;
        }

        // The call argument list mirrors params_c_list: capability args are
        // dropped, and Phys<T> args are passed as the pointer variable (a Phys
        // parameter) or the literal address (a phys<U>(addr) value).
        const Function* callee = find_function(callee_fn_name);
        // Unreachable: function_names_ is populated from program.functions
        // in collect_decls and the contains check above screens the same
        // list find_function searches, so the miss arm cannot fire.
        // GCOVR_EXCL_START
        if (callee == nullptr)
        {
            push_error(span,
                       "unknown function '" + std::string(callee_fn_name) +
                                 "' in freestanding target");
            return nullptr;
        }
        // GCOVR_EXCL_STOP
        if (callee->is_ghost)
        {
            // Ghost functions are verification-only and erased from the C
            // output: runnable code must never call one (it would dangle).
            push_error(span,
                       "cannot call ghost function '" +
                           std::string(callee_fn_name) +
                             "' from runnable code");
            return nullptr;
        }
        if (expr.args.size() != callee->params.size())
        {
            push_error(span,
                       "call to '" + std::string(callee_fn_name) +
                                                 "' expects " +
                             std::to_string(callee->params.size()) +
                                            " argument(s)");
            return nullptr;
        }
        return callee;
    }

    bool CEmitter::append_call_arg(std::string& out, const CallExpr& expr,
                                   Span span,
                         const Function& callee, std::size_t i,
                         bool& first_arg)
    {
        const auto& param = callee.params[i];
        if (param.type.is_capability)
        {
            return true;
        }
        if (!first_arg)
        {
            out += ", ";
        }
        first_arg = false;

        if (param.type.name == "Phys")
        {
            // Phys arg: pass the pointer variable (name) or the literal
            // address cast (phys<U>(addr) value).
            out += emit_phys_arg(expr.args[i], span);
            if (!diags_.empty())
            {
                return false;
            }
            return true;
        }

        if (param.type.is_slice)
        {
            if (const auto* ref =
                    std::get_if<RefArgExpr>(&expr.args[i].node);
                ref != nullptr)
            {
                if (const auto box = box_vars_.find(ref->name);
                    box != box_vars_.end())
                {
                    out += "curlee_box_data_" +
                           box_suffix_for_elem(box->second) + "(" +
                           std::string(ref->name) + "), curlee_box_len(" +
                           std::string(ref->name) + ")";
                    return true;
                }
            }
        }

        out += emit_expr_as_text(expr.args[i]);
        if (!diags_.empty())
        {
            return false;
        }
        if (param.type.is_slice)
        {
            const auto* ref = std::get_if<RefArgExpr>(&expr.args[i].node);
            if (ref == nullptr)
            {
                push_error(span,
                    "slice argument must be a by-reference array binding");
                return false;
            }
            const auto forwarded = ref_array_param_lens_.find(ref->name);
            if (forwarded != ref_array_param_lens_.end())
            {
                out += ", " + forwarded->second;
            }
            else
            {
                const std::string array(ref->name);
                out += ", (int64_t)(sizeof(" + array + ") / sizeof((" +
                       array + ")[0]))";
            }
        }
        return true;
    }

    std::string CEmitter::emit_expr_node(const CallExpr& expr, Span span)
    {
        // Hosted builtins (print, __read_line, __fs_*, __tty_*, __rng_*,
        // vec/set ops) are rejected on the freestanding target. variant_is /
        // variant_unwrap are handled specially below. The builtin list is the
        // resolver's public is_builtin_call_name (single source of truth).
        if (const auto* callee_name =
                std::get_if<NameExpr>(&expr.callee->node);
            callee_name != nullptr)
        {
            if (const auto builtin =
                    try_emit_named_builtin_call(expr, span, *callee_name))
            {
                return *builtin;
            }
        }

        // variant_is(v, Enum::Variant) -> ((v).tag == curlee_Enum_Variant)
        if (const auto* callee_name =
                std::get_if<NameExpr>(&expr.callee->node);
            callee_name != nullptr && callee_name->name == "variant_is")
        {
            return emit_variant_is_call(expr, span);
        }

        // variant_unwrap(v, Enum::Variant) -> ((v).payload.Variant)
        if (const auto* callee_name =
                std::get_if<NameExpr>(&expr.callee->node);
            callee_name != nullptr && callee_name->name == "variant_unwrap")
        {
            return emit_variant_unwrap_call(expr, span);
        }

        if (const auto enum_ctor = try_emit_enum_ctor_call(expr, span))
        {
            return *enum_ctor;
        }

        reject_python_ffi_call(expr, span);

        const auto callee_fn_name =
            resolve_freestanding_callee(expr, span);
        if (!callee_fn_name.has_value())
        {
            return "0";
        }

        const Function* callee =
            check_call_target(*callee_fn_name, expr, span);
        if (callee == nullptr)
        {
            return "0";
        }

        // Extern callees resolve at link time to the verbatim symbol (no
        // curlee_ mangle); internal functions use the mangled name.
        // unwind-only
        auto out = c_call_prefix(*callee, // GCOVR_EXCL_BR_LINE: u/s
                                 *callee_fn_name);
        bool first_arg = true;
        for (std::size_t i = 0; i < expr.args.size(); ++i)
        {
            if (!append_call_arg(out, expr, span, *callee, i, first_arg))
            {
                return "0";
            }
        }
        out += ")";
        return out;
    }

    const Function* CEmitter::find_function(std::string_view name) const
    {
        for (const auto& f : program_->functions) // GCOVR_EXCL_BR_LINE: u/s
        {
            if (f.name == name)
            {
                return &f;
            }
        }
        // Unreachable: the sole caller screens the same program.functions
        // list via function_names_ before calling (see above).
        return nullptr; // GCOVR_EXCL_LINE: unreachable; sole caller pre-screens via function_names_
    }

    bool CEmitter::variant_has_payload(const ScopedNameExpr& variant)
    {
        const auto it = enums_.find(variant.lhs);
        if (it == enums_.end())
        {
            return false;
        }
        for (const auto& v : it->second->variants)
        {
            if (v.name == variant.rhs && v.payload.has_value())
            {
                return true;
            }
        }
        return false;
    }

} // namespace curlee::codegen
