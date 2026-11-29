// SPDX-License-Identifier: Apache-2.0
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <variant>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

using TokenVec = std::vector<curlee::lexer::Token>;

// Lex `src` (the tokens view into it) or fail the test naming `what`.
static TokenVec lex_ok(const std::string& src, const char* what)
{
    auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<TokenVec>(lexed))
    {
        fail(std::string("lex failed on ") + what);
    }
    return std::get<TokenVec>(std::move(lexed));
}

// Lex and parse `src` (the AST views into it) or fail naming `what`.
static curlee::parser::Program parse_ok(const std::string& src,
                                        const char* what)
{
    const TokenVec toks = lex_ok(src, what);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed on ") + what);
    }
    return std::move(std::get<curlee::parser::Program>(parsed));
}

// Contract forms: ghost and extern functions carry contracts, fuel and
// ghost-let-only clauses dump, and a full clause set round-trips.
static void check_function_contract_forms_p1()
{
    const std::string ghost_src = "ghost fn g(x: Int) -> Int "
                                      "[ requires x >= 0; ] {\n"
                                      "  return x;\n"
                                      "}\n"
                                      "fn main() -> Unit {\n"
                                      "}\n";
    const std::string ext_src = "static s: Int = 0;\n"
                                    "extern fn e(x: Int) -> Int "
                                    "[ requires x >= 0; ensures result >= 0; "
                                    "ghost let h = x; fuel 10; modifies s; "
                                    "];\n"
                                    "fn main() -> Unit {\n"
                                    "}\n";
    const std::string full_src = "static s: Int = 0;\n"
                                     "fn f(x: Int) -> Int "
                                     "[ ghost let h = x; ghost let h2: Int = "
                                     "x; "
                                     "requires x >= 0; ensures result >= 0; "
                                     "fuel 10; modifies s; ] {\n"
                                     "  return x;\n"
                                     "}\n"
                                     "fn main() -> Unit {\n"
                                     "}\n";
    const auto ghost = parse_ok(ghost_src, "ghost function");
    if (curlee::parser::dump(ghost).find("ghost fn g(x: Int)") ==
        std::string::npos)
    {
        fail("dump missing the ghost function header");
    }
    const auto ext = parse_ok(ext_src, "extern function with a contract");
    const std::string ext_dumped = curlee::parser::dump(ext);
    if (ext_dumped.find("extern fn e(x: Int)") == std::string::npos ||
        ext_dumped.find("ghost let h = x;") == std::string::npos ||
        ext_dumped.find("fuel 10;") == std::string::npos ||
        ext_dumped.find("modifies s;") == std::string::npos)
    {
        fail("dump missing the extern contract");
    }
    const auto full = parse_ok(full_src, "full contract block");
    const std::string full_dumped = curlee::parser::dump(full);
    if (full_dumped.find("ghost let h = x;") == std::string::npos ||
        full_dumped.find("ghost let h2: Int = x;") == std::string::npos ||
        full_dumped.find("fuel 10;") == std::string::npos ||
        full_dumped.find("modifies s;") == std::string::npos)
    {
        fail("dump missing the full contract block");
    }
}

static void check_function_contract_forms_p2()
{
    const std::string lean_src = "fn k() -> Int [ ghost let g = 1; ] {\n"
                                   "  return g;\n"
                                   "}\n"
                                   "fn main() -> Unit {\n"
                                   "}\n";
    const std::string only_mod_src = "static s: Int = 0;\n"
                                     "fn m() -> Unit [ modifies s; ] {\n"
                                     "  s = 1;\n"
                                     "}\n"
                                     "fn main() -> Unit {\n"
                                     "}\n";
    const std::string req_ghost_src =
        "fn q(x: Int) -> Int [ requires x >= 0; ghost let h = x; ] {\n"
        "  return x;\n"
        "}\n"
        "fn main() -> Unit {\n"
        "}\n";
    const auto lean = parse_ok(lean_src, "ghost-let-only contract");
    if (curlee::parser::dump(lean).find("ghost let g = 1;") ==
        std::string::npos)
    {
        fail("dump missing the lone contract ghost let");
    }
    const auto only_mod = parse_ok(only_mod_src, "modifies-only contract");
    if (curlee::parser::dump(only_mod).find("modifies s;") ==
        std::string::npos)
    {
        fail("dump missing the lone modifies clause");
    }
    const auto req_ghost = parse_ok(req_ghost_src, "requires plus ghost let");
    if (curlee::parser::dump(req_ghost).find("ghost let h = x;") ==
        std::string::npos)
    {
        fail("dump missing the requires-plus-ghost-let clause");
    }
    (void)parse_ok("fn u() -> Unit [ fuel 10; ] {\n"
                   "}\n"
                   "fn main() -> Unit {\n"
                   "}\n",
                   "lone fuel clause");
}

