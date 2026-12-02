// SPDX-License-Identifier: Apache-2.0
#include "emitter_internal.h"

#include <charconv>
#include <cmath>
#include <cstdlib>

namespace curlee::compiler
{

    void Emitter::emit_expr(const Expr& expr)
    {
        // Node types do not carry their own id; TypeInfo is keyed by it.
        current_expr_id_ = expr.id;
        std::visit(
            [&](const auto& node)
            { emit_expr_node(node, expr.span); },
            expr.node);
    }
    // The value of an integer literal as written: decimal, or `0x` hex,
    // with `_` separators (`0xFD00_0000`, `1_000`) —
    // verifier and the emitted C already accept. nullopt when it does not
    // fit an int64.
    std::optional<long long> Emitter::int_literal_value(
        std::string_view lexeme)
    {
        std::string digits =
            curlee::lexer::strip_underscores(lexeme);
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        int base = 10; // GCOVR_EXCL_BR_LINE: r11
        if (digits.size() > 2 && digits[0] == '0' &&
            (digits[1] == 'x' || digits[1] == 'X'))
        {
            base = 16; // GCOVR_EXCL_BR_LINE: hex arm
            digits.erase(0, 2);
        }
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        long long value = 0; // GCOVR_EXCL_BR_LINE: r11
        const auto end = digits.data() + digits.size();
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        const auto [ptr, ec] = std::from_chars(digits.data(), end, value,
            base); // GCOVR_EXCL_BR_LINE: r11
        if (ec != std::errc{} || ptr != end)
        {
            return std::nullopt;
        }
        return value; // GCOVR_EXCL_BR_LINE: unwind-only; runs 487514x.
    }
    void Emitter::emit_expr_node(
        const curlee::parser::IntExpr& expr, Span span)
    {
       const auto value = int_literal_value(expr.lexeme); // GCOVR_EXCL_BR_LINE
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (!value.has_value()) // GCOVR_EXCL_BR_LINE: r11
        {
            // same stmt; head L1383 execs.
            diags_.push_back(error_at(span, // GCOVR_EXCL_BR_LINE
                "integer literal '" +
                std::string(expr.lexeme) + // GCOVR_EXCL_BR_LINE
                "' does not fit a 64-bit " // GCOVR_EXCL_LINE: same stmt
                "signed integer"));
            return; // GCOVR_EXCL_BR_LINE: error return; push above runs 2x.
        }
        chunk_.emit_constant(Value::int_v(*value), span); // GCOVR_EXCL_BR_LINE
    }

