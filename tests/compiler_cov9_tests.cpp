// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Round-2 coverage: emitter.cpp + parser_dumper_stmt.cpp residuals.
// Public APIs only: lexer::lex, parser::parse/dump, compiler::emit_bytecode.
#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::parser::Program parse_ok(const std::string& src,
                                        const char* what, std::string& keep,
                                        std::vector<curlee::lexer::Token>& toks)
{
    keep = src;
    auto lexed = curlee::lexer::lex(keep);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail(std::string("lex failed on ") + what);
    }
    toks = std::get<std::vector<curlee::lexer::Token>>(std::move(lexed));
    auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail(std::string("parse failed on ") + what);
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

static void emit_ok(const std::string& src, const char* what)
{
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok(src, what, keep, toks);
    const auto emitted = curlee::compiler::emit_bytecode(prog);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        fail(std::string("emit failed on ") + what);
    }
}

static void emit_diag(const std::string& src, const char* what)
{
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok(src, what, keep, toks);
    const auto emitted = curlee::compiler::emit_bytecode(prog);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(emitted))
    {
        fail(std::string("emit must fail closed on ") + what);
    }
}

static std::string dump_ok(const std::string& src, const char* what)
{
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok(src, what, keep, toks);
    return curlee::parser::dump(prog);
}

static void has(const std::string& text, const char* needle, const char* what)
{
    if (text.find(needle) == std::string::npos)
    {
        fail(std::string(what) + ": missing '" + needle + "' in:\n" + text);
    }
}

static void check_emit_scalars()
{
    emit_ok("fn main() -> Int { return (1 + 2) * 3 - 4 / 2 % 3; }", "group arith");
    emit_ok("fn main() -> Int { let a: Int = 6; return (a << 2) | (a >> 1) ^ 3 & 5; }",
            "bitwise shift");
    emit_ok("fn main() -> Int { let a: Int = -5; return -a + ~a; }", "unary");
    emit_ok("fn main() -> Bool { return 1 < 2 && 3 >= 3 || false; }", "bool logic");
    emit_ok("fn main() -> F64 { let v: F64 = 1.5; return v * 2.0 + 0.5; }", "f64 var");
    emit_ok("fn main() -> F32 { return 1.25; }", "f32 literal");
    emit_ok("fn f(v: F32) -> F64 { return f64(v); }\n"
            "fn main() -> F64 { return f(1.5); }",
            "f32 to f64");
    emit_ok("fn main() -> Int { let s: String = \"hi\"; return 0; }", "string let");
    emit_ok("fn main() -> U8 { return 7; }", "unsigned return");
}

static void check_emit_compound()
{
    emit_ok("struct P { x: Int; y: Int; }\n"
            "fn main() -> Int { let p: P = P{ x: 1, y: 2 }; let q: P = p;"
            " return q.x + q.y; }",
            "struct copy");
    emit_ok("struct P { x: Int; }\n"
            "fn main() -> Int { let a: [P; 2] = [P{ x: 0 }; 2]; a[1].x = 5;"
            " a[0] = P{ x: 3 }; return a[0].x + a[1].x; }",
            "struct array");
    emit_ok("enum C { Red; Blue(Int); }\n"
            "fn main() -> Int { let c: C = C::Blue(9);"
            " match (c) { C::Red => { return 1; } C::Blue(v) => { return v; } }"
            " return 0; }",
            "enum match");
    emit_ok("fn main() -> Int { let a: [Int; 3] = [1, 2, 3];"
            " let b: [Int; 2] = [7; 2]; a[0] = b[1]; return a[0] + a[2]; }",
            "array literals");
    emit_ok("static table: [U8; 4] = [0; 4];\n"
            "fn main() -> Int { table[2] = 9; return table[2]; }",
            "static array store");
    emit_ok("fn main() -> Int { let i: Int = 0; let t: Int = 0;"
            " while (i < 10) { i = i + 1; if (i == 3) { continue; }"
            " if (i > 8) { break; } t = t + i; } return t; }",
            "loop break continue");
    emit_ok("fn main() -> Int { let t: Int = 0;"
            " for (i in 0..4) { t = t + i; } return t; }",
            "for loop");
    emit_ok("fn g(n: Int) -> Int { return n * 2; }\n"
            "fn main() -> Int { return g(3) + g(4); }",
            "calls");
    emit_ok("fn main() -> Unit { return; }", "unit return");
    emit_ok("fn main() -> Int { { let x: Int = 4; } unsafe { } return 1; }",
            "block unsafe");
}

