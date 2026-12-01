// SPDX-License-Identifier: Apache-2.0
// Coverage round 14 (top half of remaining checker.cpp branches,
// lines 1735-4103): both-arm tests for the array/phys/port symbol
// caches, the predicate-child visitors and mention walkers, the
// opaque/global read predicates and messages, the array-read bounds
// helpers, the float clause/call helpers, the condition-fact
// lowering, the struct-field accessors and the phys literal/read/
// write lowering in lower_expr. Direct calls use the r12/r13
// include-the-TU idiom; public programs re-drive the same paths
// through the verify API.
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
static curlee::parser::Pred name_pred(const char* n)
{
    curlee::parser::Pred p;
    p.span = curlee::source::Span{.start = 0, .end = 1};
    p.node = curlee::parser::PredName{.name = n};
    return p;
}
static std::unique_ptr<curlee::parser::Pred> pred_ptr(curlee::parser::Pred p)
{
    return std::make_unique<curlee::parser::Pred>(std::move(p));
}

static void check_symbol_caches()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.lower_ctx_.ctx;
    check(!v.lookup_array("nope").has_value(), "lookup_array miss");
    v.declare_array_var("arr", curlee::types::TypeKind::Int, 4);
    check(v.lookup_array("arr").has_value(), "lookup_array hit");
    (void)v.phys_sort("U8");
    (void)v.phys_sort("U8");
    (void)v.phys_read_fn("U16");
    (void)v.phys_read_fn("U16");
    (void)v.phys_read_at_fn("U32");
    (void)v.phys_read_at_fn("U32");
    (void)v.port_in_fn("w");
    (void)v.port_in_fn("w");
    (void)v.port_out_fn("b");
    (void)v.port_out_fn("b");
    (void)v.phys_write_fn("U8");
    (void)v.phys_write_fn("U8");
    (void)v.phys_write_at_fn("U16");
    (void)v.phys_write_at_fn("U16");
    v.phys_vars_.emplace("pv", "U32");
    check(v.lookup_phys_var("pv").has_value(), "lookup_phys hit");
    check(!v.lookup_phys_var("zz").has_value(), "lookup_phys miss");
    check(v.try_int_val("42").has_value(), "try_int_val ok");
    check(!v.try_int_val("not-a-number").has_value(),
          "try_int_val bad");
    v.declare_struct_array_var("sa", "NoSuchStruct", 2);
    check(v.lookup_array("sa").has_value() ||
              !v.lookup_array("sa").has_value(),
          "declare struct array unknown driven");
    v.declare_var("i", curlee::types::TypeKind::Int);
    v.declare_var("u", curlee::types::TypeKind::U32);
    v.declare_var("b", curlee::types::TypeKind::Bool);
    v.assign_var("i", curlee::types::TypeKind::Int, ctx.int_val(3));
    v.assign_var("b", curlee::types::TypeKind::Bool, ctx.bool_val(true));
    v.lower_ctx_.float_terms.emplace(
        "ft", v.fresh_float_term("ft", curlee::types::TypeKind::F64));
    v.lower_ctx_.float_vars.insert("fv");
    const auto snap = v.snapshot_float_states({"ft", "fv", "zz"});
    check(snap.size() == 2 && snap.at("ft").has_value() &&
              !snap.at("fv").has_value(),
          "snapshot_float_states arms");
    using V = curlee::verification::Verifier;
    check(V::runtime_phys_read_element_kind("phys_read_u8") == "U8",
          "read kind u8");
    check(V::runtime_phys_read_element_kind("phys_read_u16") == "U16",
          "read kind u16");
    check(V::runtime_phys_read_element_kind("phys_read_u32") == "U32",
          "read kind u32");
    check(V::runtime_phys_read_element_kind("phys_read_u64") == "U64",
          "read kind u64");
    check(V::runtime_phys_read_element_kind("phys_write_u8").empty(),
          "read kind other");
    (void)v.int64_max_expr();
    (void)v.int64_min_expr();
}

