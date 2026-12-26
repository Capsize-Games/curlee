// SPDX-License-Identifier: Apache-2.0
// Coverage round 6 for parser: ast_walk.h for_each_subexpr over
// every Expr variant (targets.md S1 items 1-40, previously fed
// only String/Group) and the parser_dumper_stmt.cpp statement,
// type and contract arms not exercised by earlier dump tests.
// Remaining brace/blank lines in the dumper are line-attribution
// artifacts; see the GCOVR_EXCL_LINE markers in that file.
#include "parser_test_support.h"

#include <curlee/parser/ast_walk.h>
#include <memory>

using namespace parser_test_support;

static void expect_dump(const std::string& src, const char* what)
{
    const auto prog = parse_ok(src, what);
    if (curlee::parser::dump(prog).empty())
        fail(std::string("empty dump for ") + what);
}

static curlee::parser::Expr leaf(decltype(curlee::parser::Expr::node) node)
{
    curlee::parser::Expr e;
    e.node = std::move(node);
    return e;
}

static std::unique_ptr<curlee::parser::Expr> box(curlee::parser::Expr e)
{
    return std::make_unique<curlee::parser::Expr>(std::move(e));
}

static int walk_count(curlee::parser::Expr e)
{
    int visits = 0;
    auto visit = [&](const curlee::parser::Expr&) { ++visits; };
    curlee::parser::for_each_subexpr(e, visit);
    return visits;
}

static void expect_walk(curlee::parser::Expr e, int want, const char* what)
{
    if (walk_count(std::move(e)) != want)
        fail(std::string("wrong subexpr count for ") + what);
}

static void walk_leaf_variants()
{
    expect_walk(leaf(curlee::parser::IntExpr{.lexeme = "1"}), 1, "IntExpr");
    expect_walk(leaf(curlee::parser::FloatExpr{.lexeme = "1.5"}), 1,
                "FloatExpr");
    expect_walk(leaf(curlee::parser::BoolExpr{.value = true}), 1, "BoolExpr");
    expect_walk(leaf(curlee::parser::NameExpr{.name = "x"}), 1, "NameExpr");
    expect_walk(leaf(curlee::parser::PhysExpr{.element_kind = "U32",
                                              .lexeme = "4096"}),
                1, "PhysExpr");
    expect_walk(leaf(curlee::parser::RefArgExpr{.name = "a",
                                                .is_mut = true}),
                1, "RefArgExpr");
    expect_walk(leaf(curlee::parser::ScopedNameExpr{.lhs = "m", .rhs = "x"}),
                1, "ScopedNameExpr");
}

static void walk_parent_variants()
{
    using curlee::lexer::TokenKind;
    curlee::parser::UnaryExpr un;
    un.op = TokenKind::Minus;
    un.rhs = box(leaf(curlee::parser::IntExpr{.lexeme = "2"}));
    expect_walk(leaf(std::move(un)), 2, "UnaryExpr");
    curlee::parser::BinaryExpr bin;
    bin.op = TokenKind::Plus;
    bin.lhs = box(leaf(curlee::parser::IntExpr{.lexeme = "1"}));
    bin.rhs = box(leaf(curlee::parser::IntExpr{.lexeme = "2"}));
    expect_walk(leaf(std::move(bin)), 3, "BinaryExpr");
    curlee::parser::CallExpr call;
    call.callee = box(leaf(curlee::parser::NameExpr{.name = "f"}));
    call.args.push_back(leaf(curlee::parser::IntExpr{.lexeme = "3"}));
    expect_walk(leaf(std::move(call)), 3, "CallExpr");
    curlee::parser::MemberExpr mem;
    mem.base = box(leaf(curlee::parser::NameExpr{.name = "s"}));
    mem.member = "x";
    expect_walk(leaf(std::move(mem)), 2, "MemberExpr");
    curlee::parser::IndexExpr idx;
    idx.base = box(leaf(curlee::parser::NameExpr{.name = "a"}));
    idx.index = box(leaf(curlee::parser::IntExpr{.lexeme = "0"}));
    expect_walk(leaf(std::move(idx)), 3, "IndexExpr");
}

static void walk_io_variants()
{
    curlee::parser::PhysReadExpr rd;
    rd.base = box(leaf(curlee::parser::NameExpr{.name = "p"}));
    expect_walk(leaf(std::move(rd)), 2, "PhysReadExpr");
    curlee::parser::PhysWriteExpr wr;
    wr.base = box(leaf(curlee::parser::NameExpr{.name = "p"}));
    wr.value = box(leaf(curlee::parser::IntExpr{.lexeme = "9"}));
    expect_walk(leaf(std::move(wr)), 3, "PhysWriteExpr");
    curlee::parser::PortIOExpr port;
    port.op = "port_outb";
    port.port = box(leaf(curlee::parser::IntExpr{.lexeme = "1"}));
    port.value = box(leaf(curlee::parser::IntExpr{.lexeme = "2"}));
    expect_walk(leaf(std::move(port)), 3, "PortIOExpr with value");
    curlee::parser::RuntimePhysReadExpr rrd;
    rrd.op = "phys_read_u32";
    rrd.addr = box(leaf(curlee::parser::IntExpr{.lexeme = "16"}));
    expect_walk(leaf(std::move(rrd)), 2, "RuntimePhysReadExpr");
    curlee::parser::RuntimePhysWriteExpr rwr;
    rwr.op = "phys_write_u32";
    rwr.addr = box(leaf(curlee::parser::IntExpr{.lexeme = "16"}));
    rwr.value = box(leaf(curlee::parser::IntExpr{.lexeme = "7"}));
    expect_walk(leaf(std::move(rwr)), 3, "RuntimePhysWriteExpr");
}

