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

static void check_emitter_error_propagation_p3()
{
    {
        // `break` exits the loop with the accumulated value.
        const auto chunk = emit_ok("fn main() -> Int {\n"
                                   "  let i: Int = 0;\n"
                                   "  while (true) {\n"
                                   "    i = i + 1;\n"
                                   "    if (i > 2) {\n"
                                   "      break;\n"
                                   "    }\n"
                                   "  }\n"
                                   "  return i;\n"
                                   "}\n",
                                   "while break");
        const auto res = run_chunk(chunk);
        if (!res.ok || !(res.value == curlee::vm::Value::int_v(3)))
        {
            fail("expected while/break to produce 3");
        }
    }
    {
        // `continue` in a `for` loop skips the rest of the body but
        // still advances: 0 + 1 + 3 + 4 == 8.
        const auto chunk = emit_ok("fn main() -> Int {\n"
                                   "  let s: Int = 0;\n"
                                   "  for (i in 0..5) {\n"
                                   "    if (i == 2) {\n"
                                   "      continue;\n"
                                   "    }\n"
                                   "    s = s + i;\n"
                                   "  }\n"
                                   "  return s;\n"
                                   "}\n",
                                   "for continue");
        const auto res = run_chunk(chunk);
        if (!res.ok || !(res.value == curlee::vm::Value::int_v(8)))
        {
            fail("expected for/continue to produce 8");
        }
    }
}

static void check_emitter_len_paths()
{
    expect_emit_fail("fn main() -> Int { return len(); }\n",
                     "len expects exactly one argument",
                     "len wrong arity");
    expect_emit_fail("fn main() -> Int { return len(missing()); }\n",
                     "unknown function 'missing'",
                     "len argument emission failure");

    const auto expect_bad_shape = [](std::string length,
                                     const char* what)
    {
        auto parsed = parse_program(
            "fn main() -> Int {\n"
            "  let values: [Int; 2] = [0; 2];\n"
            "  return len(values);\n"
            "}\n",
            what);
        auto* declaration = std::get_if<curlee::parser::LetStmt>(
            &parsed.program.functions[0].body.stmts[0].node);
        if (declaration == nullptr)
        {
            fail(std::string("could not locate fixed array declaration for ") +
                 what);
        }
        declaration->type.array_len = std::move(length);
        const auto emitted =
            curlee::compiler::emit_bytecode(parsed.program);
        if (!std::holds_alternative<
                std::vector<curlee::diag::Diagnostic>>(emitted))
        {
            fail(std::string("expected malformed fixed shape to fail for ") +
                 what);
        }
        const auto& diagnostics = std::get<
            std::vector<curlee::diag::Diagnostic>>(emitted);
        for (const auto& diagnostic : diagnostics)
        {
            if (diagnostic.message == "fixed array has an invalid length")
            {
                return;
            }
        }
        fail(std::string("missing fixed shape length diagnostic for ") + what);
    };
    expect_bad_shape("not-a-number", "non-numeric fixed shape");
    expect_bad_shape("-1", "negative fixed shape");
}

// Late-function store guards: emission continues past the first
// function-level diagnostic, so the constant-store guards in later
// functions run with diagnostics already present and take their
// silent early-return arms without adding new diagnostics.
static void check_emitter_late_function_guards()
{
    auto parsed = parse_program("fn main() -> Int {\n"
                                "  return nosuch;\n"
                                "}\n"
                                "fn late_repeat() -> Int {\n"
                                "  let a: [Int; 2] = [0; 2];\n"
                                "  return 0;\n"
                                "}\n"
                                "fn late_packed() -> Int {\n"
                                "  let b: [Int; 2] = [1, 2];\n"
                                "  return 0;\n"
                                "}\n"
                                "fn late_elems() -> Int {\n"
                                "  let c: [Int; 2] = [1 + 2, 3];\n"
                                "  return 0;\n"
                                "}\n",
                                "late function guards");
    using Diags = std::vector<curlee::diag::Diagnostic>;
    const auto emitted = curlee::compiler::emit_bytecode(parsed.program);
    if (!std::holds_alternative<Diags>(emitted))
    {
        fail("expected emission to fail for late-guard program");
    }
    const auto& diags = std::get<Diags>(emitted);
    if (diags.size() != 1)
    {
        fail("expected only the main diagnostic for late-guard program");
    }
    if (diags[0].message.find("unknown name 'nosuch'") ==
        std::string::npos)
    {
        fail("expected the main unknown-name diagnostic");
    }
}

