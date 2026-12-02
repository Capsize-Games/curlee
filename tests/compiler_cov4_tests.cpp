// SPDX-License-Identifier: Apache-2.0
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
    case OpCode::VecNewT:
    case OpCode::VecLenT:
    case OpCode::VecPushT:
    case OpCode::VecGetT:
    case OpCode::VecSetT:
    case OpCode::OptionSome:
    case OpCode::OptionNone:
    case OpCode::ResultOk:
    case OpCode::ResultErr:
    case OpCode::MapNew:
    case OpCode::MapGet:
    case OpCode::MapSet:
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

// Integer and float lexemes: hex and underscore spellings lower to the
// same constants.
// A leading-zero decimal literal takes the non-hex path through the
// base-dispatch helper.
static void check_emitter_leading_zero_literal()
{
    const auto chunk = emit_ok("fn main() -> Int {\n"
                               "  return 0123;\n"
                               "}\n",
                               "leading-zero literal");
    const auto res = run_chunk(chunk);
    if (!res.ok ||
        !(res.value == curlee::vm::Value::int_v(123)))
    {
        fail("expected leading-zero literal to evaluate to 123");
    }
}

static void check_emitter_int_float_lexemes_p1()
{
        using Diags = std::vector<curlee::diag::Diagnostic>;
        static const char kTruncated[] = "0x";
    const auto hex_chunk = emit_ok("fn main() -> Int {\n"
                                   "  return 0xFF;\n"
                                   "}\n",
                                   "hex literal");
    const auto hex_res = run_chunk(hex_chunk);
    if (!hex_res.ok ||
        !(hex_res.value == curlee::vm::Value::int_v(255)))
    {
        fail("expected hex literal to evaluate to 255");
    }
    const auto upper_chunk = emit_ok("fn main() -> Int {\n"
                                     "  return 0XFF;\n"
                                     "}\n",
                                     "uppercase hex literal");
    const auto upper_res = run_chunk(upper_chunk);
    if (!upper_res.ok ||
        !(upper_res.value == curlee::vm::Value::int_v(255)))
    {
        fail("expected uppercase hex literal to evaluate to 255");
    }
    {
        // A truncated hex prefix parses a leading zero and stops: the
        // lexer never produces it, so rewrite the lexeme by hand.
        auto parsed = parse_program("fn main() -> Int {\n"
                                    "  return 0;\n"
                                    "}\n",
                                    "truncated hex");
        auto& stmt = parsed.program.functions[0].body.stmts[0];
        auto* ret = std::get_if<curlee::parser::ReturnStmt>(&stmt.node);
        if (ret == nullptr || !ret->value.has_value())
        {
            fail("expected a return statement to mutate");
        }
        auto* integer =
            std::get_if<curlee::parser::IntExpr>(&ret->value->node);
        if (integer == nullptr)
        {
            fail("expected an integer literal to mutate");
        }
        integer->lexeme = kTruncated;
        const auto emitted =
            curlee::compiler::emit_bytecode(parsed.program);
        if (!std::holds_alternative<Diags>(emitted))
        {
            fail("expected emission to fail for truncated hex");
        }
    }
}

static void check_emitter_int_float_lexemes_p2()
{
        static const char kTruncated[] = "0x";
    const auto underscore_chunk = emit_ok("fn main() -> Int {\n"
                                          "  return 1_0.5;\n"
                                          "}\n",
                                          "underscored float");
    if (underscore_chunk.code.empty())
    {
        fail("expected underscored float to emit code");
    }
    if (curlee::compiler::emitter_detail::strip_float_underscores("1_0.5") !=
        "10.5")
    {
        fail("expected float underscores to strip");
    }
    if (curlee::compiler::emitter_detail::strip_float_underscores("1.5") !=
        "1.5")
    {
        fail("expected plain floats to pass through");
    }
}

