// SPDX-License-Identifier: Apache-2.0
// Coverage round 8 for parser.cpp, targeting the clusters listed in
// /tmp/uncovered/parser.txt: Parser::parse_stmt (L3428, 105 lines),
// Parser::parse_primary (L4774, 51 lines) and Parser::parse_call
// (L4296, 49 lines). Each check cites the line(s) it exercises; the
// isolated gcovr delta is measured with /tmp/measure_parser_cov.py.
#include "parser_test_support.h"

using namespace parser_test_support;

static void expect_ok(const std::string& src, const char* what)
{
    const auto prog = parse_ok(src, what);
    if (curlee::parser::dump(prog).empty())
        fail(std::string("empty dump for ") + what);
}

static void expect_err(const std::string& src, const char* needle,
                       const char* what)
{
    if (!parse_fails_with(src, needle))
        fail(std::string("expected diagnostic for ") + what);
}

// parse_stmt L3432-L3444 (block) and L3446-L3464 (unsafe): happy paths.
static void stmt_block_and_unsafe_ok()
{
    expect_ok("fn main() -> Unit { { let q: Int = 1; } return; }",
              "parse_stmt L3432 block statement");
    expect_ok("fn main() -> Unit { unsafe { let z: Int = 1; } return; }",
              "parse_stmt L3446 unsafe statement");
}

// parse_stmt L3435-L3437 / L3454-L3458: inner block failure propagates.
static void stmt_block_and_unsafe_inner_error()
{
    expect_err("fn main() -> Unit { { let x Int = 1; } }",
               "expected ':' after let name",
               "parse_stmt L3435 block inner error");
    expect_err("fn main() -> Unit { unsafe { let x Int = 1; } }",
               "expected ':' after let name",
               "parse_stmt L3455 unsafe inner error");
}

// parse_stmt L3449-L3451: unsafe without a following block.
// parse_stmt L3530-L3533: ingest initializer itself malformed.
static void stmt_unsafe_no_block_and_bad_ingest()
{
    expect_err("fn main() -> Unit { unsafe return; }",
               "expected '{' after 'unsafe'", "parse_stmt L3449 unsafe");
    expect_err("fn main() -> Int { let x: Int = ingest(123); return x; }",
               "ingest path must be a string literal", "parse_stmt L3530");
    expect_err("fn main() -> Unit { { return (1 + ); } }",
               "expected expression", "parse_stmt L3435 block inner expr");
    // Unterminated inner blocks are the only way parse_block returns a
    // Diagnostic to these branches (it recovers from inner stmt errors).
    expect_err("fn main() -> Unit { { let x: Int = 1;",
               "expected '}' to end block", "parse_stmt L3437 block EOF");
    expect_err("fn main() -> Unit { unsafe { let x: Int = 1;",
               "expected '}' to end block", "parse_stmt L3457 unsafe EOF");
}

// parse_stmt L3467-L3482: ghost let happy (bare and typed forms).
static void stmt_ghost_let_ok()
{
    expect_ok("fn main() -> Unit { ghost let snap = 3; return; }",
              "parse_stmt L3467 ghost let inferred");
    expect_ok("fn main() -> Unit { ghost let s: Int = 4; return; }",
              "parse_stmt L3467 ghost let typed");
}

// parse_stmt L3471-L3474: ghost let failure propagates.
static void stmt_ghost_let_error()
{
    expect_err("fn main() -> Unit { ghost let = 3; }",
               "expected identifier after 'ghost let'",
               "parse_stmt L3471 ghost let error");
}

// parse_stmt L3485-L3561: let-statement error and happy paths.
static void stmt_let_errors()
{
    expect_err("fn main() -> Unit { let : Int = 1; }",
               "expected identifier after 'let'", "parse_stmt L3488");
    expect_err("fn main() -> Unit { let x Int = 1; }",
               "expected ':' after let name", "parse_stmt L3494");
    expect_err("fn main() -> Unit { let x: = 1; }", "expected type",
               "parse_stmt L3500 bad let type");
    expect_err("fn main() -> Unit { let x: Int where = 1; }",
               "expected predicate", "parse_stmt L3508 bad refinement");
    expect_err("fn main() -> Unit { let x: Int 1; }",
               "expected '=' in let statement", "parse_stmt L3518");
    expect_err("fn main() -> Int { let x: Int = ingest(\"a\"); return x; }",
               "ingest is only allowed", "parse_stmt L3528 ingest let");
    expect_err("fn main() -> Unit { let x: Int = ; }",
               "expected expression", "parse_stmt L3540 bad let value");
    expect_err("fn main() -> Unit { let x: Int = 1 return; }",
               "expected ';' after let statement", "parse_stmt L3547");
}