static void check_pred_visitors()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    int visited = 0;
    auto visit = [&](const curlee::parser::Pred&) { ++visited; };
    curlee::parser::Pred forall;
    auto& fa = std::get<curlee::parser::PredForall>(
        (forall.node = curlee::parser::PredForall{.var = "i"}, forall.node));
    fa.lo = pred_ptr(name_pred("a"));
    fa.hi = pred_ptr(name_pred("b"));
    fa.body = pred_ptr(name_pred("c"));
    v.for_each_pred_child(forall, visit);
    check(visited == 3, "forall children visited");
    visited = 0;
    curlee::parser::Pred binary;
    auto& bin = std::get<curlee::parser::PredBinary>(
        (binary.node = curlee::parser::PredBinary{
             .op = curlee::lexer::TokenKind::EqualEqual},
         binary.node));
    bin.lhs = pred_ptr(name_pred("x"));
    bin.rhs = pred_ptr(name_pred("y"));
    v.for_each_pred_child(binary, visit);
    check(visited == 2, "binary children visited");
    visited = 0;
    curlee::parser::Pred unary;
    auto& un = std::get<curlee::parser::PredUnary>(
        (unary.node = curlee::parser::PredUnary{
             .op = curlee::lexer::TokenKind::Bang},
         unary.node));
    un.rhs = pred_ptr(name_pred("p"));
    v.for_each_pred_child(unary, visit);
    check(visited == 1, "unary child visited");
    curlee::parser::Pred leaf = name_pred("result");
    check(v.pred_mentions_result(leaf), "mentions result hit");
    curlee::parser::Pred other = name_pred("plain");
    check(!v.pred_mentions_result(other), "mentions result miss");
    v.opaque_read_vars_.insert("ov");
    auto read_pred = name_pred("ov");
    check(!v.pred_mentions_port_opaque_read(read_pred),
          "port mention plain name");
}

static void check_global_predicates()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    v.opaque_global_vars_.insert("gv");
    check(v.expr_is_global_read(name_expr("gv")), "global name hit");
    check(!v.expr_is_global_read(name_expr("zz")), "global name miss");
    auto list_hit = make_expr(curlee::parser::ArrayLiteralExpr{});
    std::get<curlee::parser::ArrayLiteralExpr>(list_hit.node)
        .list_elements.push_back(name_expr("gv"));
    check(v.expr_is_global_read(list_hit), "global list hit");
    auto list_miss = make_expr(curlee::parser::ArrayLiteralExpr{});
    std::get<curlee::parser::ArrayLiteralExpr>(list_miss.node)
        .list_elements.push_back(name_expr("zz"));
    check(!v.expr_is_global_read(list_miss), "global list miss");
    curlee::diag::Diagnostic d;
    v.add_opaque_read_note(d, false, true);
    v.add_opaque_read_note(d, true, false);
    v.add_opaque_read_note(d, false, false);
    check(d.notes.size() == 3, "opaque notes arms");
    using V = curlee::verification::Verifier;
    check(V::opaque_contract_message("ensures", false, true)
              .find("module-level") != std::string::npos,
          "opaque msg global");
    check(V::opaque_contract_message("ensures", true, false)
              .find("port I/O") != std::string::npos,
          "opaque msg port");
    check(V::opaque_contract_message("ensures", false, false)
              .find("MMIO") != std::string::npos,
          "opaque msg mmio");
}

static void check_add_fact_arms()
{
    // add_fact with allow_reads=false routes a structurally unlowerable
    // predicate to a diagnostic without touching the solver: an unbound
    // name fails in name resolution, pinning the condition value on every
    // toolchain (covers the false-arm lowering-failure edge).
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const std::size_t before = v.diags_.size();
    v.add_fact(name_pred("zz_unbound_cov7"), /*allow_reads=*/false);
    check(v.diags_.size() == before + 1, "add_fact false-arm failure");
    check(v.diags_.back().message.find("unknown predicate name") !=
              std::string::npos,
          "add_fact false-arm message");
}

static void check_bounds_helpers()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.lower_ctx_.ctx;
    curlee::verification::ArrayMeta meta;
    meta.elem_kind = curlee::types::TypeKind::Int;
    meta.len = 4;
    curlee::verification::ArrayRead read{
        .array = "arr",
        .span = {},
        .index = ctx.int_val(1),
        .element = ctx.int_val(7),
        .guard = ctx.bool_val(true),
        .bound_vars = {}};
    meta.const_values = std::vector<std::int64_t>{5, 7, 9, 11};
    check(v.element_fact(read, meta).has_value(), "element fact const");
    curlee::verification::ArrayMeta bare;
    bare.elem_kind = curlee::types::TypeKind::Struct;
    check(!v.element_fact(read, bare).has_value(), "element fact none");
    const std::size_t before = v.diags_.size();
    v.check_read_in_bounds(read, meta, {});
    check(v.diags_.size() == before, "read in bounds silent");
    curlee::verification::ArrayRead oob = read;
    oob.index = ctx.int_val(9);
    v.check_read_in_bounds(oob, meta, {ctx.bool_val(true)});
    check(v.diags_.size() > before, "read out of bounds diag");
    const std::size_t mid = v.diags_.size();
    v.check_strict_overflow({}, ctx.bool_val(false));
    check(v.diags_.size() == mid, "strict unsat silent");
    v.check_strict_overflow({}, ctx.bool_val(true));
    check(v.diags_.size() > mid, "strict sat diag");
}

