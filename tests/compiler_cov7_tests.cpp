// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/vm/vm.h>
#include "../src/compiler/emitter_helpers.h"
#include <iostream>
#include <limits>
#include <memory>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

    struct FloatCmp
    {
        const char* op;
        curlee::vm::OpCode want_op;
        bool want;
    };
    static const FloatCmp kCmps[] = {
        {"<", curlee::vm::OpCode::LessFloat, true},
        {"<=", curlee::vm::OpCode::LessEqualFloat, true},
        {">", curlee::vm::OpCode::GreaterFloat, false},
        {">=", curlee::vm::OpCode::GreaterEqualFloat, false},
        {"==", curlee::vm::OpCode::EqualFloat, false},
        {"!=", curlee::vm::OpCode::NotEqualFloat, true},
    };

// Direct-emitter coverage for the VM emitter's defense-in-depth arms:
// parse, optionally mutate, and emit with no type information,
// mirroring the run_with_expr precedent below. The parsed program borrows
// its identifier spellings from the token buffer, so both travel together.
struct ParsedProgram
{
    // Owns every lexeme the tokens and program borrow.
    std::string source;
    std::vector<curlee::lexer::Token> tokens;
    curlee::parser::Program program;
};

static ParsedProgram parse_program(const std::string& source,
                                   const char* what)
{
    ParsedProgram out;
    out.source = source;
    auto lexed = curlee::lexer::lex(out.source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail(std::string("expected lexing to succeed for ") + what);
    }
    out.tokens =
        std::move(std::get<std::vector<curlee::lexer::Token>>(lexed));
    auto parsed = curlee::parser::parse(out.tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail(std::string("expected parsing to succeed for ") + what);
    }
    out.program = std::move(std::get<curlee::parser::Program>(parsed));
    return out;
}

static curlee::vm::Chunk emit_ok(const std::string& source, const char* what)
{
    auto parsed = parse_program(source, what);
    const auto emitted = curlee::compiler::emit_bytecode(parsed.program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        fail(std::string("expected emission to succeed for ") + what);
    }
    return std::get<curlee::vm::Chunk>(std::move(emitted));
}