static void stmt_let_ok()
{
    expect_ok("fn main() -> Int { let y: Int where y > 0 = 3; return y; }",
              "parse_stmt L3508 refined let happy");
    expect_ok("fn main() -> Int { let x: Int = 1; return x; }",
              "parse_stmt L3554 let happy");
}

// parse_stmt L3564-L3572: if/for dispatch.
static void stmt_if_for_dispatch()
{
    expect_ok("fn main(v: Int) -> Int { if (v > 0) { return 1; } return 0; }",
              "parse_stmt L3564 if dispatch");
    expect_ok("fn main() -> Int { let r: Int = 0; for (i in 0..3) { r = r + i; } return r; }",
              "parse_stmt L3569 for dispatch");
}

// parse_stmt L3574-L3621: while errors and happy contract form.
static void stmt_while_errors()
{
    expect_err("fn main(v: Int) -> Unit { while v > 0) { return; } }",
               "expected '(' after 'while'", "parse_stmt L3578");
    expect_err("fn main() -> Unit { while (;) { return; } }",
               "expected expression", "parse_stmt L3584 bad while cond");
    expect_err("fn main(v: Int) -> Unit { while (v > 0 { return; } }",
               "expected ')' after while condition", "parse_stmt L3591");
    expect_err("fn main(v: Int) -> Unit { while (v > 0) [ bogus; ] { return; } }",
               "expected 'invariant' or 'decreases'", "parse_stmt L3600");
    expect_err("fn main(v: Int) -> Unit { while (v > 0) return; }",
               "expected '{'", "parse_stmt L3607 while body not block");
}

static void stmt_while_ok()
{
    expect_ok("fn main(v: Int) -> Unit { while (v > 0) [ invariant v >= 0; decreases v; ] { break; } return; }",
              "parse_stmt L3614 while with contract");
    expect_ok("fn main(v: Int) -> Unit { while (v > 0) { v = v - 1; continue; } return; }",
              "parse_stmt L3614 while plain, break/continue L3761");
}

// parse_stmt L3624-L3730: match errors.
static void stmt_match_errors()
{
    expect_err("fn main(v: Int) -> Unit { match v) { } return; }",
               "expected '(' after 'match'", "parse_stmt L3628");
    expect_err("fn main() -> Unit { match (;) { } return; }",
               "expected expression", "parse_stmt L3634 bad match value");
    expect_err("fn main(v: Int) -> Unit { match (v { } return; }",
               "expected ')' after match value", "parse_stmt L3641");
    expect_err("fn main(v: Int) -> Unit { match (v) return; }",
               "expected '{' after match value", "parse_stmt L3647");
    expect_err("fn main(v: Int) -> Unit { match (v) { => { return; } } }",
               "expected match arm pattern", "parse_stmt L3656");
    expect_err("fn main(v: Int) -> Unit { match (v) { E A => { return; } } }",
               "expected '::' in match arm pattern", "parse_stmt L3662");
    expect_err("fn main(v: Int) -> Unit { match (v) { E:: => { return; } } }",
               "expected variant name in match arm pattern",
               "parse_stmt L3668");
    expect_err("fn main(v: Int) -> Unit { match (v) { E::A() => { return; } } }",
               "expected payload binding name in match arm",
               "parse_stmt L3677 payload");
    expect_err("fn main(v: Int) -> Unit { match (v) { E::A(x => { return; } } }",
               "expected ')' after match arm payload binding",
               "parse_stmt L3685");
    expect_err("fn main(v: Int) -> Unit { match (v) { E::A { return; } } }",
               "expected '=>' after match arm pattern", "parse_stmt L3694");
    expect_err("fn main(v: Int) -> Unit { match (v) { E::A = { return; } } }",
               "expected '=>' after match arm pattern", "parse_stmt L3699");
    expect_err("fn main(v: Int) -> Unit { match (v) { E::A => return; } }",
               "expected '{'", "parse_stmt L3705 arm body not block");
    expect_err("enum E { A; } fn main(v: E) -> Unit { match (v) { E::A => { return; }",
               "expected '}' after match arms", "parse_stmt L3721");
}

