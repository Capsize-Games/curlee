// SPDX-License-Identifier: Apache-2.0
// Coverage round 13 (top third of checker.cpp): both-arm tests for
// the phys/port uninterpreted-function caches and dispatchers
// (phys_write_fn / phys_write_at_fn / port_out_fn,
// runtime_phys_write_element_kind, port_width_for_op), the Phys
// base-kind and phys-var lookups, the opaque/port/global read
// predicates (Group/Unary/Binary/ArrayLiteral arms, null and set),
// visit_pred_child_if_set, the float-requires argument arms, the
// non-Bool leaf-condition arm and the struct-array field errors.
// Direct calls use the r12 include-the-TU idiom; public programs
// re-drive the same paths through the verify API.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "verification_checker_test_support.h"

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static void check(bool v, const char* what)
{
    if (!v)
    {
        fail(what);
    }
}

#include <fstream>
#include <sstream>
#define private public
#include "../src/verification/checker.cpp"
#undef private

using curlee::parser::Expr;
using ExprNode = decltype(Expr::node);
static Expr make_expr(ExprNode node)
{
    Expr e;
    e.span = curlee::source::Span{.start = 0, .end = 1};
    e.node = std::move(node);
    return e;
}
static std::unique_ptr<Expr> ptr(Expr e)
{
    return std::make_unique<Expr>(std::move(e));
}
static Expr name_expr(const char* n)
{
    return make_expr(curlee::parser::NameExpr{.name = n});
}
static Expr phys_read_expr()
{
    auto e = make_expr(curlee::parser::PhysReadExpr{});
    auto& node = std::get<curlee::parser::PhysReadExpr>(e.node);
    node.base = ptr(name_expr("p"));
    return e;
}
static Expr port_in_expr(const char* op)
{
    auto e = make_expr(curlee::parser::PortIOExpr{.op = op});
    auto& node = std::get<curlee::parser::PortIOExpr>(e.node);
    node.port = ptr(make_expr(curlee::parser::IntExpr{.lexeme = "1"}));
    return e;
}

static void check_fn_caches()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    for (const char* kind : {"U8", "U16", "U32", "U64"})
    {
        (void)v.phys_write_fn(kind);
        (void)v.phys_write_fn(kind);
        (void)v.phys_write_at_fn(kind);
        (void)v.phys_write_at_fn(kind);
    }
    for (const char* width : {"b", "w", "l"})
    {
        (void)v.port_out_fn(width);
        (void)v.port_out_fn(width);
    }
    check(v.lookup_phys_var("nope") == std::nullopt, "phys var miss");
    v.phys_vars_.emplace("mmio", "U16");
    const auto hit = v.lookup_phys_var("mmio");
    check(hit.has_value() && *hit == "U16", "phys var hit");
}

static void check_dispatchers()
{
    using V = curlee::verification::Verifier;
    check(V::runtime_phys_write_element_kind("phys_write_u8") == "U8",
          "write kind u8");
    check(V::runtime_phys_write_element_kind("phys_write_u16") == "U16",
          "write kind u16");
    check(V::runtime_phys_write_element_kind("phys_write_u32") == "U32",
          "write kind u32");
    check(V::runtime_phys_write_element_kind("phys_write_u64") == "U64",
          "write kind u64");
    check(V::runtime_phys_write_element_kind("phys_read_u8").empty(),
          "write kind other");
    check(V::port_width_for_op("port_inb") == "b", "port width b");
    check(V::port_width_for_op("port_inw") == "w", "port width inw");
    check(V::port_width_for_op("port_outw") == "w", "port width outw");
    check(V::port_width_for_op("port_inl") == "l", "port width inl");
    check(V::port_width_for_op("port_outl") == "l", "port width outl");
    check(V::port_width_for_op("port_inx").empty(), "port width other");
}

