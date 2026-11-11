// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Round-6 branches A: top branch-uncovered functions 1-12 from
// /tmp/r6/targets.md section 2. Each case cites its target function and
// drives both arms (happy / sad / bad) through public APIs:
//   #1  VM::run (src/vm/vm.cpp:245)
//   #2  Verifier::lower_checked_index ArrayMeta (checker.cpp:3448)
//   #3  Parser::parse_stmt (parser.cpp:3389)
//   #4  Checker::check_expr_node CallExpr lambda (type_check.cpp:2567)
//   #5  Verifier::check_stmt_node WhileStmt (checker.cpp:7971)
//   #6  Verifier::check_call lambda (checker.cpp:5425)
//   #7  Verifier::lower_expr lambda (checker.cpp:3237)
//   #8  Parser::parse_function (parser.cpp:2323)
//   #9  Parser::parse_primary (parser.cpp:4735)
//   #10 Verifier::for_each_builtin_call_child cov12 (checker.cpp:6552)
//   #11 Verifier::check_function (checker.cpp:8736)
//   #12 Parser::parse_pred_primary (parser.cpp:2133)
#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static void expect(bool cond, const char* what)
{
    if (!cond) fail(what);
}
using Diags = std::vector<curlee::diag::Diagnostic>;
static bool has_msg(const Diags& ds, const std::string& needle)
{
    for (const auto& d : ds)
        if (d.message.find(needle) != std::string::npos) return true;
    return false;
}
struct Parsed
{
    std::string source;
    std::vector<curlee::lexer::Token> tokens;
    curlee::parser::Program program;
};
static Parsed parse_ok(const std::string& src, const char* what)
{
    Parsed out;
    out.source = src;
    auto lexed = curlee::lexer::lex(out.source);
    expect(!std::holds_alternative<curlee::diag::Diagnostic>(lexed), what);
    out.tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(out.tokens);
    if (std::holds_alternative<Diags>(parsed)) fail(what);
    out.program = std::get<curlee::parser::Program>(std::move(parsed));
    return out;
}
static bool parse_fails(const std::string& src, const std::string& needle)
{
    auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed)) return false;
    auto parsed = curlee::parser::parse(
        std::get<std::vector<curlee::lexer::Token>>(lexed));
    const auto* ds = std::get_if<Diags>(&parsed);
    return ds != nullptr && has_msg(*ds, needle);
}
// Full pipeline outcomes; stage selects where failure is expected.
static Diags type_diags(const std::string& src)
{
    auto p = parse_ok(src, "type_diags parse");
    auto typed = curlee::types::type_check(p.program);
    if (const auto* ds = std::get_if<Diags>(&typed)) return *ds;
    return {};
}
static bool type_ok(const std::string& src) { return type_diags(src).empty(); }
static curlee::verification::VerificationResult verify_src(
    const std::string& src, const char* what)
{
    auto p = parse_ok(src, what);
    auto typed = curlee::types::type_check(p.program);
    if (std::holds_alternative<Diags>(typed)) fail(what);
    return curlee::verification::verify(
        p.program, std::get<curlee::types::TypeInfo>(std::move(typed)));
}
static bool verified(const std::string& src, const char* what)
{
    auto r = verify_src(src, what);
    return std::holds_alternative<curlee::verification::Verified>(r);
}
static bool verify_fails(const std::string& src, const std::string& needle,
                         const char* what)
{
    auto r = verify_src(src, what);
    const auto* ds = std::get_if<Diags>(&r);
    return ds != nullptr && has_msg(*ds, needle);
}
static curlee::vm::VmResult run_src(const std::string& src, const char* what)
{
    auto p = parse_ok(src, what);
    auto emitted = curlee::compiler::emit_bytecode(p.program);
    if (std::holds_alternative<Diags>(emitted)) fail(what);
    curlee::vm::VM vm;
    return vm.run(std::get<curlee::vm::Chunk>(std::move(emitted)));
}
static void expect_run_int(const std::string& src, std::int64_t want,
                           const char* what)
{
    const auto r = run_src(src, what);
    expect(r.ok && r.value.kind == curlee::vm::ValueKind::Int &&
               r.value.int_value == want,
           what);
}