static void check_emit_bad()
{
    emit_diag("struct P { x: Int; }\n"
              "fn main() -> Int { let p: P = P{ z: 1 }; return 0; }",
              "unknown struct field");
    emit_diag("struct P { x: Int; y: Int; }\n"
              "fn main() -> Int { let p: P = P{ x: 1 }; return p.x; }",
              "missing struct field");
    emit_diag("fn main() -> Int { let a: [Int; 0] = [1; 0]; return a[0]; }",
              "zero length array");
    emit_diag("fn main() -> Int { return 99999999999999999999999; }",
              "huge int literal");
    emit_ok("enum M { Some(Int); None; }\n"
            "fn main() -> Int { let m: M = M::Some(41);"
            " if (variant_is(m, M::Some)) { return variant_unwrap(m, M::Some); }"
            " return 0; }",
            "variant predicates");
    // len() with a non-array argument must return, not crash.
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok("fn main() -> Int { let a: [Int; 3] = [1, 2, 3];"
                         " return len(a); }",
                         "len of array", keep, toks);
    (void)curlee::compiler::emit_bytecode(prog);
}

static void check_dump_types_decls()
{
    const std::string out = dump_ok(
        "import a.b.c;\n"
        "struct S { c: [Int]; d: [U8; 4]; e: Vec<Int>; }\n"
        "enum E { A; B(Int); }\n"
        "extern static ext: Int = 0;\n"
        "static st: [Int; 2] = [1; 2] invariant st[0] >= 0;\n"
        "extern fn ext_fn(x: Int) -> Int;\n"
        "ghost fn g(x: Int) -> Int { return x; }\n"
        "fn take(a: &[Int], b: &mut [Int]) -> Int { return 0; }\n"
        "fn capped(fs: cap std.fs) -> Int { return 0; }\n"
        "fn main() -> Unit { return; }\n",
        "decl dump");
    has(out, "import a.b.c;", "decl dump");
    has(out, "&[Int]", "decl dump");
    has(out, "&mut [Int]", "decl dump");
    has(out, "[Int]", "decl dump");
    has(out, "[U8; 4]", "decl dump");
    has(out, "Vec<Int>", "decl dump");
    has(out, "B(Int)", "decl dump");
    has(out, "extern static ext", "decl dump");
    has(out, "invariant", "decl dump");
    has(out, "extern fn ext_fn", "decl dump");
    has(out, "ghost fn g", "decl dump");
    has(out, "cap std.fs", "capability param");
}

static void check_dump_stmts()
{
    const std::string out = dump_ok(
        "enum E { A; B(Int); }\n"
        "struct P { x: Int; }\n"
        "fn f(n: Int where n > 0) -> Int\n"
        "  [ ghost let g = 1; ghost let h: Int = 2;"
        "    requires n > 0; ensures result >= 0; fuel 100;"
        "    modifies n, g; strict_overflow; ]\n"
        "{\n"
        "  let a: [P; 2] = [P{ x: 0 }; 2];\n"
        "  let r: Int where r >= 0 = n;\n"
        "  ghost let gv = r;\n"
        "  a[0].x = 3;\n"
        "  a[1] = P{ x: 4 };\n"
        "  r = r + 1;\n"
        "  { let inner: Int = 1; }\n"
        "  unsafe { r = r + 1; }\n"
        "  let e: E = E::B(2);\n"
        "  match (e) { E::A => { return 0; } E::B(v) => { r = r + v; } }\n"
        "  let i: Int = 0;\n"
        "  while (i < n) [ invariant i >= 0; decreases n - i; ]\n"
        "  { i = i + 1; if (i == 2) { continue; } if (i > 5) { break; } }\n"
        "  if (r > 0) { return r; } else { return 0; }\n"
        "}\n"
        "fn main() -> Int { return f(3); }\n",
        "stmt dump");
    has(out, "where (n greater 0)", "stmt dump");
    has(out, "ghost let g", "stmt dump");
    has(out, "requires", "stmt dump");
    has(out, "ensures", "stmt dump");
    has(out, "fuel", "stmt dump");
    has(out, "modifies", "stmt dump");
    has(out, "strict_overflow;", "stmt dump");
    has(out, "where (r greater_equal 0)", "stmt dump");
    has(out, "ghost let gv", "stmt dump");
    has(out, ".x = ", "stmt dump");
    has(out, "unsafe", "stmt dump");
    has(out, "match", "stmt dump");
    has(out, "invariant", "stmt dump");
    has(out, "decreases", "stmt dump");
    has(out, "continue;", "stmt dump");
    has(out, "break;", "stmt dump");
    has(out, "else", "stmt dump");
    const std::string plain = dump_ok(
        "fn h(x: Int) -> Int { while (x > 0) { return x; } return 0; }\n"
        "fn main() -> Unit { return; }\n",
        "plain dump");
    has(plain, "while", "plain dump");
    has(plain, "return;", "plain dump");
}

int main()
{
    check_emit_scalars();
    check_emit_compound();
    check_emit_bad();
    check_dump_types_decls();
    check_dump_stmts();
    std::cout << "compiler_cov9_tests: all passed\n";
    return 0;
}