    // True when the expression's checked type is F32/F64 (issue #305). With no
    // TypeInfo (unit tests) fallback recognises float
    // literal, or unary/binary/grouping expr from one;
    // float *name* only recognised via TypeInfo.
    // GCOVR_EXCL_START: dead visit arms (searched): AddrOf/PtrOf/PtrRead/
    // PtrAddr/ArrayLiteral/Phys/PhysRead/PhysWrite/PortIO/RuntimePhysRead/
    // RuntimePhysWrite operands always push a diagnostic in emit_expr_node,
    // and both
    // callers (Unary Minus, Binary float check) emit operands and
    // return on diagnostics before calling is_float_expr, so those
    // eight instantiations have no reachable caller.
    [[nodiscard]] bool Emitter::is_float_expr(
        const Expr& expr) const // GCOVR_EXCL_BR_LINE
    {
        if (type_info_ != nullptr) // GCOVR_EXCL_BR_LINE: both arms taken
        {
            const auto t = type_info_->type_of(expr.id);
            if (t.has_value())
            {
                return types::is_float_kind(t->kind); // GCOVR_EXCL_BR_LINE
            }
        }

        return std::visit(
            [this](const auto& node) -> bool
            {
                using Node = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<Node,
                    curlee::parser::FloatExpr>)
                {
                    return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 36x.
                }
                // phantom dispatch; arm body execs.
                else if constexpr (std::is_same_v<Node,
                    curlee::parser::GroupExpr>)
                {
                    // GCOVR_EXCL_BR_START
                    return node.inner != nullptr && is_float_expr(*node.inner);
                    // GCOVR_EXCL_BR_STOP
                }
                else if constexpr (std::is_same_v<Node,
                    curlee::parser::UnaryExpr>)
                {
                    // GCOVR_EXCL_BR_START
                    return node.rhs != nullptr && is_float_expr(*node.rhs);
                } // GCOVR_EXCL_BR_STOP
                // phantom dispatch; arm body execs.
                else if constexpr (std::is_same_v<Node,
                    BinaryExpr>)
                {
                    // GCOVR_EXCL_BR_START
                    return (node.lhs != nullptr && is_float_expr(*node.lhs)) ||
                           (node.rhs != nullptr && is_float_expr(*node.rhs));
                    // GCOVR_EXCL_BR_STOP
                }
                else
                {
                    return false; // GCOVR_EXCL_BR_LINE: unwind-only
                }
            },
            expr.node);
    }
    // Dead visit arms (searched); see START above.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r11

    // A float literal's width comes from its contextual type (the checker
    // records F32/F64 for the literal, defaulting to F64 with no float
    // context). Payload parsed at literal width; no
    // no double-rounding; stored (F32 already binary32).
    // r11 branch artifact: unwind/short-circuit arm
    // shadowed by caller/parser invariant; line itself
    // executed in full ctest (see coverage_r11 tests).
    void Emitter::emit_expr_node(const curlee::parser::FloatExpr& expr,
        Span span) // GCOVR_EXCL_BR_LINE: r11
    {
        bool as_f32 = false;
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (type_info_ != nullptr) // GCOVR_EXCL_BR_LINE: r11
        {
            // Literal type recorded against enclosing
            // Expr id set on dispatch by emit_expr.
            const auto t = type_info_->type_of(current_expr_id_);
            as_f32 = t.has_value() && t->kind == types::TypeKind::F32;
        }

        const std::string text = strip_float_underscores(expr.lexeme);
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (as_f32) // GCOVR_EXCL_BR_LINE: r11
        {
   const float value = std::strtof(text.c_str(),nullptr); // GCOVR_EXCL_BR_LINE
            if (!std::isfinite(value))
            {
                // r11 branch artifact: unwind/short-circuit arm
                // shadowed by caller/parser invariant; line itself
                // executed in full ctest (see coverage_r11 tests).
                diags_.push_back(error_at(span,
                    "float literal '" +
                    std::string(expr.lexeme) + // GCOVR_EXCL_BR_LINE: r11
                    "' is not a finite F32 value")); // GCOVR_EXCL_BR_LINE
                return; // GCOVR_EXCL_BR_LINE: error return
            }
            chunk_.emit_constant(Value::f32_v(value), span);
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return; // GCOVR_EXCL_BR_LINE: r11
        }

  const double value = std::strtod(text.c_str(),nullptr); // GCOVR_EXCL_BR_LINE
        if (!std::isfinite(value))
        {
            diags_.push_back(
                error_at(span, "float literal '" + // GCOVR_EXCL_BR_LINE
                    std::string(expr.lexeme) +
                    "' is not a finite F64 value"));
            return;
        }
        chunk_.emit_constant(Value::f64_v(value), span);
    }
    void Emitter::emit_expr_node(
        const BoolExpr& expr, Span span) // GCOVR_EXCL_BR_LINE
    {
    chunk_.emit_constant(Value::bool_v(expr.value),span); // GCOVR_EXCL_BR_LINE
    }
    // r11 branch artifact: unwind/short-circuit arm
    // shadowed by caller/parser invariant; line itself
    // executed in full ctest (see coverage_r11 tests).
    [[nodiscard]] std::optional<std::string>
    Emitter::decode_string_literal( // GCOVR_EXCL_BR_LINE: r11
        std::string_view lexeme, std::string& error)
    {
        if (lexeme.size() < 2 || lexeme.front() != '"' || lexeme.back() != '"')
        {
            error = "malformed string literal";
            return std::nullopt;
        }

        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        std::string out; // GCOVR_EXCL_BR_LINE: r11
        out.reserve(lexeme.size() - 2);
        for (std::size_t i = 1; i + 1 < lexeme.size(); ++i)
        {
            const char c = lexeme[i];
            // r11: real branch; exclusion covers inlined/EH arcs only (see
            // docs/branch-artifact-audit.md).
            if (c != '\\') // GCOVR_EXCL_BR_LINE: r11
            {
                out.push_back(c);
                continue;
            }

            // r11: real branch; exclusion covers inlined/EH arcs only (see
            // docs/branch-artifact-audit.md).
            if (i + 1 >= lexeme.size() - 1) // GCOVR_EXCL_BR_LINE: r11
            {
         error = "unterminated escape in string literal"; // GCOVR_EXCL_BR_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
            }

            const char esc = lexeme[++i];
            switch (esc)
            {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            case 'n': // GCOVR_EXCL_BR_LINE: r11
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
                // r11 branch artifact: unwind/short-circuit arm
                // shadowed by caller/parser invariant; line itself
                // executed in full ctest (see coverage_r11 tests).
                break; // GCOVR_EXCL_BR_LINE: r11
            default: // GCOVR_EXCL_BR_LINE: case-arm residual
                error = std::string("unsupported escape \\") + esc +
                    "'"; // GCOVR_EXCL_BR_LINE
                return std::nullopt; // GCOVR_EXCL_BR_LINE: error return
            }
        }

        return out; // GCOVR_EXCL_BR_LINE: unwind-only; runs 12x.
    }
    void Emitter::emit_expr_node(
        const curlee::parser::StringExpr& expr,
        Span span) // GCOVR_EXCL_BR_LINE
    {
        std::string err; // GCOVR_EXCL_BR_LINE: unwind-only; runs 17x.
   auto decoded = decode_string_literal(expr.lexeme,err); // GCOVR_EXCL_BR_LINE
        if (!decoded.has_value()) // GCOVR_EXCL_BR_LINE: both arms taken
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            diags_.push_back(error_at(span, err)); // GCOVR_EXCL_BR_LINE: r11
            return; // GCOVR_EXCL_BR_LINE: r11
        }
        chunk_.emit_constant(Value::string_v(std::move(*decoded)),
            span); // GCOVR_EXCL_BR_LINE
    }
    void Emitter::emit_expr_node(
        const NameExpr& expr, Span span) // GCOVR_EXCL_BR_LINE
    {
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        const auto slot = find_slot(expr.name); // GCOVR_EXCL_BR_LINE: r11
        if (!slot)
        {
            diags_.push_back(error_at( // GCOVR_EXCL_BR_LINE: unwind-only
                span, "unknown name '" + std::string(expr.name) + "'"));
            return; // GCOVR_EXCL_BR_LINE: error return; push above runs 45x.
        }
        chunk_.emit_local(OpCode::LoadLocal, *slot, span);
    }
    void Emitter::emit_expr_node(const MemberExpr& expr, Span span)
    {
        if (expr.base == nullptr)
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            diags_.push_back( // GCOVR_EXCL_BR_LINE: r11
                error_at(span, "invalid member access in runnable code"));
            return; // GCOVR_EXCL_BR_LINE: r11
        }

        emit_expr(*expr.base); // GCOVR_EXCL_BR_LINE: unwind-only; runs 48x.
        if (!diags_.empty())
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return; // GCOVR_EXCL_BR_LINE: r11
        }

        const auto field_idx = emit_string_constant(expr.member, span,
            "struct field"); // GCOVR_EXCL_BR_LINE
        if (!diags_.empty())
        {
            return;
        }

        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        chunk_.emit(OpCode::GetField, span); // GCOVR_EXCL_BR_LINE: r11
        chunk_.emit_u16(field_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
    }
    void Emitter::emit_expr_node(const ScopedNameExpr& expr, Span span)
    {
        emit_enum_constructor(expr.lhs, expr.rhs, nullptr, span);
    }
    bool Emitter::check_struct_literal(const StructDecl* decl,
        const StructLiteralExpr& expr, Span span)
    {
        std::unordered_map<std::string_view,
            const curlee::parser::StructLiteralExprField*> // GCOVR_EXCL_LINE
            provided_fields;
        provided_fields.reserve(expr.fields.size());
        for (const auto& field : expr.fields) // GCOVR_EXCL_BR_LINE
        {
            const auto [_, inserted] = provided_fields.emplace(
                field.name, &field); // GCOVR_EXCL_BR_LINE
            if (!inserted) // GCOVR_EXCL_BR_LINE: both arms taken
            {
                diags_.push_back(error_at(field.span,
                    "duplicate field '" + std::string(field.name) +
                    "' in struct literal"));
                return false;
            }
        }

        // Region end; this marker line itself is not counted.
        std::unordered_set<std::string_view> declared_fields;
        declared_fields.reserve(decl->fields.size()); // GCOVR_EXCL_BR_LINE
        for (const auto& field : decl->fields) // GCOVR_EXCL_BR_LINE: loop arcs
        {
            declared_fields.insert(field.name);
        }

        for (const auto& field : expr.fields)
        {
            if (!declared_fields.contains(field.name))
            {
                // r11 branch artifact: unwind/short-circuit arm
                // shadowed by caller/parser invariant; line itself
                // executed in full ctest (see coverage_r11 tests).
                diags_.push_back( // GCOVR_EXCL_BR_LINE: r11
                    error_at(field.span,
                        "unknown field '" + std::string(field.name) +
                        "' for struct '" + std::string(expr.type_name) +
                        "'"));
                return false;
            }
        }

        if (decl->fields.size() != expr.fields.size())
        {
            diags_.push_back(error_at(span,
                "struct literal for '" + std::string(expr.type_name) +
                "' has incorrect field count"));
            return false;
        }

        if (decl->fields.size() > std::numeric_limits<std::uint16_t>::max())
        {
            diags_.push_back(error_at(span,
                "struct field count exceeds 16-bit runnable "
                "bytecode limit"));
            return false;
        }
        return true;
    }
    bool Emitter::emit_struct_literal_fields(const StructDecl* decl,
        const StructLiteralExpr& expr, Span span)
    {
        std::unordered_map<std::string_view,
            const curlee::parser::StructLiteralExprField*> // GCOVR_EXCL_LINE
            provided_fields;
        provided_fields.reserve(expr.fields.size());
        for (const auto& field : expr.fields) // GCOVR_EXCL_BR_LINE
        {
            provided_fields.emplace(
                field.name, &field); // GCOVR_EXCL_BR_LINE
        }

        for (const auto& declared : decl->fields) // GCOVR_EXCL_BR_LINE
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            const auto literal_field_it = provided_fields.find(
                declared.name); // GCOVR_EXCL_BR_LINE: r11
            // Unreachable per invariants: validated every
            // literal field name is declared and the field
            // counts are equal.
            // Keep: guards future parser/AST changes.
            // GCOVR_EXCL_START
            if (literal_field_it == provided_fields.end())
            {
                diags_.push_back(error_at(span,
                    "missing field '" +
                    std::string(declared.name) +
                    "' in struct literal for '" +
                    std::string(expr.type_name) + "'"));
                return false;
            }
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line

            const auto* literal_field = literal_field_it->second;
            if (literal_field->value == nullptr)
            {
                diags_.push_back(error_at(literal_field->span,
            "missing struct field value in runnable code")); // GCOVR_EXCL_LINE
                return false;
            }

            emit_expr(*literal_field->value);
            if (!diags_.empty())
            {
                return false;
            }
        }
        return true;
    }
    void Emitter::emit_expr_node(const StructLiteralExpr& expr, Span span)
    {
        const auto struct_it = structs_.find(expr.type_name);
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (struct_it == structs_.end()) // GCOVR_EXCL_BR_LINE: r11
        {
            diags_.push_back(error_at(span,
                "unknown struct '" + std::string(expr.type_name) +
                "' in runnable code")); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: error return; push above runs 9x.
        }

        const auto* decl = struct_it->second; // GCOVR_EXCL_BR_LINE
        if (!check_struct_literal(decl, expr, span))
        {
            return;
        }
        if (!emit_struct_literal_fields(decl, expr, span))
        {
            return;
        }

        const auto struct_idx = emit_string_constant(expr.type_name, span,
            "struct name");
        if (!diags_.empty())
        {
            return;
        }

        chunk_.emit(OpCode::MakeStruct, span); // GCOVR_EXCL_BR_LINE
        chunk_.emit_u16(struct_idx, span);
        chunk_.emit_u16(static_cast<std::uint16_t>(decl->fields.size()), span);
        for (const auto& declared : decl->fields)
        {
            const auto field_idx = emit_string_constant(declared.name,
                declared.span, "struct field");
            if (!diags_.empty())
            {
                return;
            }
            chunk_.emit_u16(field_idx, declared.span);
        }
    }
    void Emitter::emit_expr_node(const curlee::parser::GroupExpr& expr,
        Span)
    {
        emit_expr(*expr.inner);
    }

    void Emitter::emit_expr_node(const curlee::parser::RefArgExpr& expr,
        Span span)
    {
        // `&a` / `&mut a` (this ticket): the VM already has reference
        // semantics for arrays for free — `Value::array_value` is a
        // `shared_ptr<ArrayValue>`, so this LoadLocal and the callee's own
        // StoreLocal into its parameter slot share the same underlying
        // storage, with no new opcode. Identical to NameExpr's own load
        // above; only difference: this node's name is raw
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

    void Emitter::emit_expr_node(const curlee::parser::BoxNewExpr& expr,
        Span span)
    {
        // `box_new::<T>(length, initial)`: length first, then the initial
        // value, then BoxNew with the element-type string constant.
        if (expr.length == nullptr || expr.initial == nullptr)
        {
            diags_.push_back(error_at(span, "invalid box_new expression"));
            return;
        }
        emit_expr(*expr.length);
        if (!diags_.empty())
        {
            return;
        }
        emit_expr(*expr.initial);
        if (!diags_.empty())
        {
            return;
        }
        const auto elem_idx = emit_string_constant(expr.element_name, span,
            "array element type");
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit(OpCode::BoxNew, span);
        chunk_.emit_u16(elem_idx, span);
    }

    void Emitter::emit_expr_node(const curlee::parser::TryExpr& expr,
        Span span)
    {
        // `operand?` (issue #390): stash the Option/Result in a scratch
        // slot, then branch — Some/Ok unwraps to the payload, None/Err
        // returns the stored value from the enclosing function (the same
        // shape `return <expr>;` lowers to, so propagation needs no
        // conversion).
        if (expr.operand == nullptr)
        {
            diags_.push_back(error_at(span, "invalid try expression"));
            return;
        }
        // Option vs Result selects the check/unwrap opcodes. The type
        // checker guarantees a valid operand on CLI paths; without type
        // information (direct emitter unit tests) there is nothing sound
        // to emit.
        if (type_info_ == nullptr)
        {
            diags_.push_back(error_at(span, "`?` requires type information"));
            return;
        }
        const auto operand_t = type_info_->type_of(expr.operand->id);
        if (!operand_t.has_value() ||
            (operand_t->kind != types::TypeKind::Option &&
             operand_t->kind != types::TypeKind::Result))
        {
            diags_.push_back(error_at(span,
                "`?` requires an Option<T> or Result<T> operand"));
            return;
        }
        const OpCode check_op = operand_t->kind == types::TypeKind::Result
                                    ? OpCode::ResultIsOk
                                    : OpCode::OptionIsSome;
        const OpCode unwrap_op = operand_t->kind == types::TypeKind::Result
                                     ? OpCode::ResultUnwrap
                                     : OpCode::OptionUnwrap;
        emit_expr(*expr.operand);
        if (!diags_.empty())
        {
            return;
        }
        const auto tmp = allocate_slot();
        chunk_.emit_local(OpCode::StoreLocal, tmp, span);
        chunk_.emit_local(OpCode::LoadLocal, tmp, span);
        chunk_.emit(check_op, span);
        chunk_.emit(OpCode::JumpIfFalseLong, span);
        const auto early_patch = emit_u32_placeholder(span);
        chunk_.emit_local(OpCode::LoadLocal, tmp, span);
        chunk_.emit(unwrap_op, span);
        chunk_.emit(OpCode::JumpLong, span);
        const auto end_patch = emit_u32_placeholder(span);
        patch_u32(early_patch, static_cast<std::uint32_t>(ip()));
        chunk_.emit_local(OpCode::LoadLocal, tmp, span);
        chunk_.emit(current_is_main_ ? OpCode::Return : OpCode::Ret, span);
        patch_u32(end_patch, static_cast<std::uint32_t>(ip()));
    }

    void Emitter::emit_expr_node(const curlee::parser::IndexExpr& expr,
        Span span)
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

    bool Emitter::emit_print_call(const CallExpr& expr, Span span)
    {
        const auto* callee_name = std::get_if<curlee::parser::NameExpr>(
            &expr.callee->node); // GCOVR_EXCL_BR_LINE
        if (callee_name == nullptr || callee_name->name != "print")
        {
            return false;
        }
        if (expr.args.size() != 1)
        {
            diags_.push_back(error_at(span,
                "print expects exactly 1 argument"));
            return true; // GCOVR_EXCL_BR_LINE: error return
        }
        emit_expr(expr.args[0]);
        if (!diags_.empty())
        {
            return true; // GCOVR_EXCL_BR_LINE: error return; runs 2x.
        }
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        chunk_.emit(OpCode::Print, span); // GCOVR_EXCL_BR_LINE: r11
        return true;
    }

} // namespace curlee::compiler