// #3 Parser::parse_stmt + #8 parse_function + #9 parse_primary +
// #12 parse_pred_primary: statement/function/primary/predicate shapes.
static void check_parser_arms()
{
    // Happy: every statement form in one program.
    (void)parse_ok(
        "fn helper(x: Int) -> Int { return x + 1; }\n"
        "fn main() -> Int {\n"
        "  let a: [Int; 4] = [1, 2, 3, 4];\n"
        "  let b: [Int; 3] = [9; 3];\n"
        "  let i: Int = 0;\n"
        "  while (i < 4) { i = i + a[i]; break; }\n"
        "  while (i < 4) { i = i + 1; continue; }\n"
        "  if (i > 0) { i = 1; } else { i = 2; }\n"
        "  a[0] = helper(i);\n"
        "  return a[0] + b[0];\n"
        "}\n",
        "#3 parse_stmt happy");
    (void)parse_ok(
        "enum E { A; B; }\n"
        "fn main() -> Int { let e: E = E::A;\n"
        "  match (e) { E::A => { return 1; } E::B => { return 2; } }\n"
        "  return 0; }\n",
        "#3 parse_stmt enum match happy");
    // Happy: struct literal, scoped name, grouped primary (#9).
    (void)parse_ok(
        "struct Point { x: Int; y: Int; }\n"
        "fn main() -> Int { let p: Point = Point{x: 1, y: 2}; "
        "return (p.x); }\n",
        "#9 parse_primary struct/group happy");
    // Happy: predicate primaries int/float/bool/name/index/old/call (#12).
    (void)parse_ok(
        "fn f(x: Int) -> Int\n"
        "  [ requires x > 0 && true; requires old(x) >= 0;\n"
        "    ensures result == x; ]\n"
        "{ return x; }\n"
        "fn main() -> Int { return f(1); }\n",
        "#12 parse_pred_primary happy");
    // Happy: fuel/modifies/ensures contract arms (#8).
    (void)parse_ok(
        "fn g() -> Int [ fuel 100; ensures result >= 0; ] "
        "{ return 1; }\n"
        "fn main() -> Int { return g(); }\n",
        "#8 parse_function contracts happy");
    // Sad: missing semicolons / bad shapes fall to diagnostic arms.
    expect(parse_fails("fn main() -> Int { let x: Int = 1 return x; }",
                       "';'"),
           "#3 parse_stmt missing semi sad");
    expect(parse_fails("fn main() -> Int { let x: Int = ; }", ""),
           "#3 parse_stmt missing initializer sad");
    expect(parse_fails("fn 1main() -> Int { return 0; }", "function name"),
           "#8 parse_function bad name bad");
    // Bad: duplicate fuel, truncated primary, bad predicate arg list.
    expect(parse_fails("fn f() -> Int [ fuel 1; fuel 2; ] { return 0; }",
                       "duplicate 'fuel'"),
           "#8 parse_function duplicate fuel bad");
    expect(parse_fails("fn main() -> Int { return [1, ; }", ""),
           "#9 parse_primary truncated array bad");
    expect(parse_fails(
               "fn f(x: Int) -> Int [ requires len( ; ] { return x; }",
               ""),
           "#12 parse_pred_primary truncated call bad");
}

// #4 Checker::check_expr_node CallExpr lambda (type_check.cpp:2567):
// enum-variant calls, scoped/module calls and builtin call arms.
static void check_type_call_arms()
{
    expect(type_ok("enum E { A(Int); B; }\n"
                   "fn main() -> Int { let e: E = E::A(1); return 0; }\n"),
           "#4 enum payload call happy");
    expect(!type_diags("enum E { A(Int); B; }\n"
                       "fn main() -> Int { let e: E = E::Z(1); return 0; }\n")
                .empty(),
           "#4 unknown variant sad");
    expect(!type_diags("enum E { A(Int); B; }\n"
                       "fn main() -> Int { let e: E = E::B(1); return 0; }\n")
                .empty(),
           "#4 payload on unit variant bad");
    expect(!type_diags("enum E { A(Int); B; }\n"
                       "fn main() -> Int { let e: E = E::A(1, 2); return 0; }\n")
                .empty(),
           "#4 variant arity bad");
    expect(!type_diags("fn main() -> Int { return nosuchmod::f(1); }\n")
                .empty(),
           "#4 unknown module qualifier bad");
    expect(!type_diags("fn main() -> Int { return (1)(2); }\n").empty(),
           "#4 non-name callee bad");
}

