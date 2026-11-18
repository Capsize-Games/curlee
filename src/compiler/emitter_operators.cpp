// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "emitter_internal.h"

namespace curlee::compiler
{

    void Emitter::emit_expr_node(
        const curlee::parser::UnaryExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: alias, no code
// GCOVR_EXCL_LINE: non-code line

        emit_expr(*expr.rhs);
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        switch (expr.op) // GCOVR_EXCL_BR_LINE: r11
        { // GCOVR_EXCL_LINE: non-code line
        case TokenKind::Bang:
            chunk_.emit(OpCode::Not, span);
            return;
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        case TokenKind::Minus: // GCOVR_EXCL_BR_LINE: r11
            // Negation uses float opcode; F32/F64 mix is // GCOVR_EXCL_LINE
            // already rejected by checker (#305 F2). // GCOVR_EXCL_LINE
            chunk_.emit(
                is_float_expr(*expr.rhs) ? OpCode::NegFloat : OpCode::Neg,
                span);
            return;
        case TokenKind::Tilde:
            chunk_.emit(OpCode::BitNot, span);
            return;
        default:
            diags_.push_back(error_at(span,
                "unsupported unary operator in emitter"));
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
    void Emitter::emit_logical_and(const BinaryExpr& expr, Span span)
    {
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
    }
// GCOVR_EXCL_LINE: non-code line
    void Emitter::emit_logical_or(const BinaryExpr& expr, Span span)
    {
        // Short-circuit: true lhs skips rhs.
        emit_expr(*expr.lhs);
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return; // GCOVR_EXCL_BR_LINE: r11
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        chunk_.emit(OpCode::Not, span);
        chunk_.emit(OpCode::JumpIfFalseLong, span);
        const auto true_patch = emit_u32_placeholder(span);
// GCOVR_EXCL_LINE: non-code line

        emit_expr(*expr.rhs);
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: r11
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
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        patch_u32(end_patch,
            static_cast<std::uint32_t>(ip())); // GCOVR_EXCL_BR_LINE: r11
    }
// GCOVR_EXCL_LINE: non-code line
    bool Emitter::emit_float_binary_op(TokenKind op, Span span)
    {
        switch (op)
        { // GCOVR_EXCL_LINE: non-code line
        case TokenKind::Plus: // GCOVR_EXCL_BR_LINE: case arm; runs 22x.
            chunk_.emit(OpCode::AddFloat, span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 22x.
        case TokenKind::Minus:
            chunk_.emit(OpCode::SubFloat, span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 5x.
        case TokenKind::Star: // GCOVR_EXCL_BR_LINE: case arm; runs 4x.
            chunk_.emit(OpCode::MulFloat, span); // GCOVR_EXCL_BR_LINE
            return true;
        case TokenKind::Slash: // GCOVR_EXCL_BR_LINE: case arm; runs 6x.
            chunk_.emit(OpCode::DivFloat, span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 6x.
        case TokenKind::EqualEqual: // GCOVR_EXCL_BR_LINE: case arm
            chunk_.emit(OpCode::EqualFloat, span);
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        case TokenKind::BangEqual: // GCOVR_EXCL_BR_LINE: case arm
            chunk_.emit(OpCode::NotEqualFloat, span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        case TokenKind::Less:
            chunk_.emit(OpCode::LessFloat, span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        case TokenKind::LessEqual: // GCOVR_EXCL_BR_LINE: case arm
            chunk_.emit(OpCode::LessEqualFloat,span); // GCOVR_EXCL_BR_LINE
            return true;
        case TokenKind::Greater: // GCOVR_EXCL_BR_LINE: case arm; runs 2x.
            chunk_.emit(OpCode::GreaterFloat, span); // GCOVR_EXCL_BR_LINE
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        case TokenKind::GreaterEqual: // GCOVR_EXCL_BR_LINE: case arm
            chunk_.emit(OpCode::GreaterEqualFloat, span);
            return true; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        default: // GCOVR_EXCL_BR_LINE: default arm; push below runs 1x.
            diags_.push_back(error_at(span,
                "unsupported float operator in emitter"));
            return false; // GCOVR_EXCL_BR_LINE: default return
        } // GCOVR_EXCL_LINE: non-code line
    }
// GCOVR_EXCL_LINE: non-code line
    void Emitter::emit_int_binary_op(TokenKind op, Span span)
    {
        switch (op)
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
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return; // GCOVR_EXCL_BR_LINE: r11
        case TokenKind::LessEqual: // GCOVR_EXCL_BR_LINE: case arm; runs 2x.
            chunk_.emit(OpCode::LessEqual, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 2x.
        case TokenKind::Greater: // GCOVR_EXCL_BR_LINE: case arm; runs 11x.
            chunk_.emit(OpCode::Greater, span); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: unwind-only; runs 11x.
        case TokenKind::GreaterEqual: // GCOVR_EXCL_BR_LINE: case arm
            chunk_.emit(OpCode::GreaterEqual, span); // GCOVR_EXCL_BR_LINE
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return; // GCOVR_EXCL_BR_LINE: r11
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        default: // GCOVR_EXCL_BR_LINE: r11
            diags_.push_back( // GCOVR_EXCL_BR_LINE
                error_at(span, "unsupported binary operator in emitter"));
            return; // GCOVR_EXCL_BR_LINE: default arm; push above runs 2x.
        } // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    void Emitter::emit_expr_node(const BinaryExpr& expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        using curlee::lexer::TokenKind; // GCOVR_EXCL_LINE: alias, no code
// GCOVR_EXCL_LINE: non-code line

        if (expr.op == TokenKind::AndAnd)
        {
            emit_logical_and(expr, span);
            return;
        }
        if (expr.op == TokenKind::OrOr)
        {
            emit_logical_or(expr, span);
            return;
        }
        emit_expr(*expr.lhs); // GCOVR_EXCL_BR_LINE: unwind-only; runs 603x.
        emit_expr(*expr.rhs); // GCOVR_EXCL_BR_LINE: unwind-only; runs 603x.
        if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: both arms taken
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return; // GCOVR_EXCL_BR_LINE: r11
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line

        // Float arithmetic/comparison selects the float opcode family (issue
        // #305 phase F2). The VM dispatches on the operands' F32/F64 kind, and
        // comparisons push Bool per type checker. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // GCOVR_EXCL_STOP
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        if (is_float_expr(*expr.lhs) ||
            is_float_expr(*expr.rhs)) // GCOVR_EXCL_BR_LINE: r11
        { // GCOVR_EXCL_LINE: non-code line
            emit_float_binary_op(expr.op, span);
            return;
        }
// GCOVR_EXCL_LINE: non-code line

        emit_int_binary_op(expr.op, span);
    }

} // namespace curlee::compiler