static void stmt_match_ok()
{
    expect_ok("enum E { A(Int); B; } fn main(v: E) -> Int { match (v) { "
              "E::A(n) => { return n; } E::B => { return 0; } } return 1; }",
              "parse_stmt L3712 match happy both arm kinds");
}

// parse_stmt L3733-L3768: return/break/continue paths.
static void stmt_return_and_loop_control()
{
    expect_ok("fn main() -> Unit { return; }", "parse_stmt L3733 return empty");
    expect_ok("fn main() -> Int { return 42; }", "parse_stmt L3733 return value");
    expect_err("fn main() -> Int { return (1 + ); }", "expected expression",
               "parse_stmt L3739 bad return expr");
    expect_err("fn main() -> Int { return 1 }", "expected ';' after return statement",
               "parse_stmt L3747 return missing semi");
    expect_err("fn main() -> Unit { while (true) { break } return; }",
               "expected ';' after 'break'", "parse_stmt L3761 break no semi");
    expect_err("fn main() -> Unit { while (true) { continue } return; }",
               "expected ';' after 'continue'", "parse_stmt L3766 cont no semi");
}

// parse_stmt L3772-L3910: expression/assignment statement paths.
static void stmt_assign_and_expr_errors()
{
    expect_err("fn main() -> Unit { ; }", "expected expression",
               "parse_stmt L3772 empty statement");
    expect_err("fn main() -> Unit { let a: [Int; 2] = [1, 2]; a[0] = ; }",
               "expected expression", "parse_stmt L3791 index assign rhs");
    expect_err("fn main() -> Unit { let a: [Int; 2] = [1, 2]; a[0] = 5 }",
               "expected ';' after assignment", "parse_stmt L3798 idx semi");
    expect_err("struct P { x: Int; } fn main() -> Unit { let a: [P; 2] = [P { x: 0 }; 2]; a[0].x = ; }",
               "expected expression", "parse_stmt L3835 field assign rhs");
    expect_err("struct P { x: Int; } fn main() -> Unit { let a: [P; 2] = [P { x: 0 }; 2]; a[0].x = 5 }",
               "expected ';' after assignment", "parse_stmt L3843 field semi");
    expect_err("fn main() -> Unit { let x: Int = 1; x = ; }",
               "expected expression", "parse_stmt L3873 assign rhs");
    expect_err("fn main() -> Unit { let x: Int = 1; x = 5 }",
               "expected ';' after assignment", "parse_stmt L3880 assign semi");
    expect_err("fn f(x: Int) -> Int { return x; } fn main() -> Unit { f(1) }",
               "expected ';' after expression", "parse_stmt L3897 expr semi");
}

static void stmt_assign_and_expr_ok()
{
    expect_ok("fn main() -> Unit { let a: [Int; 2] = [1, 2]; a[0] = 5; return; }",
              "parse_stmt L3783 index assign happy");
    expect_ok("struct P { x: Int; } fn main() -> Unit { let a: [P; 2] = [P { x: 0 }; 2]; a[1].x = 5; return; }",
              "parse_stmt L3823 index field assign happy");
    expect_ok("fn main() -> Unit { let x: Int = 1; x = 5; return; }",
              "parse_stmt L3868 plain assign happy");
    expect_ok("fn f(x: Int) -> Int { return x; } fn main() -> Unit { f(1); return; }",
              "parse_stmt L3896 expression statement happy");
}

// parse_call L4308-L4379: member access, phys read/write postfix.
static void call_member_and_phys_postfix()
{
    expect_err("struct P { x: Int; } fn main(p: P) -> Int { return p.; }",
               "expected identifier after '.'", "parse_call L4311");
    expect_err("fn main() -> Int { let fb: Phys<U32> = phys<U32>(4096); return fb.read(1); }",
               "read() expects no arguments", "parse_call L4321");
    expect_ok("fn main() -> Int { let fb: Phys<U32> = phys<U32>(4096); "
              "fb.write(0xFF); let v: U32 = fb.read(); return 0; }",
              "parse_call L4318 read/write hex happy");
    expect_err("fn main() -> Unit { let fb: Phys<U32> = phys<U32>(4096); fb.write(;); }",
               "expected expression", "parse_call L4350 write bad value");
    expect_err("fn main() -> Unit { let fb: Phys<U32> = phys<U32>(4096); fb.write(1; }",
               "expected ')' after write(...)", "parse_call L4357");
    expect_ok("struct P { x: Int; } fn main(p: P) -> Int { return p.x; }",
              "parse_call L4373 member access happy");
}