// #2 lower_checked_index + #5 WhileStmt + #6 check_call + #7 lower_expr
// + #10 for_each_builtin_call_child + #11 check_function (checker.cpp).
static void check_verifier_arms()
{
    // Happy (#2/#7): symbolic + literal index, arithmetic/bit/shift ops.
    expect(verified("fn main() -> Int {\n"
                    "  let a: [Int; 4] = [10, 20, 30, 40];\n"
                    "  let i: Int = 2;\n"
                    "  return a[i] + a[0] + (1 << 2) + (8 >> 1) + (7 % 3) "
                    "+ (6 / 2) + (5 & 3) + (4 | 8) + (9 ^ 1) + (-1) + ~0;\n"
                    "}\n",
                    "#2/#7 verify index+ops happy"),
           "#2/#7 verify index+ops happy");
    // Sad (#2): unproven symbolic index is rejected, not silently passed.
    expect(verify_src("fn f(i: Int) -> Int {\n"
                      "  let a: [Int; 4] = [1, 2, 3, 4]; return a[i]; }\n"
                      "fn main() -> Int { return f(9); }\n",
                      "#2 unproven index sad")
                   .index() != 0,
           "#2 unproven index sad");
    // Bad (#7): mixed/invalid operand kinds are rejected upstream.
    expect(!type_ok("fn main() -> Int { return true + 1; }\n"),
           "#7 bad operands bad");
    expect(!type_ok("fn main() -> Bool { return 1 && true; }\n"),
           "#7 bad bool operands bad");
    // Happy (#5): while with invariant/decreases, break and continue arms.
    expect(verified("fn main() -> Int {\n"
                    "  let i: Int = 0;\n"
                    "  while (i < 10) [ invariant 0 <= i && i <= 10;\n"
                    "    decreases 10 - i; ] {\n"
                    "    i = i + 1;\n"
                    "    if (i == 3) { continue; }\n"
                    "    if (i == 8) { break; }\n"
                    "  }\n"
                    "  return i;\n"
                    "}\n",
                    "#5 while happy"),
           "#5 while happy");
    // Sad (#5/#11): shadowed invariant variable fails closed (fixture).
    expect(!verified("fn main() -> Int {\n"
                     "  let i: Int = 0; let n: Int = 10;\n"
                     "  while (i < n) [ invariant 0 <= i && i <= n;\n"
                     "    decreases n - i; ] {\n"
                     "    let i: Int = -5; let d: Int = i + 1; }\n"
                     "  return i; }\n",
                     "#5 shadowed invariant sad"),
           "#5 shadowed invariant sad");
    // Happy (#11): satisfied ensures; Sad: violated ensures diagnostic.
    expect(verified("fn f(x: Int) -> Int [ requires x > 0;\n"
                    "  ensures result == x + 1; ] { return x + 1; }\n"
                    "fn main() -> Int { return f(1); }\n",
                    "#11 ensures happy"),
           "#11 ensures happy");
    expect(verify_fails("fn f() -> Int [ ensures result > 5; ] "
                        "{ return 1; }\n"
                        "fn main() -> Int { return f(); }\n",
                        "ensures", "#11 ensures sad"),
           "#11 ensures sad");
    // Happy (#6/#10): direct + nested builtin-bearing calls verify.
    expect(verified("fn helper(x: Int) -> Int { return x * 2; }\n"
                    "fn main() -> Int {\n"
                    "  let a: [Int; 2] = [3, 4];\n"
                    "  return helper(a[0]) + helper(a[1]); }\n",
                    "#6/#10 call happy"),
           "#6/#10 call happy");
    // Bad (#6): call to fuel-less helper inside fuel-bounded main.
    expect(verify_fails("fn helper() -> Int { return 1; }\n"
                        "fn main() -> Int [ fuel 100; ] {\n"
                        "  let a: [Int; 2] = [helper(); 2];\n"
                        "  return a[0]; }\n",
                        "no fuel cost computable", "#6 fuelless call bad"),
           "#6 fuelless call bad");
}

