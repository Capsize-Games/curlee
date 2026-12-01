// SPDX-License-Identifier: Apache-2.0
// Coverage round 10 for src/compiler/emitter.cpp, citing /tmp/r4/targets.md:
// emit_function (19 uncovered: 446,449,464,479-484,493-495,511-512,
// 521-523,532,541), CallExpr lambda (18: 1961,1966,1970-1972,1975-1976,
// 1981,1983,1987-1988,1993,2028,2033,2043,2051,2058,2086),
// BinaryExpr (10: 1648,1652,1663,1675,1685,1706,1725,1728,1755,1791),
// LetStmt (9: 583,589,592,594,596,598,601,603-604),
// emit_struct_array_field_assign (6), emit_list_array_initializer (6),
// emit_set_field_and_scratch (5), emit_array_initializer (5).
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
static curlee::parser::Program parse_ok(const std::string& src, const char* what,
                                        std::string& keep,
                                        std::vector<curlee::lexer::Token>& toks)
{
    keep = src;
    auto lexed = curlee::lexer::lex(keep);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
        fail(std::string("lex failed on ") + what);
    toks = std::get<std::vector<curlee::lexer::Token>>(std::move(lexed));
    auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
        fail(std::string("parse failed on ") + what);
    return std::get<curlee::parser::Program>(std::move(parsed));
}
static void emit_ok(const std::string& src, const char* what)
{
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok(src, what, keep, toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            curlee::compiler::emit_bytecode(prog)))
        fail(std::string("emit failed on ") + what);
}
static void emit_diag(const std::string& src, const char* what)
{
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok(src, what, keep, toks);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            curlee::compiler::emit_bytecode(prog)))
        fail(std::string("emit must fail on ") + what);
}
static void emit_any(const std::string& src, const char* what)
{
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok(src, what, keep, toks);
    (void)curlee::compiler::emit_bytecode(prog);
}

static void check_functions()
{
    emit_diag("fn main(x: Int) -> Int { return x; }", "main non-cap param");
    emit_any("fn main(c: cap io.stdout) -> Unit { return; }", "main cap");
    emit_any("fn main(a: cap io.stdout, b: cap std.fs) -> Unit { return; }", "main 2 caps");
    emit_ok("struct P { x: Int; }\nfn f(p: P) -> Int { return p.x; }\nfn main() -> Int { return f(P { x: 3 }); }",
        "struct param");
    emit_ok("enum E { A(Int); B; }\nfn f(e: E) -> Int { return 0; }\nfn main() -> Int { return f(E::A(1)); }",
        "enum param");
    emit_ok("fn f(a: U8, b: U16, c: U32, d: U64, e: F32, f: F64, g: Bool) -> Int { return 0; }\n"
        "fn main() -> Int { return 0; }",
        "scalar params");
    emit_ok("fn f(a: &[Int; 2]) -> Int { return a[0]; }\n"
        "fn main() -> Int { let m: [Int; 2] = [1, 2]; return f(&m); }",
        "ref param");
    emit_ok("fn f(a: &mut [Int; 2]) -> Int { return a[0]; }\n"
        "fn main() -> Int { let m: [Int; 2] = [1, 2]; return f(&mut m); }",
        "mut ref param");
    emit_diag("fn f(a: Foo) -> Int { return 0; }\nfn main() -> Int { return 0; }", "unsupported param");
    emit_ok("fn f(a: Int, b: Int, c: Int) -> Int { return a + b + c; }\nfn main() -> Int { return f(1, 2, 3); }",
        "multi param prologue");
    emit_ok("fn main() -> Int { return 1; }", "plain main");
    emit_ok("fn helper() -> Int { return 7; }\nfn main() -> Int { return helper(); }", "no param fn");
}

static void check_arrays_stmts()
{
    emit_ok("fn main() -> Int { let a: [Int; 3] = [1, 2, 3]; return a[0] + a[2]; }", "list init");
    emit_ok("fn main() -> Int { let a: [Int; 3] = [9; 3]; return a[1]; }", "repeat init");
    emit_ok("fn main() -> Int { let a: [U8; 2] = [1; 2]; return a[0]; }", "u8 repeat");
    emit_ok("fn main() -> Int { let a: [Int; 2] = [1 + 2, 3 * 4]; return a[0]; }", "list expr elems");
    emit_diag("fn main() -> Int { let a: [Int; 2] = 5; return 0; }", "array scalar init");
    emit_diag("fn main() -> Int { let a: [Int; 0] = [1; 0]; return 0; }", "zero array");
    emit_ok("struct P { x: Int; y: Int; }\n"
        "fn main() -> Int { let a: [P; 2] = [P { x: 1, y: 2 }; 2]; a[0].x = 9; return a[0].x; }",
        "struct array field assign");
    emit_ok("struct P { x: Int; }\n"
        "fn main() -> Int { let a: [P; 2] = [P { x: 1 }; 2]; a[1] = P { x: 5 }; return a[1].x; }",
        "struct array elem assign");
    emit_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; a[0] = 7; return a[0]; }", "index assign");
    emit_ok("static t: [Int; 2] = [1, 2];\nfn main() -> Int { return t[0]; }", "static array");
    emit_ok("fn main() -> Int { let x: Int = 1; let x: Int = 2; return x; }", "shadow let");
    emit_diag("struct P { x: Int; }\nfn main() -> Int { let p: P = P { z: 1 }; return 0; }", "unknown field");
    emit_diag("struct P { x: Int; y: Int; }\nfn main() -> Int { let p: P = P { x: 1 }; return 0; }", "missing field");
}