// parse_call L4387-L4465: index and builtin-call dispatch.
static void call_index_and_builtins()
{
    expect_err("fn main() -> Int { let a: [Int; 2] = [1, 2]; return a[; }",
               "expected expression", "parse_call L4389 bad index");
    expect_err("fn main() -> Int { let a: [Int; 2] = [1, 2]; return a[0; }",
               "expected ']' after array index", "parse_call L4394");
    expect_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; return a[0] + a[1]; }",
              "parse_call L4387 index happy");
    expect_ok("fn main(a: Int) -> Int { let v: U8 = phys_read_u8(a); phys_write_u16(a, v); return a; }",
              "parse_call L4417/L4433 phys read/write builtins");
    expect_ok("fn main() -> Int { let q: [U8; 4] = [0; 4]; return addr_of(q); }",
              "parse_call L4448 addr_of builtin");
    expect_ok("fn main() -> Int { let x: Int = port_inb(123); port_outb(124, x); return x; }",
              "parse_call L4460 port io builtins");
}

// parse_call L4467-L4521: plain calls, ref args, arg errors.
static void call_plain_and_ref_args()
{
    expect_ok("fn f() -> Int { return 1; } "
              "fn g(a: Int, b: Int) -> Int { return a + b; } "
              "fn main() -> Int { return f() + g(1, 2); }",
              "parse_call L4467 plain calls");
    expect_ok("fn take(a: &[Int; 2]) -> Int { return a[0]; } "
              "fn main() -> Int { let q: [Int; 2] = [1, 2]; "
              "return take(&q) + take(&mut q); }",
              "parse_call L4485 ref and mut-ref args");
    expect_err("fn f(x: Int) -> Int { return x; } fn main() -> Int { return f(;); }",
               "expected expression", "parse_call L4493 bad arg");
    expect_err("fn f(x: Int) -> Int { return x; } fn main() -> Int { return f(1; }",
               "expected ')' after arguments", "parse_call L4507");
    expect_err("fn main() -> Int { return ); }", "expected expression",
               "parse_call L4298 callee primary error");
}

// parse_primary L4776-L4826: literal primaries.
static void primary_literals()
{
    expect_ok("fn main() -> Int { let f: Float = 1.5; let h: Int = 0x10; "
              "let s: String = \"hi\"; let b: Bool = true; "
              "let c: Bool = false; return h; }",
              "parse_primary L4788 float/hex/string/bool");
    expect_ok("fn main() -> Int { return 42; }", "parse_primary L4776 int");
}

// parse_primary L4834-L4873: array literals.
static void primary_array_literals()
{
    expect_ok("fn main() -> Int { let a: [Int; 3] = [0; 3]; let b: [Int; 3] = [1, 2, 3]; return a[0] + b[0]; }",
              "parse_primary L4834 repeat and list arrays");
    expect_err("fn main() -> Int { return [; 4]; }", "expected expression",
               "parse_primary L4837 bad array value");
    expect_err("fn main() -> Int { return [1 4]; }",
               "expected ';' after array literal value", "parse_primary L4851");
    expect_err("fn main() -> Int { let a: [Int; 2] = [0; nope]; return a[0]; }",
               "array length must be an integer literal", "parse_primary L4856");
    expect_err("fn main() -> Int { return [0; 4; }",
               "expected ']' after array literal count", "parse_primary L4862");
}