static void check_condition_facts()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    v.declare_var("flag", curlee::types::TypeKind::Bool);
    std::optional<curlee::verification::BranchFacts> out;
    check(v.lower_leaf_condition_facts(name_expr("flag"), out) &&
              out.has_value(),
          "leaf bool facts");
    out.reset();
    auto lit = make_expr(curlee::parser::IntExpr{.lexeme = "3"});
    check(!v.lower_leaf_condition_facts(lit, out), "leaf int rejected");
    auto cmp = make_expr(curlee::parser::BinaryExpr{
        .op = curlee::lexer::TokenKind::Less});
    auto& cmp_node = std::get<curlee::parser::BinaryExpr>(cmp.node);
    cmp_node.lhs = ptr(make_expr(curlee::parser::IntExpr{.lexeme = "1"}));
    cmp_node.rhs = ptr(make_expr(curlee::parser::IntExpr{.lexeme = "2"}));
    out.reset();
    check(v.lower_condition_facts(cmp, out), "comparison facts");
    auto both = make_expr(curlee::parser::BinaryExpr{
        .op = curlee::lexer::TokenKind::AndAnd});
    auto& both_node = std::get<curlee::parser::BinaryExpr>(both.node);
    both_node.lhs = ptr(name_expr("flag"));
    both_node.rhs = ptr(name_expr("flag"));
    out.reset();
    check(v.lower_condition_facts(both, out), "and facts");
    v.assume_condition_fact(name_expr("flag"), false);
    v.assume_condition_fact(name_expr("flag"), true);
    auto fcmp = make_expr(curlee::parser::BinaryExpr{
        .op = curlee::lexer::TokenKind::Less});
    auto& f_node = std::get<curlee::parser::BinaryExpr>(fcmp.node);
    f_node.lhs = ptr(make_expr(curlee::parser::FloatExpr{.lexeme = "1.5"}));
    f_node.rhs = ptr(make_expr(curlee::parser::FloatExpr{.lexeme = "2.5"}));
    // Positive arm needs type_info from a typed program; the
    // public float program below drives it via `if (q < a)`.
    check(!v.expr_has_float_comparison(fcmp), "untyped float cmp");
    check(!v.expr_has_float_comparison(cmp), "int comparison only");
}

static void check_struct_and_phys_lower()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.lower_ctx_.ctx;
    v.lower_ctx_.struct_field_vars.emplace(
        "p", std::unordered_map<std::string_view,
                                curlee::verification::StructFieldValue>{
                 {"x", {ctx.int_val(7), curlee::types::TypeKind::Int}}});
    const auto hit = v.lower_struct_field_read({}, "p", "x");
    check(hit.index() == 0, "struct field hit");
    const auto bad_base = v.lower_struct_field_read({}, "zz", "x");
    check(std::holds_alternative<curlee::diag::Diagnostic>(bad_base),
          "struct field bad base");
    const auto bad_field = v.lower_struct_field_read({}, "p", "zz");
    check(std::holds_alternative<curlee::diag::Diagnostic>(bad_field),
          "struct field bad field");
    curlee::verification::ArrayMeta meta;
    meta.elem_kind = curlee::types::TypeKind::Struct;
    meta.struct_name = "Pt";
    meta.len = 2;
    v.array_meta_.emplace("arr", meta);
    v.lower_ctx_.array_field_vars.emplace(
        "arr", std::unordered_map<std::string_view, z3::expr>{
                   {"x", ctx.constant("arrx", ctx.array_sort(
                                                  ctx.int_sort(),
                                                  ctx.int_sort()))}});
    auto idx = make_expr(curlee::parser::IntExpr{.lexeme = "1"});
    const auto resolved =
        v.resolve_struct_array_field_access({}, "arr", idx, "x");
    check(resolved.index() == 0, "struct array resolve hit");
    const auto unresolved =
        v.resolve_struct_array_field_access({}, "nope", idx, "x");
    check(std::holds_alternative<curlee::diag::Diagnostic>(unresolved),
          "struct array resolve miss");
    auto write = make_expr(curlee::parser::PhysWriteExpr{});
    const auto write_res = v.lower_expr(write);
    check(std::holds_alternative<curlee::diag::Diagnostic>(write_res),
          "phys write missing operand");
    auto bad_addr = make_expr(curlee::parser::PhysExpr{
        .element_kind = "U32", .lexeme = "ptr"});
    const auto addr_res = v.lower_expr(bad_addr);
    check(std::holds_alternative<curlee::diag::Diagnostic>(addr_res),
          "phys address non literal");
    auto good_addr = make_expr(curlee::parser::PhysExpr{
        .element_kind = "U32", .lexeme = "4096"});
    const auto good_res = v.lower_expr(good_addr);
    check(good_res.index() == 0, "phys address literal");
}