static void check_pred_child_and_base_kind()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    int visited = 0;
    auto visit = [&](const curlee::parser::Pred&) { ++visited; };
    std::unique_ptr<curlee::parser::Pred> none;
    v.visit_pred_child_if_set(none, visit);
    auto some = std::make_unique<curlee::parser::Pred>();
    v.visit_pred_child_if_set(some, visit);
    check(visited == 1, "visit_pred_child_if_set both arms");
    check(v.base_phys_element_kind(name_expr("ghost")).empty(),
          "base kind unknown name");
    auto phys = make_expr(curlee::parser::PhysExpr{.element_kind = "U32",
                                                   .lexeme = "16"});
    check(v.base_phys_element_kind(phys) == "U32", "base kind phys");
    auto plain = make_expr(curlee::parser::IntExpr{.lexeme = "3"});
    check(v.base_phys_element_kind(plain).empty(), "base kind other");
}

static void check_opaque_predicates()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    v.opaque_read_vars_.insert("ov");
    v.opaque_port_read_vars_.insert("pv");
    v.opaque_global_vars_.insert("gv");
    auto group_null = make_expr(curlee::parser::GroupExpr{});
    check(!v.expr_is_opaque_read(group_null), "opaque group null");
    auto group_read = make_expr(curlee::parser::GroupExpr{});
    std::get<curlee::parser::GroupExpr>(group_read.node).inner =
        ptr(phys_read_expr());
    check(v.expr_is_opaque_read(group_read), "opaque group read");
    auto unary_null = make_expr(curlee::parser::UnaryExpr{
        .op = curlee::lexer::TokenKind::Minus});
    check(!v.expr_is_opaque_read(unary_null), "opaque unary null");
    auto unary_read = make_expr(curlee::parser::UnaryExpr{
        .op = curlee::lexer::TokenKind::Minus});
    std::get<curlee::parser::UnaryExpr>(unary_read.node).rhs =
        ptr(phys_read_expr());
    check(v.expr_is_opaque_read(unary_read), "opaque unary read");
    auto bin_lhs = make_expr(curlee::parser::BinaryExpr{
        .op = curlee::lexer::TokenKind::Plus});
    auto& bin_lhs_node = std::get<curlee::parser::BinaryExpr>(bin_lhs.node);
    bin_lhs_node.lhs = ptr(phys_read_expr());
    bin_lhs_node.rhs = ptr(name_expr("plain"));
    check(v.expr_is_opaque_read(bin_lhs), "opaque binary lhs");
    auto bin_rhs = make_expr(curlee::parser::BinaryExpr{
        .op = curlee::lexer::TokenKind::Plus});
    auto& bin_rhs_node = std::get<curlee::parser::BinaryExpr>(bin_rhs.node);
    bin_rhs_node.lhs = ptr(name_expr("plain"));
    bin_rhs_node.rhs = ptr(port_in_expr("port_inw"));
    check(v.expr_is_opaque_read(bin_rhs), "opaque binary rhs");
    check(v.expr_is_port_opaque_read(bin_rhs), "port binary rhs");
    check(!v.expr_is_port_opaque_read(bin_lhs), "port binary lhs phys");
    check(v.expr_is_global_read(name_expr("gv")), "global name hit");
    check(!v.expr_is_global_read(name_expr("plain")), "global miss");
}

static void check_array_literal_predicates()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto value_read = make_expr(curlee::parser::ArrayLiteralExpr{});
    std::get<curlee::parser::ArrayLiteralExpr>(value_read.node).value =
        ptr(phys_read_expr());
    check(v.expr_is_opaque_read(value_read), "opaque array value");
    auto list_read = make_expr(curlee::parser::ArrayLiteralExpr{});
    auto& list_node = std::get<curlee::parser::ArrayLiteralExpr>(list_read.node);
    list_node.list_elements.push_back(port_in_expr("port_inl"));
    check(v.expr_is_port_opaque_read(list_read), "port array list");
    auto list_global = make_expr(curlee::parser::ArrayLiteralExpr{});
    auto& global_node =
        std::get<curlee::parser::ArrayLiteralExpr>(list_global.node);
    global_node.list_elements.push_back(name_expr("plain"));
    check(!v.expr_is_global_read(list_global), "global array list miss");
    auto empty = make_expr(curlee::parser::ArrayLiteralExpr{});
    check(!v.expr_is_opaque_read(empty), "opaque array empty");
}