static void expect_emit_fail(const std::string& source,
                             const std::string& needle, const char* what)
{
    auto parsed = parse_program(source, what);
    using Diags = std::vector<curlee::diag::Diagnostic>;
    const auto emitted = curlee::compiler::emit_bytecode(parsed.program);
    if (!std::holds_alternative<Diags>(emitted))
    {
        fail(std::string("expected emission to fail for ") + what);
    }
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(emitted);
    for (const auto& d : diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail(std::string("missing '") + needle + "' diagnostic for " + what);
}

static curlee::vm::VmResult run_chunk(const curlee::vm::Chunk& chunk)
{
    curlee::vm::VM vm;
    return vm.run(chunk);
}

// Words to skip for fixed-width ops; 0 means the op is either
// operand-free or handled by the caller switch below.
static std::size_t fixed_op_skip(curlee::vm::OpCode op)
{
    using curlee::vm::OpCode;
    switch (op)
    {
    case OpCode::Constant:
    case OpCode::LoadLocal:
    case OpCode::StoreLocal:
    case OpCode::Jump:
    case OpCode::JumpIfFalse:
    case OpCode::Call:
    case OpCode::ArrayNew:
        return 2;
    case OpCode::JumpLong:
    case OpCode::JumpIfFalseLong:
    case OpCode::CallLong:
    case OpCode::ArrayFromPacked:
        return 4;
    default:
        return 0;
    }
}

static std::vector<curlee::vm::OpCode>
decode_ops(const curlee::vm::Chunk& chunk)
{
    using curlee::vm::OpCode;
    std::vector<OpCode> ops;
    std::size_t ip = 0;
    while (ip < chunk.code.size())
    {
        const auto op = static_cast<OpCode>(chunk.code[ip++]);
        ops.push_back(op);
        ip += fixed_op_skip(op);
        switch (op)
        {
        case OpCode::MakeEnum:
            ip += 5;
            break;
        case OpCode::EnumIs:
        case OpCode::EnumUnwrap:
        case OpCode::GetField:
        case OpCode::SetField:
            ip += 2;
            break;
        case OpCode::MakeStruct:
        {
            const std::uint16_t count_lo = chunk.code[ip + 2];
            const std::uint16_t count_hi = chunk.code[ip + 3];
            const std::uint16_t field_count =
                static_cast<std::uint16_t>(count_lo | (count_hi << 8));
            ip += static_cast<std::size_t>(4 + 2 * field_count);
            break;
        }
        default:
            break;
        }
    }
    return ops;
}

static bool contains_op(
    const std::vector<curlee::vm::OpCode>& ops,
    curlee::vm::OpCode needle)
{
    for (const auto op : ops)
    {
        if (op == needle)
        {
            return true;
        }
    }
    return false;
}

static void check_emitter_float_emit_p2()
{
    for (const auto& cmp : kCmps)
    {
        const std::string source = std::string("fn main() -> Bool {\n"
                                               "  return 1.5 ") +
                                   cmp.op + " 2.5;\n}\n";
        const auto chunk = emit_ok(source, "float comparison");
        if (!contains_op(decode_ops(chunk), cmp.want_op))
        {
            fail("expected float comparison to emit its opcode");
        }
        const auto res = run_chunk(chunk);
        if (!res.ok ||
            !(res.value == curlee::vm::Value::bool_v(cmp.want)))
        {
            fail("expected float comparison to evaluate correctly");
        }
    }
    const auto to32_chunk = emit_ok("fn main() -> F32 {\n"
                                    "  return f32(1);\n"
                                    "}\n",
                                    "to f32");
    if (!contains_op(decode_ops(to32_chunk), curlee::vm::OpCode::ToF32))
    {
        fail("expected f32 conversion to emit ToF32");
    }
    const auto to32_res = run_chunk(to32_chunk);
    if (!to32_res.ok ||
        !(to32_res.value == curlee::vm::Value::f32_v(1.0F)))
    {
        fail("expected f32 conversion to produce 1.0");
    }
    const auto to64_chunk = emit_ok("fn main() -> F64 {\n"
                                    "  return f64(1);\n"
                                    "}\n",
                                    "to f64");
    if (!contains_op(decode_ops(to64_chunk), curlee::vm::OpCode::ToF64))
    {
        fail("expected f64 conversion to emit ToF64");
    }
    const auto to64_res = run_chunk(to64_chunk);
    if (!to64_res.ok ||
        !(to64_res.value == curlee::vm::Value::f64_v(1.0)))
    {
        fail("expected f64 conversion to produce 1.0");
    }
}

static void check_emitter_float_emit_p3()
{
    {
        // With recorded F32 type information, the literal takes the
        // F32 width.
        auto parsed = parse_program("fn main() -> F32 {\n"
                                    "  return 1.5;\n"
                                    "}\n",
                                    "typed f32 literal");
        auto& lit_stmt = parsed.program.functions[0].body.stmts[0];
        auto* lit_ret =
            std::get_if<curlee::parser::ReturnStmt>(&lit_stmt.node);
        if (lit_ret == nullptr || !lit_ret->value.has_value())
        {
            fail("expected a return statement to shape");
        }
        curlee::types::TypeInfo lit_info;
        lit_info.expr_types[lit_ret->value->id] =
            curlee::types::Type{.kind = curlee::types::TypeKind::F32};
        const auto lit_emitted = curlee::compiler::emit_bytecode(
            parsed.program, &lit_info);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                lit_emitted))
        {
            fail("expected emission to succeed for F32 literal");
        }
        const auto lit_res = run_chunk(
            std::get<curlee::vm::Chunk>(std::move(lit_emitted)));
        if (!lit_res.ok ||
            !(lit_res.value == curlee::vm::Value::f32_v(1.5F)))
        {
            fail("expected typed F32 literal to produce 1.5");
        }
    }
}

static void check_emitter_float_emit_p4()
{
    {
        // With recorded F64 operand types, the operator selects the
        // float family through the type-information path.
        auto parsed = parse_program("fn main() -> F64 {\n"
                                    "  return 1.5 + 2.5;\n"
                                    "}\n",
                                    "typed float add");
        auto& add_stmt = parsed.program.functions[0].body.stmts[0];
        auto* add_ret =
            std::get_if<curlee::parser::ReturnStmt>(&add_stmt.node);
        if (add_ret == nullptr || !add_ret->value.has_value())
        {
            fail("expected a return statement to shape");
        }
        auto* add_expr = std::get_if<curlee::parser::BinaryExpr>(
            &add_ret->value->node);
        if (add_expr == nullptr || add_expr->lhs == nullptr ||
            add_expr->rhs == nullptr)
        {
            fail("expected a binary expression to shape");
        }
        curlee::types::TypeInfo add_info;
        add_info.expr_types[add_expr->lhs->id] =
            curlee::types::Type{.kind = curlee::types::TypeKind::F64};
        add_info.expr_types[add_expr->rhs->id] =
            curlee::types::Type{.kind = curlee::types::TypeKind::F64};
        const auto add_emitted = curlee::compiler::emit_bytecode(
            parsed.program, &add_info);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                add_emitted))
        {
            fail("expected emission to succeed for typed float add");
        }
        const auto& chunk = std::get<curlee::vm::Chunk>(add_emitted);
        if (!contains_op(decode_ops(chunk), curlee::vm::OpCode::AddFloat))
        {
            fail("expected typed float addition to emit AddFloat");
        }
        const auto res = run_chunk(chunk);
        if (!res.ok ||
            !(res.value == curlee::vm::Value::f64_v(4.0)))
        {
            fail("expected typed float addition to produce 4.0");
        }
    }
}

int main()
{
    check_emitter_float_emit_p2();
    check_emitter_float_emit_p3();
    check_emitter_float_emit_p4();
    std::cout << "compiler_cov7_tests: all passed\n";
    return 0;
}