static void check_calls_binary()
{
    emit_ok("fn main() -> Int { let a: [Int; 3] = [1, 2, 3]; return len(a); }", "len fixed");
    emit_diag("fn main() -> Int { return len(); }", "len arity 0");
    emit_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; return len(a, a); }", "len arity 2");
    emit_any("fn main() -> Int { let a: [Int; 2] = [1, 2]; return len(a + 1); }", "len nonname");
    emit_any("fn main() -> Int { return __read_line(1); }", "read_line");
    emit_any("fn main() -> Int { return __read_line(1, 2); }", "read_line arity");
    emit_any("fn main() -> Int { return __fs_read_text(1, 2); }", "fs_read");
    emit_any("fn main() -> Int { return __fs_write_text(1, 2, 3); }", "fs_write");
    emit_any("fn main() -> Int { return __tty_clear(1); }", "tty_clear");
    emit_any("fn main() -> Int { return __tty_write_at(1, 2, 3, 4); }", "tty_write_at");
    emit_any("fn main() -> Int { return __tty_flush(1); }", "tty_flush");
    emit_any("fn main() -> Int { return __rng_next_int(1, 2); }", "rng");
    emit_any("fn main() -> Int { return __vec_new_int(1); }", "vec_new");
    emit_any("fn main() -> Int { return __vec_len_int(1); }", "vec_len");
    emit_any("fn main() -> Int { return __vec_push_int(1, 2); }", "vec_push");
    emit_any("fn main() -> Int { return __vec_get_int(1, 2); }", "vec_get");
    emit_any("fn main() -> Int { return __vec_set_int(1, 2, 3); }", "vec_set");
    emit_any("fn main() -> Int { return __vec_new_bool(1); }", "vec_new_bool");
    emit_any("fn main() -> Int { return __vec_len_bool(1); }", "vec_len_bool");
    emit_any("fn main() -> Int { return __vec_push_bool(1, 2); }", "vec_push_bool");
    emit_any("fn main() -> F64 { return f64(1); }", "f64 conv");
    emit_any("fn main() -> F32 { return f32(1); }", "f32 conv");
    emit_diag("fn main() -> F64 { return f64(1, 2); }", "f64 arity");
    emit_ok("fn main() -> Int { return (1 + 2) * 3 - 4 / 2 % 3; }", "arith");
    emit_ok("fn main() -> Int { let a: Int = 6; return (a << 2) | (a >> 1) ^ 3 & 5; }", "bitwise");
    emit_ok("fn main() -> Bool { return 1 < 2 && 3 >= 3 || false; }", "logic");
    emit_ok("fn main() -> Int { let a: Int = -5; return -a + ~a; }", "unary");
    emit_ok("enum M { Some(Int); None; }\n"
        "fn main() -> Int { let m: M = M::Some(1); "
        "if (variant_is(m, M::Some)) { return variant_unwrap(m, M::Some); } return 0; }",
        "variant");
}

static void check_retry()
{
    emit_ok("fn main() -> Int { let a: [Int; 4] = [5; 4]; return len(a); }", "len repeat fixed");
    emit_ok("fn main() -> Int { let a: [Int; 4] = [1, 2, 3, 4]; return len(a); }", "len list fixed");
    emit_any("fn main() -> Int { return __set_new_int(); }", "set_new");
    emit_any("fn main() -> Int { return __set_has_int(1, 2); }", "set_has");
    emit_any("fn main() -> Int { return __set_insert_int(1, 2); }", "set_insert");
    emit_any("enum M { Some(Int); None; }\nfn main() -> Int { let m: M = M::Some(1); return variant_is(m); }",
        "variant arity");
    emit_ok("struct P { x: Int; }\n"
        "fn main() -> Int { let a: [P; 2] = [P { x: 1 }, P { x: 2 }]; a[0].x = 4; return a[0].x + a[1].x; }",
        "struct list field assign");
}

static void check_box_new_error_arms()
{
    // A failing initial value stops emission before the element-type
    // constant is emitted.
    emit_diag("fn main() -> Int {\n"
              "  let b: Box<[U8]> = box_new::<U8>(4, nosuchval);\n"
              "  return 0;\n"
              "}\n",
              "box_new bad initial value");
    // Enough box allocations to overflow the u16 constant index: every
    // box_new emits its element-type name through emit_string_constant.
    std::string src = "fn main() -> Int {\n"
                      "  let b: Box<[U8]> = box_new::<U8>(4, 0);\n";
    for (int i = 0; i < 70000; ++i)
        src += "  b = box_new::<U8>(4, 0);\n";
    src += "  return 0;\n}\n";
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok(src, "box_new constant overflow", keep, toks);
    const auto result = curlee::compiler::emit_bytecode(prog);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            result))
        fail("expected constant index overflow for box_new flood");
    bool overflow = false;
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(result))
        if (d.message.find("constant index overflow") != std::string::npos)
            overflow = true;
    if (!overflow)
        fail("expected a constant index overflow diagnostic");
}

int main()
{
    check_retry();
    check_functions();
    check_arrays_stmts();
    check_calls_binary();
    check_box_new_error_arms();
    std::cout << "compiler_cov10_tests: all passed\n";
    return 0;
}