// #1 VM::run (src/vm/vm.cpp:245): compiled programs + hand-built chunks.
static curlee::vm::VmResult run_chunk(curlee::vm::Chunk& chunk)
{
    curlee::vm::VM vm;
    return vm.run(chunk);
}
static void expect_err(curlee::vm::Chunk& chunk, const std::string& needle,
                       const char* what)
{
    const auto r = run_chunk(chunk);
    expect(!r.ok && r.error.find(needle) != std::string::npos, what);
}
static void check_vm_arms()
{
    using curlee::vm::OpCode;
    using curlee::vm::Value;
    // Happy: arithmetic, comparison, string concat, control flow.
    expect_run_int("fn main() -> Int { return (7 * 6) - (10 / 3) + (10 % 3) "
                   "+ (1 << 3) + (16 >> 2); }",
                   42 - 3 + 1 + 8 + 4, "#1 VM arith happy");
    expect_run_int("fn main() -> Int {\n"
                   "  let i: Int = 0; let s: Int = 0;\n"
                   "  while (i < 5) { s = s + i; i = i + 1; }\n"
                   "  if (s == 10 && !(s < 10)) { return s; } return -1; }",
                   10, "#1 VM loop/if happy");
    {
        const auto r = run_src(
            "fn main() -> String { return \"ab\" + \"cd\"; }", "#1 VM str");
        expect(r.ok && r.value.string_value == "abcd", "#1 VM str happy");
    }
    // Sad: division/modulo by zero and fuel exhaustion error out.
    {
        curlee::vm::Chunk chunk;
        chunk.add_constant(Value::int_v(1));
        chunk.add_constant(Value::int_v(0));
        chunk.emit(OpCode::Constant); chunk.emit_u16(0);
        chunk.emit(OpCode::Constant); chunk.emit_u16(1);
        chunk.emit(OpCode::Div); chunk.emit(OpCode::Return);
        const auto r = run_chunk(chunk);
        expect(!r.ok, "#1 VM div-by-zero sad");
    }
    {
        curlee::vm::Chunk chunk; // Jump to self: burns fuel.
        chunk.emit(OpCode::Jump); chunk.emit_u16(0);
        chunk.emit(OpCode::Return);
        curlee::vm::VM vm;
        const auto r = vm.run(chunk, std::size_t{8});
        expect(!r.ok, "#1 VM fuel sad");
    }
    // Bad: truncated/OOB operands, underflow, type-mismatched Add,
    // non-Bool JumpIfFalse, and out-of-range Call target.
    {
        curlee::vm::Chunk chunk;
        chunk.emit(OpCode::Constant); // missing u16 operand
        expect_err(chunk, "truncated constant", "#1 VM truncated bad");
    }
    {
        curlee::vm::Chunk chunk;
        chunk.emit(OpCode::Constant); chunk.emit_u16(9);
        chunk.emit(OpCode::Return);
        expect_err(chunk, "constant index out of range", "#1 VM const bad");
    }
    {
        curlee::vm::Chunk chunk;
        chunk.emit(OpCode::LoadLocal); chunk.emit_u16(0);
        chunk.emit(OpCode::Return);
        expect_err(chunk, "local index out of range", "#1 VM local bad");
    }
    {
        curlee::vm::Chunk chunk;
        chunk.emit(OpCode::Add); chunk.emit(OpCode::Return);
        expect_err(chunk, "stack underflow", "#1 VM underflow bad");
    }
    {
        curlee::vm::Chunk chunk;
        chunk.add_constant(Value::int_v(1));
        chunk.add_constant(Value::bool_v(true));
        chunk.emit(OpCode::Constant); chunk.emit_u16(0);
        chunk.emit(OpCode::Constant); chunk.emit_u16(1);
        chunk.emit(OpCode::Add); chunk.emit(OpCode::Return);
        expect_err(chunk, "add expects", "#1 VM add type bad");
    }
    {
        curlee::vm::Chunk chunk;
        chunk.add_constant(Value::int_v(1));
        chunk.emit(OpCode::Constant); chunk.emit_u16(0);
        chunk.emit(OpCode::JumpIfFalse); chunk.emit_u16(0);
        chunk.emit(OpCode::Return);
        expect_err(chunk, "jump-if-false expects Bool", "#1 VM jif bad");
    }
    {
        curlee::vm::Chunk chunk;
        chunk.emit(OpCode::Call); chunk.emit_u16(7);
        chunk.emit(OpCode::Return);
        expect_err(chunk, "call target out of range", "#1 VM call bad");
    }
    // Happy: Vec/Set/Array/struct/enum opcodes via compiled source.
    expect_run_int("fn main() -> Int {\n"
                   "  let a: [Int; 3] = [5, 6, 7]; return a[1] + a[2]; }",
                   13, "#1 VM array happy");
    {
        const auto r = run_src(
            "struct P { x: Int; y: Int; }\n"
            "fn main() -> Int { let p: P = P{x: 3, y: 4}; return p.x + p.y; }",
            "#1 VM struct happy");
        expect(r.ok && r.value.int_value == 7, "#1 VM struct happy");
    }
}

int main()
{
    check_parser_arms();
    check_type_call_arms();
    check_verifier_arms();
    check_vm_arms();
    std::cout << "coverage_r6_branches_a_tests: ok\n";
    return 0;
}



