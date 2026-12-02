// SPDX-License-Identifier: Apache-2.0
// Coverage round 12 for parser: sad-path arms in the `Box<[T]>` type
// parser, the `box_new::<T>(length, initial)` call parser, the struct
// array field-assign path, the extern/interface `;` messages, and the
// pointer/port builtin call error arms. Each test below drives a
// previously unexecuted line or branch in src/parser/parser.cpp.
#include "parser_test_support.h"

#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <variant>

using namespace parser_test_support;
using curlee::parser::BoxNewExpr;
using curlee::parser::CallExpr;
using curlee::parser::Expr;
using curlee::parser::LetStmt;
using curlee::parser::Program;

namespace
{

constexpr const char* kMainHead = "fn main() -> Int {\n";
constexpr const char* kMainTail = "  return 0;\n}\n";

std::string in_main(const std::string& body)
{
    return std::string(kMainHead) + body + kMainTail;
}

void expect_fails_with(const std::string& src, const std::string& needle,
                       const char* what)
{
    if (!parse_fails_with(src, needle))
        fail(std::string("expected '") + needle + "' for " + what);
}

// Happy-path anchor: `Box<[Int]>` parses in a let binding, and the
// `box_new::<Int>(length, initial)` call keeps its three parts.
void box_happy_paths()
{
    // The returned Program borrows its views from the source text, so the
    // source must outlive every use of the Program (issue #393).
    const std::string src =
        in_main("  let b: Box<[Int]> = box_new::<Int>(2, 5);\n");
    const Program prog = parse_ok(src, "box type with box_new value");
    if (prog.functions.size() != 1 || prog.functions[0].body.stmts.empty())
        fail("box happy path lost the function body");
    const auto* let = std::get_if<LetStmt>(
        &prog.functions[0].body.stmts[0].node);
    if (let == nullptr)
        fail("box happy path lost the let statement");
    if (let->type.name != "Box" || !let->type.type_arg.has_value() ||
        *let->type.type_arg != "Int")
        fail("box happy path lost the Box<[Int]> type");
    const auto* box = std::get_if<BoxNewExpr>(&let->value.node);
    if (box == nullptr)
        fail("box happy path lost the box_new call");
    if (box->element_name != "Int" || box->length == nullptr ||
        box->initial == nullptr)
        fail("box happy path lost box_new parts");
    if (curlee::parser::dump(prog).find("box_new") == std::string::npos)
        fail("box happy path dump lost box_new");
}

// `Box` without `<` stays a plain named type, and `box_new(...)`
// without `::` stays an ordinary call: the `<`/`::` dispatch
// boundaries must not swallow neighboring syntax.
void box_dispatch_boundaries()
{
    const std::string discarded_src = in_main("  let b: Box = 1;\n");
    parse_ok(discarded_src, "bare Box stays a plain type");
    const std::string src = in_main("  let b: Int = box_new(1);\n");
    const Program prog = parse_ok(src, "bare box_new stays a call");
    const auto* let = std::get_if<LetStmt>(
        &prog.functions[0].body.stmts[0].node);
    if (let == nullptr ||
        std::get_if<CallExpr>(&let->value.node) == nullptr)
        fail("bare box_new did not parse as an ordinary call");
}

// Every `Box<...>` malformation the type parser diagnoses.
void box_type_errors()
{
    const std::string value = "  let b: Box<XXX> = box_new::<Int>(2, 5);\n";
    auto with_type = [&](const std::string& type) {
        std::string src = value;
        src.replace(src.find("Box<XXX>"), 8, type);
        return in_main(src);
    };
    expect_fails_with(with_type("Box<Int>"), "expected '[' after 'Box<'",
                      "Box without '['");
    expect_fails_with(with_type("Box<[5]>"),
                      "expected element type name after 'Box<['",
                      "Box with non-name element");
    expect_fails_with(with_type("Box<[Int>"),
                      "expected ']' after Box element type",
                      "Box without ']'");
    expect_fails_with(with_type("Box<[Int]"),
                      "expected '>' after 'Box<[T]'",
                      "Box without '>'");
}

// Every `box_new::...` malformation the call parser diagnoses.
void box_new_errors()
{
    auto with_call = [&](const std::string& call) {
        return in_main("  let b: Box<[Int]> = " + call + ";\n");
    };
    // `box_new::(` never reaches the allocation parser: without `<`
    // after `::` the primary parser takes the scoped-name path, which
    // rejects the `(` itself. This pins that dispatch boundary.
    expect_fails_with(with_call("box_new::(2, 5)"),
                      "expected identifier after '::'",
                      "box_new without '<' takes the scoped-name path");
    expect_fails_with(with_call("box_new::<5>(2, 5)"),
                      "expected element type name after 'box_new::<'",
                      "box_new with non-name element");
    expect_fails_with(with_call("box_new::<Int(2, 5)"),
                      "expected '>' after box_new element type",
                      "box_new without '>'");
    expect_fails_with(with_call("box_new::<Int>"),
                      "expected '(' after 'box_new::<T>'",
                      "box_new without '('");
    expect_fails_with(with_call("box_new::<Int>(, 5)"), "expected expression",
                      "box_new without length");
    expect_fails_with(with_call("box_new::<Int>(2 5)"),
                      "expected ',' after box_new length",
                      "box_new without ','");
    expect_fails_with(with_call("box_new::<Int>(2, )"), "expected expression",
                      "box_new without initial");
    expect_fails_with(with_call("box_new::<Int>(2, 5"),
                      "expected ')' after box_new arguments",
                      "box_new without ')'");
}

// A field assign whose right-hand side does not parse must fail here,
// not fall through to a later statement error.
void member_assign_bad_rhs()
{
    expect_fails_with("fn f() -> Unit {\n  a[0].x = ;\n}\n",
                      "expected expression", "field assign without rhs");
}

// The extern/interface tails share one message slot with two texts;
// the extern text needs its own missing-`;` program.
void extern_missing_semi()
{
    expect_fails_with("extern fn f() -> Int { return 0; }\n",
                      "expected ';' after extern declaration",
                      "extern without ';'");
    expect_fails_with("interface m { fn f() -> Int }\n",
                      "expected ';' after interface entry",
                      "interface entry without ';'");
}

// Malformed pointer/phys/port builtin calls: each error arm names the
// builtin and the missing piece.
void builtin_call_errors()
{
    auto in_fn = [&](const std::string& call) {
        return in_main("  let v: Int = " + call + ";\n");
    };
    expect_fails_with(in_fn("addr_of()"), "expected expression",
                      "addr_of without target");
    expect_fails_with(in_fn("addr_of(a"), "expected ')' after addr_of argument",
                      "addr_of without ')'");
    expect_fails_with(in_fn("ptr_of()"), "expected expression",
                      "ptr_of without target");
    expect_fails_with(in_fn("ptr_read(p"), "expected ')' after ptr_read argument",
                      "ptr_read without ')'");
    expect_fails_with(in_fn("ptr_addr(p"), "expected ')' after ptr_addr argument",
                      "ptr_addr without ')'");
    expect_fails_with(in_fn("phys_read_u8()"), "expected expression",
                      "phys_read without address");
    expect_fails_with(in_fn("phys_write_u8(a)"),
                      "expected ',' after runtime phys write address",
                      "phys_write without ','");
    expect_fails_with(in_fn("phys_write_u8(a, v"),
                      "expected ')' after runtime phys write value",
                      "phys_write without ')'");
    expect_fails_with(in_fn("port_inb(1"),
                      "expected ')' after port I/O arguments",
                      "port_inb without ')'");
    expect_fails_with(in_fn("port_outb(1)"),
                      "expected ',' after port in port_outb()",
                      "port_out without ','");
}

} // namespace

int main()
{
    box_happy_paths();
    box_dispatch_boundaries();
    box_type_errors();
    box_new_errors();
    member_assign_bad_rhs();
    extern_missing_semi();
    builtin_call_errors();
    std::cout << "parser_cov12_tests: all passed\n";
    return 0;
}