// The shape-based float fallback: with no type information, literals and
// the operators built from them select the float opcode family.
static void check_emitter_float_fallback_p1()
{
        static const char kName[] = "q";
    const auto float_add = emit_ok("fn main() -> Int {\n"
                                   "  return 1.5 + 2;\n"
                                   "}\n",
                                   "float lhs");
    if (!contains_op(decode_ops(float_add), curlee::vm::OpCode::AddFloat))
    {
        fail("expected float lhs to emit AddFloat");
    }
    const auto int_float_add = emit_ok("fn main() -> Int {\n"
                                       "  return 1 + 2.5;\n"
                                       "}\n",
                                       "float rhs");
    if (!contains_op(decode_ops(int_float_add), curlee::vm::OpCode::AddFloat))
    {
        fail("expected float rhs to emit AddFloat");
    }
    const auto neg_add =
        emit_ok("fn main() -> Int {\n"
                "  return -1 + 2;\n"
                "}\n",
                "unary lhs");
    if (!contains_op(decode_ops(neg_add), curlee::vm::OpCode::Add))
    {
        fail("expected unary lhs to emit Add");
    }
    const auto bool_add = emit_ok("fn main() -> Int {\n"
                                  "  return true + 1;\n"
                                  "}\n",
                                  "bool lhs");
    if (!contains_op(decode_ops(bool_add), curlee::vm::OpCode::Add))
    {
        fail("expected bool lhs to emit Add");
    }
    const auto index_add = emit_ok("fn main() -> Int {\n"
                                   "  let a: [Int; 2] = [0; 2];\n"
                                   "  return a[0] + 1;\n"
                                   "}\n",
                                   "index lhs");
    if (!contains_op(decode_ops(index_add), curlee::vm::OpCode::ArrayGet))
    {
        fail("expected index lhs to emit ArrayGet");
    }
    const auto scoped_add = emit_ok("enum E { A; }\n"
                                    "fn main() -> Int {\n"
                                    "  return E::A + 1;\n"
                                    "}\n",
                                    "scoped lhs");
    if (!contains_op(decode_ops(scoped_add), curlee::vm::OpCode::MakeEnum))
    {
        fail("expected scoped lhs to emit MakeEnum");
    }
}

static void check_emitter_float_fallback_p2()
{
        static const char kName[] = "q";
    const auto struct_add = emit_ok("struct P { x: Int; }\n"
                                    "fn main() -> Int {\n"
                                    "  return P{ x: 1 } + 1;\n"
                                    "}\n",
                                    "struct lhs");
    if (!contains_op(decode_ops(struct_add), curlee::vm::OpCode::MakeStruct))
    {
        fail("expected struct lhs to emit MakeStruct");
    }
    // Nested operators recurse through the fallback: a grouped float, a
    // doubly-negated float, and binary trees that are float on the left
    // or on the right each select the float family.
    const auto grouped_neg = emit_ok("fn main() -> Int {\n"
                                     "  return -(1.5);\n"
                                     "}\n",
                                     "grouped float negation");
    if (!contains_op(decode_ops(grouped_neg), curlee::vm::OpCode::NegFloat))
    {
        fail("expected grouped float negation to emit NegFloat");
    }
    const auto double_neg = emit_ok("fn main() -> Int {\n"
                                    "  return -(-(1.5));\n"
                                    "}\n",
                                    "doubly-negated float");
    if (!contains_op(decode_ops(double_neg), curlee::vm::OpCode::NegFloat))
    {
        fail("expected doubly-negated float to emit NegFloat");
    }
    const auto left_tree = emit_ok("fn main() -> Int {\n"
                                   "  return 1 + 2.5 + 3;\n"
                                   "}\n",
                                   "float left subtree");
    if (!contains_op(decode_ops(left_tree), curlee::vm::OpCode::AddFloat))
    {
        fail("expected float left subtree to emit AddFloat");
    }
    const auto right_tree = emit_ok("fn main() -> Int {\n"
                                    "  return 1 + 2 + 2.5;\n"
                                    "}\n",
                                    "float right leaf");
    if (!contains_op(decode_ops(right_tree), curlee::vm::OpCode::AddFloat))
    {
        fail("expected float right leaf to emit AddFloat");
    }
}

int main()
{
    check_emitter_leading_zero_literal();
    check_emitter_int_float_lexemes_p1();
    check_emitter_int_float_lexemes_p2();
    check_emitter_float_fallback_p1();
    check_emitter_float_fallback_p2();
    std::cout << "compiler_cov4_tests: all passed\n";
    return 0;
}
