// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

    std::string CEmitter::emit_expr_as_text(const Expr& expr)
    {
        // Node types do not carry their own id; TypeInfo is keyed by it.
        current_expr_id_ = expr.id;
        if (hosted_)
        {
            // Hosted `String + String` lowers through the runtime
            // helper; anything else falls through below.
            if (const auto concat = try_emit_hosted_string_add(expr))
            {
                return *concat;
            }
        }
        return std::visit([&](const auto& node) { return emit_expr_node(node,
                          expr.span); },
                          expr.node);
    }

    std::string CEmitter::emit_expr_node(const IntExpr& expr, Span span)
    {
        (void)span;
        // The lexeme may carry underscores only for PhysAddrLiteral-wrapped
        // write() values (e.g. 0xFF88_00) and phys() addresses; strip them for
        // valid C. Ordinary decimal Int literals never contain underscores.
        return strip_underscores(expr.lexeme);
    }

    std::string CEmitter::emit_expr_node(const FloatExpr& expr, Span span)
    {
        reject_float_for_no_sse(span);
        if (float_rejected())
        {
            return "0";
        }

        bool as_f32 = false;
        if (type_info_ != nullptr)
        {
            // The literal's contextual type was recorded against the enclosing
            // Expr's id (emit_expr_as_text sets current_expr_id_).
            const auto t = type_info_->type_of(current_expr_id_);
            as_f32 = t.has_value() && t->kind == curlee::types::TypeKind::F32;
        }

        const std::string text = strip_underscores(expr.lexeme);
        if (as_f32)
        {
            const float value = std::strtof(text.c_str(), nullptr);
            if (!std::isfinite(value))
            {
                push_error(span, "float literal '" + std::string(expr.lexeme) +
                                     "' is not a finite F32 value");
                return "0";
            }
            return curlee::base::f32_text(static_cast<double>(value)) + "f";
        }

        const double value = std::strtod(text.c_str(), nullptr);
        if (!std::isfinite(value))
        {
            push_error(span, "float literal '" + std::string(expr.lexeme) +
                                 "' is not a finite F64 value");
            return "0";
        }
        return curlee::base::f64_text(value);
    }

    std::string CEmitter::emit_expr_node(const BoolExpr& expr, Span span)
    {
        (void)span;
        return expr.value ? "1" : "0";
    }

    std::string CEmitter::emit_expr_node(const StringExpr& expr, Span span)
    {
        if (hosted_)
        {
            // The Curlee escape set (`\n \t \r \\ \"`) matches C, so
            // the lexeme (quotes included) is already a valid C string
            // literal; the front-end rejects anything else.
            return "curlee_str_from_cstr(" + std::string(expr.lexeme) + ")";
        }
        push_error(span, "builtin string literal is not supported in "
                         "freestanding target");
        return "0";
    }

    std::string CEmitter::emit_expr_node(const NameExpr& expr, Span span)
    {
        (void)span;
        return std::string(expr.name);
    }

    std::string CEmitter::emit_expr_node(const GroupExpr& expr, Span span)
    {
        (void)span;
        return "(" + emit_expr_as_text(*expr.inner) + ")";
    }

    std::string CEmitter::emit_expr_node(const UnaryExpr& expr, Span span)
    {
        using curlee::lexer::TokenKind;
        const std::string rhs = emit_expr_as_text(*expr.rhs);
        if (!diags_.empty())
        {
            return "0";
        }

        switch (expr.op)
        {
        case TokenKind::Bang:
            return "!(" + rhs + ")";
        case TokenKind::Minus:
            return "-(" + rhs + ")";
        case TokenKind::Tilde:
            return "~(" + rhs + ")";
        default:
            push_error(span,
                       "unsupported unary operator in freestanding target");
            return "0";
        }
    }

    std::string CEmitter::emit_expr_node(const BinaryExpr& expr, Span span)
    {
        using curlee::lexer::TokenKind;
        // Keep this node's type id across recursive emission of its operands.
        // emit_expr_as_text updates current_expr_id_ at every nested node, so
        // consulting it after emitting the RHS would classify `x / f64(2)`
        // using the Int literal `2` instead of this F64 division expression.
        const std::size_t expr_id = current_expr_id_;

        const std::string lhs = emit_expr_as_text(*expr.lhs);
        if (!diags_.empty())
        {
            return "0";
        }
        const std::string rhs = emit_expr_as_text(*expr.rhs);
        if (!diags_.empty())
        {
            return "0";
        }

        // Checked-pointer arithmetic (issue #340): pointers lower to
        // `int64_t` addresses, so an element offset scales through the
        // element C type. Difference yields an element count; identity
        // compares addresses directly (same object by proof). Type
        // information names the pointer operand; without it the emitter
        // cannot scale and fails closed for a pointer shape, while
        // ordinary arithmetic is unaffected.
        bool ptr_lhs = false;
        bool ptr_rhs = false;
        std::string ptr_c_type;
        if (type_info_ != nullptr)
        {
            if (const auto lhs_t = type_info_->type_of(expr.lhs->id);
                lhs_t.has_value() && lhs_t->kind == curlee::types::TypeKind::Ptr)
            {
                ptr_lhs = true;
                ptr_c_type = std::string(c_type_for_ptr_element(
                    lhs_t->element_kind.value_or(curlee::types::TypeKind::U8)));
            }
            if (const auto rhs_t = type_info_->type_of(expr.rhs->id);
                rhs_t.has_value() && rhs_t->kind == curlee::types::TypeKind::Ptr)
            {
                ptr_rhs = true;
                ptr_c_type = std::string(c_type_for_ptr_element(
                    rhs_t->element_kind.value_or(curlee::types::TypeKind::U8)));
            }
        }

        switch (expr.op)
        {
        case TokenKind::Plus:
            if (ptr_lhs || ptr_rhs)
            {
                // `p + k` and `k + p` (the only type-checked shapes with a
                // `Ptr` operand): scale the integer side by the element
                // type through C pointer arithmetic, then back to an
                // address word.
                if (ptr_lhs)
                {
                    return "((int64_t)(uintptr_t)(((const " + ptr_c_type +
                           "*)(uintptr_t)(" + lhs + ")) + (" + rhs + ")))";
                }
                return "((int64_t)(uintptr_t)(((const " + ptr_c_type +
                       "*)(uintptr_t)(" + rhs + ")) + (" + lhs + ")))";
            }
            return "(" + lhs + " + " + rhs + ")";
        case TokenKind::Minus:
            if (ptr_lhs || ptr_rhs) // GCOVR_EXCL_BR_LINE: Int-Ptr minus rejected upstream; Plus drives both || arms
            {
                // `p - k` scales like `+`; `p - q` is the element-count
                // difference (a bare `Int - Ptr` is rejected by the type
                // checker, so a pointer on the right always meets one on
                // the left here).
                if (ptr_rhs)
                {
                    return "((int64_t)(((const " + ptr_c_type +
                           "*)(uintptr_t)(" + lhs + ")) - ((const " + ptr_c_type +
                           "*)(uintptr_t)(" + rhs + "))))";
                }
                return "((int64_t)(uintptr_t)(((const " + ptr_c_type +
                       "*)(uintptr_t)(" + lhs + ")) - (" + rhs + ")))";
            }
            return "(" + lhs + " - " + rhs + ")";
        case TokenKind::Star:
            return "(" + lhs + " * " + rhs + ")";
        case TokenKind::Slash:
            return guard_divmod(span, lhs, rhs, false, expr_id);
        case TokenKind::Percent:
            return guard_divmod(span, lhs, rhs, true, expr_id);
        case TokenKind::Amp:
            return "(" + lhs + " & " + rhs + ")";
        case TokenKind::Pipe:
            return "(" + lhs + " | " + rhs + ")";
        case TokenKind::Caret:
            return "(" + lhs + " ^ " + rhs + ")";
        case TokenKind::ShiftLeft:
            return "(" + lhs + " << " + rhs + ")";
        case TokenKind::ShiftRight:
            return "(" + lhs + " >> " + rhs + ")";
        case TokenKind::EqualEqual:
            return "(" + lhs + " == " + rhs + ")";
        case TokenKind::BangEqual:
            return "(" + lhs + " != " + rhs + ")";
        case TokenKind::Less:
            return "(" + lhs + " < " + rhs + ")";
        case TokenKind::LessEqual:
            return "(" + lhs + " <= " + rhs + ")";
        case TokenKind::Greater:
            return "(" + lhs + " > " + rhs + ")";
        case TokenKind::GreaterEqual:
            return "(" + lhs + " >= " + rhs + ")";
        case TokenKind::AndAnd:
            return "(" + lhs + " && " + rhs + ")";
        case TokenKind::OrOr:
            return "(" + lhs + " || " + rhs + ")";
        default:
            push_error(span,
                       "unsupported binary operator in freestanding target");
            return "0";
        }
    }

    std::string CEmitter::emit_expr_node(const MemberExpr& expr, Span span)
    {
        if (expr.base == nullptr)
        {
            push_error(span, "invalid member access in freestanding target");
            return "0";
        }
        const std::string base = emit_expr_as_text(*expr.base);
        if (!diags_.empty())
        {
            return "0";
        }
        return "(" + base + ")." + std::string(expr.member);
    }

    std::string CEmitter::emit_expr_node(const ScopedNameExpr& expr, Span span)
    {
        (void)span;
        const std::string c_type = mangle_type_name(expr.lhs);
        const std::string tag = mangle_variant_name(expr.lhs, expr.rhs);

        // Only reference .payload for variants that actually carry one.
        bool has_payload = false;
        // checker-dom
        if (const auto it = enums_.find(expr.lhs);
            it != enums_.end()) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            for (const auto& v : it->second->variants)
            {
                if (v.name == expr.rhs && v.payload.has_value())
                {
                    has_payload = true;
                    break;
                }
            }
        }

        // The front-end requires a payload argument for payload-bearing
        // variants, so this path is defense-in-depth only. Guard against a
        // payload type with no storable C representation (its enum would have
        // replaced by a placeholder with no `.payload` member; initialize
        // the payload with `{0}`, valid for both scalars and aggregates.
        if (has_payload)
        {
            const curlee::parser::TypeName* pt = variant_payload_type(expr);
            // Unreachable: the enum-declaration check rejects the same
            // unstorable payload first and the run stops before functions
            // emit, so the check below cannot fire.
            // GCOVR_EXCL_START
            if (pt == nullptr || !type_is_storable(*pt))
            {
                push_error(span,
                           "enum variant '" + std::string(expr.lhs) + "::" +
                                 std::string(expr.rhs) +
                                 "' has a payload type with no storable "
                                 "C representation");
                return "0";
            }
            // GCOVR_EXCL_STOP
        }

        std::string out = "((" + c_type + "){ .tag = " + tag;
        if (has_payload)
        {
            out += ", .payload." + std::string(expr.rhs) + " = {0}";
        }
        out += " })";
        return out;
    }

    std::string CEmitter::emit_variant_tag_ref(const ScopedNameExpr& expr)
    {
        return mangle_variant_name(expr.lhs, expr.rhs);
    }

    std::optional<std::string> CEmitter::emit_struct_field_init(
        const StructLiteralExpr& expr, std::string_view field_name, Span span)
    {
        const auto* value = find_field_value(expr, field_name);
        if (value == nullptr)
        {
            push_error(span, "missing field '" + std::string(field_name) +
                             "' in struct literal for '" +
                             std::string(expr.type_name) + "'");
            return std::nullopt;
        }
        const std::string text = emit_expr_as_text(*value);
        if (!diags_.empty())
        {
            return std::nullopt;
        }
        return "." + std::string(field_name) + " = " + text;
    }

    std::optional<std::string> CEmitter::emit_struct_field_inits(
        const StructLiteralExpr& expr, const StructDecl& decl, Span span)
    {
        std::string out;
        for (const auto& field : decl.fields)
        {
            const auto init = emit_struct_field_init(expr, field.name, span);
            if (!init.has_value())
            {
                return std::nullopt;
            }
            out += std::string(out.empty() ? "" : ", ") + *init;
        }
        return out;
    }

    std::optional<std::string> CEmitter::emit_struct_literal_braces(
        const StructLiteralExpr& expr, Span span)
    {
        const auto it = structs_.find(expr.type_name);
        if (it == structs_.end())
        {
            push_error(span, "unknown struct '" + std::string(expr.type_name) +
                             "' in freestanding target");
            return std::nullopt;
        }
        const auto inits = emit_struct_field_inits(expr, *it->second, span);
        if (!inits.has_value())
        {
            return std::nullopt;
        }
        return "{ " + *inits + " }";
    }

    std::string CEmitter::emit_expr_node(const StructLiteralExpr& expr,
                                         Span span)
    {
        const auto braces = emit_struct_literal_braces(expr, span);
        if (!braces.has_value())
        {
            return "0";
        }
        // C99 compound literal: (curlee_Point){ .x = ..., .y = ... }
        return "((" + mangle_type_name(expr.type_name) + ")" + *braces + ")";
    }

    const curlee::parser::Expr* CEmitter::find_field_value(
        const StructLiteralExpr& literal,
                                                 std::string_view field_name)
    {
        for (const auto& f : literal.fields)
        {
            if (f.name == field_name)
            {
                return f.value.get();
            }
        }
        return nullptr;
    }

} // namespace curlee::codegen