static void check_float_requires_and_leaf()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    curlee::parser::Function decl;
    decl.name = "gf";
    decl.params.push_back(curlee::parser::Function::Param{
        .span = {}, .name = "x", .type = {}, .refinement = std::nullopt});
    decl.requires_clauses.push_back(curlee::parser::Pred{});
    curlee::verification::FunctionSig sig;
    sig.decl = &decl;
    sig.params = {curlee::types::TypeKind::F64};
    curlee::parser::CallExpr bad_call;
    bad_call.args.push_back(make_expr(curlee::parser::PhysReadExpr{}));
    v.check_float_call_requires(bad_call, sig);
    check(!v.diags_.empty(), "float requires diagnostic arg");
    const std::size_t before = v.diags_.size();
    curlee::parser::CallExpr int_call;
    int_call.args.push_back(
        make_expr(curlee::parser::IntExpr{.lexeme = "5"}));
    v.check_float_call_requires(int_call, sig);
    check(v.diags_.size() > before, "float requires unmodelled arg");
    std::optional<curlee::verification::BranchFacts> out;
    auto leaf = make_expr(curlee::parser::IntExpr{.lexeme = "7"});
    check(!v.lower_leaf_condition_facts(leaf, out), "int leaf not bool");
}

static void check_struct_array_field_errors()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const auto missing = v.find_struct_array_field({}, "nope", "x");
    check(std::holds_alternative<curlee::diag::Diagnostic>(missing),
          "struct array unknown array");
    curlee::verification::ArrayMeta meta;
    meta.elem_kind = curlee::types::TypeKind::Struct;
    meta.struct_name = "Pt";
    v.array_meta_.emplace("arr", meta);
    v.lower_ctx_.array_field_vars.emplace(
        "arr", std::unordered_map<std::string_view, z3::expr>{});
    const auto field = v.find_struct_array_field({}, "arr", "zz");
    check(std::holds_alternative<curlee::diag::Diagnostic>(field),
          "struct array unknown field");
}

static void check_public_programs()
{
    auto phys = checker_test_support::verify_program(
        "fn main(pm: cap phys.mem) -> U32 {\n"
        "  unsafe {\n"
        "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
        "    fb.write(1);\n"
        "    fb.write(2);\n"
        "    return fb.read();\n"
        "  }\n}\n",
        "r13 literal phys write");
    check(std::holds_alternative<curlee::verification::Verified>(phys),
          "r13 literal phys write verified");
    auto ports = checker_test_support::verify_program(
        "fn f(pm: cap phys.mem, port: Int) -> Int {\n"
        "  unsafe {\n"
        "    let w: U16 = port_inw(port);\n"
        "    port_outw(port, w);\n"
        "    port_outw(port, w);\n"
        "    let l: U32 = port_inl(port);\n"
        "    port_outl(port, l);\n"
        "  }\n"
        "  return 0;\n}\n"
        "fn main() -> Int { return 0; }\n",
        "r13 port w/l");
    check(std::holds_alternative<curlee::verification::Verified>(ports),
          "r13 port w/l verified");
}

int main()
{
    check_fn_caches();
    check_dispatchers();
    check_pred_child_and_base_kind();
    check_opaque_predicates();
    check_array_literal_predicates();
    check_float_requires_and_leaf();
    check_struct_array_field_errors();
    check_public_programs();
    std::cout << "coverage_r13_top_tests: all checks passed\n";
    return 0;
}