static void walk_literal_variants()
{
    curlee::parser::AddrOfExpr addr;
    addr.target = box(leaf(curlee::parser::NameExpr{.name = "q"}));
    expect_walk(leaf(std::move(addr)), 2, "AddrOfExpr");
    curlee::parser::StructLiteralExpr lit;
    lit.type_name = "P";
    curlee::parser::StructLiteralExprField field;
    field.name = "x";
    field.value = box(leaf(curlee::parser::IntExpr{.lexeme = "1"}));
    lit.fields.push_back(std::move(field));
    expect_walk(leaf(std::move(lit)), 2, "StructLiteralExpr");
    curlee::parser::ArrayLiteralExpr arr;
    arr.value = box(leaf(curlee::parser::IntExpr{.lexeme = "0"}));
    arr.count_lexeme = "2";
    expect_walk(leaf(std::move(arr)), 2, "ArrayLiteralExpr repeat");
    curlee::parser::ArrayLiteralExpr list;
    list.is_list = true;
    list.list_elements.push_back(leaf(curlee::parser::IntExpr{.lexeme = "5"}));
    expect_walk(leaf(std::move(list)), 2, "ArrayLiteralExpr list");
}

static void walk_box_ptr_variants()
{
    // cov5-C: the walker-times-node-type matrix rows this caller never
    // visited (String, Group, BoxNew and the checked-pointer shapes).
    expect_walk(leaf(curlee::parser::StringExpr{.lexeme = "\"s\""}), 1,
                "StringExpr");
    expect_walk(leaf(curlee::parser::GroupExpr{
                    box(leaf(curlee::parser::StringExpr{.lexeme = "\"g\""}))}),
                2, "GroupExpr of String");
    curlee::parser::BoxNewExpr full;
    full.element_name = "Int";
    full.length = box(leaf(curlee::parser::IntExpr{.lexeme = "2"}));
    full.initial = box(leaf(curlee::parser::IntExpr{.lexeme = "0"}));
    expect_walk(leaf(std::move(full)), 3, "BoxNewExpr");
    curlee::parser::BoxNewExpr len_only;
    len_only.element_name = "Int";
    len_only.length = box(leaf(curlee::parser::IntExpr{.lexeme = "2"}));
    expect_walk(leaf(std::move(len_only)), 2, "BoxNewExpr length only");
    curlee::parser::BoxNewExpr empty;
    empty.element_name = "Int";
    expect_walk(leaf(std::move(empty)), 1, "BoxNewExpr empty");
    curlee::parser::PtrOfExpr pof;
    pof.target = box(leaf(curlee::parser::NameExpr{.name = "q"}));
    expect_walk(leaf(std::move(pof)), 2, "PtrOfExpr");
    expect_walk(leaf(curlee::parser::PtrOfExpr{}), 1, "PtrOfExpr null");
    curlee::parser::PtrReadExpr prd;
    prd.base = box(leaf(curlee::parser::NameExpr{.name = "q"}));
    expect_walk(leaf(std::move(prd)), 2, "PtrReadExpr");
    expect_walk(leaf(curlee::parser::PtrReadExpr{}), 1,
                "PtrReadExpr null");
    curlee::parser::PtrAddrExpr pad;
    pad.base = box(leaf(curlee::parser::NameExpr{.name = "q"}));
    expect_walk(leaf(std::move(pad)), 2, "PtrAddrExpr");
    expect_walk(leaf(curlee::parser::PtrAddrExpr{}), 1,
                "PtrAddrExpr null");
    curlee::parser::TryExpr tr;
    tr.operand = box(leaf(curlee::parser::NameExpr{.name = "o"}));
    expect_walk(leaf(std::move(tr)), 2, "TryExpr");
    expect_walk(leaf(curlee::parser::TryExpr{}), 1, "TryExpr null");
}

static void dump_remaining_arms()
{
    expect_dump("enum E { A; B(Int); } fn f(e: E) -> Int { match (e) { "
                "E::A => { return 1; } E::B(v) => { return v; } } }",
                "match with payload arm");
    expect_dump("fn f(n: Int) -> Int { let i: Int = 0; "
                "while (i < n) [ invariant i >= 0; decreases n - i; ] "
                "{ if (i == 2) { i = i + 1; continue; } "
                "if (i > 5) { break; } i = i + 1; } return i; }",
                "while invariants, break and continue");
    expect_dump("struct P { x: Int; } fn f() -> Int { "
                "let a: [P; 2] = [P { x: 0 }; 2]; a[0].x = 4; "
                "unsafe { a[1].x = 5; } { let z: Int = 1; } return a[0].x; }",
                "index-assign field, unsafe and block statements");
    expect_dump("ghost fn g(x: Int) -> Int { return x; } "
                "extern fn ext(a: Int) -> Int; "
                "fn f(x: &[Int; 2], y: &mut [Int; 2]) -> Int "
                "[ ghost let h: Int = 1; fuel h; modifies x; "
                "strict_overflow; ] { return x[0] + y[1]; }",
                "ghost, extern, ref params and full contract");
    expect_dump("fn f() -> Int { let fb: Phys<U32> = phys<U32>(4096); "
                "return 0; } "
                "fn g(s: &[Int]) -> Int { return len(s); } "
                "static st: [Int; 2] = [1; 2] invariant st[0] >= 0;",
                "phys, slice types and static invariant");
}

int main()
{
    walk_leaf_variants();
    walk_parent_variants();
    walk_io_variants();
    walk_literal_variants();
    walk_box_ptr_variants();
    dump_remaining_arms();
    std::cout << "parser_cov11_tests: all passed\n";
    return 0;
}