// parse_primary L4876-L4933: names, scoped names, struct literals,
// define/const folding (the define case needs the defines overload).
static void primary_names_and_folding()
{
    expect_ok("enum E { A; B; } fn main() -> Int { let x: Int = E::A; return 0; }",
              "parse_primary L4880 scoped name happy");
    expect_err("fn main() -> Int { return E::; }",
               "expected identifier after '::'", "parse_primary L4882");
    expect_ok("struct P { x: Int; } fn main() -> Int { let p: P = P { x: 1 }; return p.x; }",
              "parse_primary L4893 struct literal dispatch");
    expect_ok("const K: Int = 9; fn main() -> Int { return K; }",
              "parse_primary L4923 const scalar fold");
    expect_ok("fn main(w: Int) -> Int { return w; }",
              "parse_primary L4930 plain name happy");
    // Tokens borrow their lexemes from the source text, so each source
    // must outlive its token vector and the parse that reads it (#393).
    const std::string src = "fn main() -> Int { return W; }";
    const TokenVec toks = lex_ok(src, "define");
    const std::vector<curlee::parser::BuildDefine> defs{{"W", 7}};
    auto parsed = curlee::parser::parse(toks, defs);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
        fail("parse_primary L4907 define fold failed to parse");
    const std::string src2 =
        "fn W(x: Int) -> Int { return x; } fn main() -> Int { return W(3); }";
    const TokenVec toks2 = lex_ok(src2, "define call");
    auto parsed2 = curlee::parser::parse(toks2, defs);
    if (!std::holds_alternative<curlee::parser::Program>(parsed2))
        fail("parse_primary L4907 define followed by '(' must stay a call");
}

// parse_primary L4936-L5003: phys literal and grouped expressions.
// L4969 ('expected ')' after phys address') was the one tracked line
// in this function still uncovered by the existing parser tests.
static void primary_phys_and_group()
{
    expect_ok("fn main() -> Int { let fb: Phys<U32> = phys<U32>(4096); return (1 + 2) * 3; }",
              "parse_primary L4936 phys happy, L4980 group happy");
    expect_err("fn main() -> Int { return phys 4096; }",
               "expected '<' after 'phys'", "parse_primary L4940");
    expect_err("fn main() -> Int { return phys<>(4096); }",
               "expected element type after 'phys<'", "parse_primary L4944");
    expect_err("fn main() -> Int { return phys<U32(4096); }",
               "expected '>' after element type", "parse_primary L4949");
    expect_err("fn main() -> Int { return phys<U32> 4096; }",
               "expected '(' after 'phys<U>'", "parse_primary L4954");
    expect_err("fn main(x: Int) -> Int { return phys<U32>(x); }",
               "phys() expects an integer literal address",
               "parse_primary L4961");
    expect_err("fn main() -> Int { let fb: Phys<U32> = phys<U32>(4096; return 0; }",
               "expected ')' after phys address", "parse_primary L4966/L4969");
    expect_err("fn main() -> Int { return (1 + ); }", "expected expression",
               "parse_primary L4983 bad grouped expr");
    expect_err("fn main() -> Int { return (1 + 2; }",
               "expected ')' after expression", "parse_primary L4990");
    expect_err("fn main() -> Int { return }; }", "expected expression",
               "parse_primary L5003 expected expression");
}

// Bonus lines reached through parse_stmt -> parse_expr: the success
// tails of parse_bit_xor (L4000-L4010) and parse_shift (L4170-L4180)
// were uncovered by the existing parser tests in isolation.
static void expr_bit_xor_and_shift_tails()
{
    expect_ok("fn main(a: Int, b: Int) -> Int { return a ^ b; }",
              "parse_bit_xor L4000 success tail via parse_stmt");
    expect_ok("fn main(a: Int) -> Int { return (a << 2) + (a >> 1); }",
              "parse_shift L4170 success tail via parse_stmt");
}

int main()
{
    stmt_block_and_unsafe_ok();
    stmt_block_and_unsafe_inner_error();
    stmt_unsafe_no_block_and_bad_ingest();
    stmt_ghost_let_ok();
    stmt_ghost_let_error();
    stmt_let_errors();
    stmt_let_ok();
    stmt_if_for_dispatch();
    stmt_while_errors();
    stmt_while_ok();
    stmt_match_errors();
    stmt_match_ok();
    stmt_return_and_loop_control();
    stmt_assign_and_expr_errors();
    stmt_assign_and_expr_ok();
    call_member_and_phys_postfix();
    call_index_and_builtins();
    call_plain_and_ref_args();
    primary_literals();
    primary_array_literals();
    primary_names_and_folding();
    primary_phys_and_group();
    expr_bit_xor_and_shift_tails();
    std::cout << "parser_cov8_tests: all passed\n";
    return 0;
}