// Expression dump forms: float and list literals, port and physical
// memory builtins, address-of, by-reference arguments, a float in a
// contract, a while loop with invariants, a types-plus-statics program,
// and body-level ghost lets.
static void check_dumper_expr_forms_p1()
{
    const std::string floats_src = "fn f() -> F32 {\n"
                                       "  return 1.5;\n"
                                       "}\n"
                                       "fn main() -> Unit {\n"
                                       "}\n";
    const std::string lists_src = "fn f() -> Int {\n"
                                      "  let a: [Int; 3] = [1, 2, 3];\n"
                                      "  let b: [Int; 1] = [7];\n"
                                      "  return a[0];\n"
                                      "}\n"
                                      "fn main() -> Unit {\n"
                                      "}\n";
    const auto floats = parse_ok(floats_src, "float literal");
    if (curlee::parser::dump(floats).find("1.5") == std::string::npos)
    {
        fail("dump missing the float literal");
    }
    const auto lists = parse_ok(lists_src, "list literals");
    const std::string lists_dumped = curlee::parser::dump(lists);
    if (lists_dumped.find("[1, 2, 3]") == std::string::npos ||
        lists_dumped.find("[7]") == std::string::npos)
    {
        fail("dump missing the list literals");
    }
    const std::string low_src = "fn g(a: &[Int; 2]) -> Int {\n"
                                    "  return a[0];\n"
                                    "}\n"
                                    "fn h(a: &mut [Int; 2]) -> Unit {\n"
                                    "  a[0] = 1;\n"
                                    "}\n"
                                    "fn f() -> Int {\n"
                                    "  let b: [Int; 2] = [1; 2];\n"
                                    "  unsafe {\n"
                                    "    let v: U8 = port_inb(0x3FD);\n"
                                    "    port_outb(0x3FD, v);\n"
                                    "    let r: U8 = phys_read_u8(0x1000);\n"
                                    "    phys_write_u8(0x1000, v);\n"
                                    "    let p: Int = addr_of(b);\n"
                                    "  }\n"
                                    "  let q: Int = g(&b);\n"
                                    "  h(&mut b);\n"
                                    "  return q;\n"
                                    "}\n"
                                    "fn main() -> Unit {\n"
                                    "}\n";
    const auto low = parse_ok(low_src, "low-level builtins");
    const std::string low_dumped = curlee::parser::dump(low);
    if (low_dumped.find("port_inb(0x3FD)") == std::string::npos ||
        low_dumped.find("port_outb(0x3FD, v)") == std::string::npos ||
        low_dumped.find("phys_read_u8(0x1000)") == std::string::npos ||
        low_dumped.find("phys_write_u8(0x1000, v)") == std::string::npos ||
        low_dumped.find("addr_of(b)") == std::string::npos ||
        low_dumped.find("g(&b)") == std::string::npos ||
        low_dumped.find("h(&mut b)") == std::string::npos)
    {
        fail("dump missing the low-level builtin forms");
    }
}

static void check_dumper_expr_forms_ptr()
{
    const std::string src = "fn f(pm: cap phys.mem) -> Int {\n"
                            "  unsafe {\n"
                            "    let q: [U8; 4] = [0; 4];\n"
                            "    let p: Ptr<U8> = ptr_of(q);\n"
                            "    let v: U8 = ptr_read(p + 1);\n"
                            "    let raw: Int = ptr_addr(p);\n"
                            "    return v;\n"
                            "  }\n"
                            "}\n"
                            "fn main() -> Int {\n"
                            "}\n";
    const auto prog = parse_ok(src, "checked-pointer builtins");
    const std::string dumped = curlee::parser::dump(prog);
    if (dumped.find("ptr_of(q)") == std::string::npos ||
        dumped.find("ptr_read((p plus 1))") == std::string::npos ||
        dumped.find("ptr_addr(p)") == std::string::npos)
    {
        fail("dump missing the checked-pointer forms");
    }
}