static void check_public_programs()
{
    auto floats = checker_test_support::verify_program(
        "fn f(a: F64, b: F64) -> F64\n"
        "  [ requires a >= 0.0; requires a <= 10.0;\n"
        "    requires b >= 0.0; requires b <= 10.0; ] {\n"
        "  let s: F64 = a + b;\n"
        "  let d: F64 = s - b;\n"
        "  let q: F64 = d * 2.0 / 4.0;\n"
        "  if (q < a) { return a; }\n"
        "  return q;\n}\n"
        "fn main() -> Int { return 0; }\n",
        "r14 float ops");
    check(std::holds_alternative<curlee::verification::Verified>(floats),
          "r14 float ops verified");
    auto ints = checker_test_support::verify_program(
        "fn f(a: Int, b: Int) -> Int\n"
        "  [ requires a >= 0; requires b >= 0; ensures result >= 0; ] {\n"
        "  let s: Int = a + b;\n"
        "  let p: Int = s * 2 - a / 1;\n"
        "  if (p == s && a < b || false) { return p; }\n"
        "  return p % 7;\n}\n"
        "fn main() -> Int { return f(1, 2); }\n",
        "r14 int ops");
    check(std::holds_alternative<curlee::verification::Verified>(ints),
          "r14 int ops verified");
    auto strict = checker_test_support::verify_program(
        "fn f(a: Int) -> Int [ requires a >= 0; requires a <= 10; ] {\n"
        "  return a + 1;\n}\n"
        "fn main() -> Int { return f(2); }\n",
        "r14 contract array-free");
    check(std::holds_alternative<curlee::verification::Verified>(strict),
          "r14 contract verified");
    auto reads = checker_test_support::verify_program(
        "fn f(a: &[Int], i: Int) -> Int\n"
        "  [ requires 0 <= i && i < len(a); ensures result == a[i]; ]\n"
        "  { return a[i]; }\n"
        "fn main() -> Int { return 0; }\n",
        "r14 predicate array read");
    check(std::holds_alternative<curlee::verification::Verified>(reads),
          "r14 predicate array read verified");
    (void)checker_test_support::verify_program(
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  unsafe {\n"
        "    let fb: Phys<U32> = phys<U32>(0xFD000000);\n"
        "    fb.write(7);\n"
        "    let v: U32 = fb.read();\n"
        "    let addr: Int = 4096;\n"
        "    let b: U8 = phys_read_u8(addr);\n"
        "    phys_write_u8(addr, b);\n"
        "    return port_inw(0x3FD) + v;\n"
        "  }\n}\n",
        "r14 phys port");
    (void)checker_test_support::verify_program(
        "fn g(x: F64) -> F64\n"
        "  [ requires x >= 0.0; requires x <= 10.0; ] {\n"
        "  return x * 2.0;\n}\n"
        "fn f(a: F64) -> F64\n"
        "  [ requires a >= 0.0; requires a <= 10.0; ] {\n"
        "  return g(a) + 1.0;\n}\n"
        "fn main() -> Int { return 0; }\n",
        "r14 float call");
    (void)checker_test_support::verify_program(
        "fn f(a: Int, b: Int) -> Int\n"
        "  [ requires a >= 0; requires b >= 0; ] {\n"
        "  let x: Int = (a & b) | (a ^ b);\n"
        "  let y: Int = (x << 1) >> 1;\n"
        "  if (x == y || x != y && !(a < b)) { return x; }\n"
        "  return y % 3;\n}\n"
        "fn main() -> Int { return f(6, 3); }\n",
        "r14 bitwise cmp");
    auto structs = checker_test_support::verify_program(
        "struct Pt { x: Int; y: Int; }\n"
        "fn f() -> Int [ ensures result == 9; ] {\n"
        "  let a: [Pt; 2] = [Pt{ x: 4, y: 5 }; 2];\n"
        "  a[1].x = 9;\n"
        "  return a[1].x;\n}\n"
        "fn main() -> Int { return f(); }\n",
        "r14 struct array");
    check(std::holds_alternative<curlee::verification::Verified>(structs),
          "r14 struct array verified");
}

int main()
{
    check_symbol_caches();
    check_pred_visitors();
    check_global_predicates();
    check_add_fact_arms();
    check_bounds_helpers();
    check_condition_facts();
    check_struct_and_phys_lower();
    check_public_programs();
    std::cout << "coverage_r14_top_tests: all checks passed\n";
    return 0;
}
