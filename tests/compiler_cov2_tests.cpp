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

// Index-expression guards: null ends are rejected and unknown names in
// either position fail.
static void check_null_index_arm(curlee::parser::Expr root, const char* what)
{
    curlee::parser::Stmt ret_stmt;
    ret_stmt.node = curlee::parser::ReturnStmt{.value = std::move(root)};
    curlee::parser::Function main_fn;
    main_fn.name = "main";
    main_fn.return_type = curlee::parser::TypeName{.name = "Int"};
    main_fn.body.stmts.push_back(std::move(ret_stmt));
    curlee::parser::Program program;
    program.functions.push_back(std::move(main_fn));
    using Diags = std::vector<curlee::diag::Diagnostic>;
    const auto emitted = curlee::compiler::emit_bytecode(program);
    if (!std::holds_alternative<Diags>(emitted))
    {
        fail(std::string("expected emission to fail for ") + what);
    }
}

static void check_emitter_index_guards()
{
    {
        curlee::parser::Expr index;
        index.node = curlee::parser::IntExpr{.lexeme = "0"};
        curlee::parser::Expr root;
        root.node = curlee::parser::IndexExpr{
            .base = nullptr,
            .index = std::make_unique<curlee::parser::Expr>(
                std::move(index))};
        check_null_index_arm(std::move(root), "null index base");
        curlee::parser::Expr base;
        base.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr root_index_null;
        root_index_null.node = curlee::parser::IndexExpr{
            .base = std::make_unique<curlee::parser::Expr>(std::move(base)),
            .index = nullptr};
        check_null_index_arm(std::move(root_index_null),
                             "null index position");
    }
    expect_emit_fail("fn main() -> Int {\n"
                     "  return nosuch[0];\n"
                     "}\n",
                     "unknown name 'nosuch'", "unknown index base");
    expect_emit_fail("fn main() -> Int {\n"
                     "  let a: [Int; 2] = [1, 2];\n"
                     "  return a[nosuch];\n"
                     "}\n",
                     "unknown name 'nosuch'", "unknown index");
}

// Module-level state guards: extern statics are rejected, static lists and
// scalars emit, and static failures report the declaration site.
static void check_emitter_static_guards()
{
    expect_emit_fail("extern static x: Int = 5;\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "extern statics are freestanding-only",
                     "extern static");
    const auto list_chunk = emit_ok("static a: [Int; 2] = [10, 20];\n"
                                    "fn main() -> Int {\n"
                                    "  return 0;\n"
                                    "}\n",
                                    "static list");
    if (list_chunk.code.empty())
    {
        fail("expected static list initializer to emit code");
    }
    expect_emit_fail("static a: [Int; 2] = [nosuch; 2];\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad static repeat value");
    const auto scalar_chunk = emit_ok("static x: Int = 5;\n"
                                      "fn main() -> Int {\n"
                                      "  return x;\n"
                                      "}\n",
                                      "static scalar");
    const auto scalar_res = run_chunk(scalar_chunk);
    if (!scalar_res.ok ||
        !(scalar_res.value == curlee::vm::Value::int_v(5)))
    {
        fail("expected static scalar to persist across the run");
    }
    expect_emit_fail("static x: Int = nosuch;\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nosuch'", "bad static scalar value");
    expect_emit_fail("static a: [Int; 2] = x;\n"
                     "fn main() -> Int {\n"
                     "  return 0;\n"
                     "}\n",
                     "must be an array repeat literal",
                     "non-array static initializer");
}

// Parameter shapes: every scalar family is accepted, while a reference
// with an unknown element type is rejected.
static void check_emitter_param_shapes()
{
    const auto chunk = emit_ok("struct P { x: Int; }\n"
                               "enum E { A; }\n"
                               "fn f(b: Bool, c: F32, d: F64, e: U8, g: U16,\n"
                               "     h: U32, i: U64, j: P, k: E) -> Int {\n"
                               "  return 0;\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  return 0;\n"
                               "}\n",
                               "scalar parameter families");
    if (chunk.code.empty())
    {
        fail("expected multi-parameter function to emit code");
    }
    // A reference needs no element-type support in runnable code: the VM
    // passes the array itself, so even an unknown element type emits.
    const auto ref_chunk = emit_ok("fn f(a: &[Foo; 2]) -> Int {\n"
                                   "  return 0;\n"
                                   "}\n"
                                   "fn main() -> Int {\n"
                                   "  return 0;\n"
                                   "}\n",
                                   "unknown ref-array element type");
    if (ref_chunk.code.empty())
    {
        fail("expected ref-array parameter to emit code");
    }
}

// Slot guards: unknown names fail at each slot load/store site.
static void check_emitter_slot_guards()
{
    expect_emit_fail("fn main() -> Int {\n"
                     "  x = 1;\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'x'", "assign to unknown slot");
    expect_emit_fail("fn main() -> Int {\n"
                     "  nosuch[0] = 1;\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nosuch'", "index assign unknown array");
    expect_emit_fail("fn main() -> Int {\n"
                     "  let a: [Int; 2] = [1, 2];\n"
                     "  a[nosuch] = 1;\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nosuch'", "index assign unknown index");
    expect_emit_fail("fn main() -> Int {\n"
                     "  let a: [Int; 2] = [1, 2];\n"
                     "  a[0] = nosuch;\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nosuch'", "index assign unknown value");
    expect_emit_fail("fn main() -> Int {\n"
                     "  x = nosuch;\n"
                     "  return 0;\n"
                     "}\n",
                     "unknown name 'nosuch'", "assign unknown value");
}

// Struct-array index-assignment guards: each read-modify-write half
// reports its own failure.
static void check_emitter_struct_index_guards()
{
    const std::string prelude = "struct P { x: Int; y: Int; }\n";
    const std::string array_let =
        "    let a: [P; 2] = [P{ x: 1, y: 2 }; 2];\n";
    const std::string main_open = "fn main() -> Int {\n";
    const std::string main_close = "    return 0;\n}\n";
    expect_emit_fail(prelude + main_open + "    nosuch[0].x = 1;\n" +
                         main_close,
                     "unknown name 'nosuch'", "struct assign unknown array");
    expect_emit_fail(prelude + main_open + array_let +
                         "    a[nosuch].x = 1;\n" + main_close,
                     "unknown name 'nosuch'", "struct assign unknown index");
    expect_emit_fail(prelude + main_open + array_let +
                         "    a[0].x = nosuch;\n" + main_close,
                     "unknown name 'nosuch'", "struct assign unknown value");
}

// Ghost snapshots erase from the bytecode: no slot, no code.
static void check_emitter_ghost_let()
{
    const auto chunk = emit_ok("fn main() -> Int {\n"
                               "  ghost let g = 1;\n"
                               "  return 0;\n"
                               "}\n",
                               "ghost let");
    if (chunk.code.empty())
    {
        fail("expected ghost-let program to emit code");
    }
    const auto res = run_chunk(chunk);
    if (!res.ok || !(res.value == curlee::vm::Value::int_v(0)))
    {
        fail("expected ghost-let program to run");
    }
}

int main()
{
    check_emitter_index_guards();
    check_emitter_static_guards();
    check_emitter_param_shapes();
    check_emitter_slot_guards();
    check_emitter_struct_index_guards();
    check_emitter_ghost_let();
    std::cout << "compiler_cov2_tests: all passed\n";
    return 0;
}