static void check_dumper_expr_forms_p2()
{
    const std::string mixed_src = "fn f(n: Int) -> Int "
                                      "[ requires n > 1.5; ] {\n"
                                      "  return n;\n"
                                      "}\n"
                                      "fn main() -> Unit {\n"
                                      "}\n";
    const std::string loop_src = "fn f() -> Int {\n"
                                     "  let n: Int = 3;\n"
                                     "  while (n > 0) [ invariant n >= 0; "
                                     "decreases n; ] {\n"
                                     "    n = n - 1;\n"
                                     "  }\n"
                                     "  return n;\n"
                                     "}\n"
                                     "fn main() -> Unit {\n"
                                     "}\n";
    const std::string half_src = "fn f() -> Int {\n"
                                 "  let n: Int = 3;\n"
                                 "  while (n > 0) [ invariant n >= 0; ] {\n"
                                 "    n = n - 1;\n"
                                 "  }\n"
                                 "  while (n > 0) [ decreases n; ] {\n"
                                 "    n = n - 1;\n"
                                 "  }\n"
                                 "  return n;\n"
                                 "}\n"
                                 "fn main() -> Unit {\n"
                                 "}\n";
    const auto mixed = parse_ok(mixed_src, "float in a contract");
    if (curlee::parser::dump(mixed).find("1.5") == std::string::npos)
    {
        fail("dump missing the contract float");
    }
    const auto loop = parse_ok(loop_src, "while loop with invariants");
    const std::string loop_dumped = curlee::parser::dump(loop);
    if (loop_dumped.find("invariant (n greater_equal 0);") ==
        std::string::npos ||
        loop_dumped.find("decreases n;") == std::string::npos)
    {
        fail("dump missing the loop contract");
    }
    const auto half = parse_ok(half_src, "half loop contracts");
    const std::string half_dumped = curlee::parser::dump(half);
    if (half_dumped.find("invariant (n greater_equal 0);") ==
            std::string::npos ||
        half_dumped.find("decreases n;") == std::string::npos)
    {
        fail("dump missing the half loop contracts");
    }
}

static void check_dumper_expr_forms_p3()
{
    const std::string bare_src = "struct S { x: Int; }\n"
                                     "static s: Int = 1;\n";
    const std::string snapshots_src = "fn f() -> Int {\n"
                                          "  ghost let x = 1;\n"
                                          "  ghost let y: Int = 2;\n"
                                          "  return x;\n"
                                          "}\n"
                                          "fn main() -> Unit {\n"
                                          "}\n";
    const std::string cap_src = "fn f(c: cap io.phys) -> Unit {\n"
                                    "}\n"
                                    "fn main() -> Unit {\n"
                                    "}\n";
    const auto bare =
        parse_ok(bare_src, "types plus statics without functions");
    if (curlee::parser::dump(bare).find("}\n\nstatic") ==
        std::string::npos)
    {
        fail("dump missing the types/statics separator");
    }
    const auto cap = parse_ok(cap_src, "capability with phys segment");
    if (curlee::parser::dump(cap).find("cap io.phys") == std::string::npos)
    {
        fail("dump missing the phys capability segment");
    }
    const auto snapshots = parse_ok(snapshots_src, "body ghost lets");
    const std::string snapshots_dumped = curlee::parser::dump(snapshots);
    if (snapshots_dumped.find("ghost let x = 1;") == std::string::npos ||
        snapshots_dumped.find("ghost let y: Int = 2;") ==
            std::string::npos)
    {
        fail("dump missing the body ghost lets");
    }
}

int main()
{
    check_function_contract_forms_p1();
    check_function_contract_forms_p2();
    check_dumper_expr_forms_p1();
    check_dumper_expr_forms_p2();
    check_dumper_expr_forms_p3();
    check_dumper_expr_forms_ptr();
    std::cout << "parser_cov4_tests: all passed\n";
    return 0;
}