// Variant predicates emit and run: `variant_is` reports the tag match,
// `variant_unwrap` yields the payload.
static void check_emitter_variant_emit()
{
    const auto is_chunk = emit_ok("enum E { A(Int); }\n"
                                  "fn main() -> Bool {\n"
                                  "  let e: Int = E::A(1);\n"
                                  "  return variant_is(e, E::A);\n"
                                  "}\n",
                                  "variant_is");
    if (!contains_op(decode_ops(is_chunk), curlee::vm::OpCode::EnumIs))
    {
        fail("expected variant_is to emit EnumIs");
    }
    const auto is_res = run_chunk(is_chunk);
    if (!is_res.ok ||
        !(is_res.value == curlee::vm::Value::bool_v(true)))
    {
        fail("expected variant_is to produce true");
    }
    const auto unwrap_chunk =
        emit_ok("enum E { A(Int); }\n"
                "fn main() -> Int {\n"
                "  let e: Int = E::A(1);\n"
                "  return variant_unwrap(e, E::A);\n"
                "}\n",
                "variant_unwrap");
    if (!contains_op(decode_ops(unwrap_chunk),
                     curlee::vm::OpCode::EnumUnwrap))
    {
        fail("expected variant_unwrap to emit EnumUnwrap");
    }
    const auto unwrap_res = run_chunk(unwrap_chunk);
    if (!unwrap_res.ok ||
        !(unwrap_res.value == curlee::vm::Value::int_v(1)))
    {
        fail("expected variant_unwrap to produce 1");
    }
}

// Float operator emission: every float arithmetic and comparison opcode
// is reachable, conversions run, and type-checked programs select the
// recorded width.
static void check_emitter_float_emit_p1()
{
    const auto sub_chunk = emit_ok("fn main() -> F64 {\n"
                                   "  return 5.5 - 2.5;\n"
                                   "}\n",
                                   "float sub");
    if (!contains_op(decode_ops(sub_chunk), curlee::vm::OpCode::SubFloat))
    {
        fail("expected float subtraction to emit SubFloat");
    }
    const auto sub_res = run_chunk(sub_chunk);
    if (!sub_res.ok ||
        !(sub_res.value == curlee::vm::Value::f64_v(3.0)))
    {
        fail("expected float subtraction to produce 3.0");
    }
    const auto mul_chunk = emit_ok("fn main() -> F64 {\n"
                                   "  return 2.5 * 4.0;\n"
                                   "}\n",
                                   "float mul");
    if (!contains_op(decode_ops(mul_chunk), curlee::vm::OpCode::MulFloat))
    {
        fail("expected float multiplication to emit MulFloat");
    }
    const auto mul_res = run_chunk(mul_chunk);
    if (!mul_res.ok ||
        !(mul_res.value == curlee::vm::Value::f64_v(10.0)))
    {
        fail("expected float multiplication to produce 10.0");
    }
    const auto div_chunk = emit_ok("fn main() -> F64 {\n"
                                   "  return 7.5 / 2.5;\n"
                                   "}\n",
                                   "float div");
    if (!contains_op(decode_ops(div_chunk), curlee::vm::OpCode::DivFloat))
    {
        fail("expected float division to emit DivFloat");
    }
    const auto div_res = run_chunk(div_chunk);
    if (!div_res.ok ||
        !(div_res.value == curlee::vm::Value::f64_v(3.0)))
    {
        fail("expected float division to produce 3.0");
    }
}

int main()
{
    check_emitter_error_propagation_p3();
    check_emitter_len_paths();
    check_emitter_late_function_guards();
    check_emitter_variant_emit();
    check_emitter_float_emit_p1();
    std::cout << "compiler_cov6_tests: all passed\n";
    return 0;
}
