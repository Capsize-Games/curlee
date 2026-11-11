// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 12 (checker branch scope, parallel slice 2):
// reachable branch arms in src/verification/checker.cpp left partial
// in the regenerated gcovr JSON (float binary ops, integer bitwise /
// comparison ops, phys/port opaque reads, loop invariants). Driven
// through the public verify API; shadowed std::visit instantiations
// and never-called functions are the sibling r12 checker slice.
#include "verification_checker_test_support.h"
#include "../src/verification/checker_call_helpers.h"
#include "../src/verification/checker_numeric.h"
using namespace checker_test_support;
namespace cd = curlee::verification::checker_detail;

static curlee::parser::Expr mk_expr(auto node)
{
    curlee::parser::Expr e;
    e.span = curlee::source::Span{.start = 0, .end = 1};
    e.node = std::move(node);
    return e;
}
static std::unique_ptr<curlee::parser::Expr> mk_ptr(auto node)
{
    return std::make_unique<curlee::parser::Expr>(mk_expr(std::move(node)));
}
static void expect(bool v, const char* what)
{
    if (!v)
        fail(what);
}
static void check_helpers_direct()
{
    using curlee::parser::CallExpr;
    using curlee::parser::MemberExpr;
    using curlee::parser::NameExpr;
    using curlee::types::TypeKind;
    CallExpr no_callee;
    expect(!cd::is_python_ffi_call(no_callee), "ffi null callee");
    CallExpr name_callee;
    name_callee.callee = mk_ptr(NameExpr{.name = "f"});
    expect(!cd::is_python_ffi_call(name_callee), "ffi name callee");
    auto ffi_call = [](const char* base, const char* member) {
        CallExpr c;
        MemberExpr m;
        m.base = mk_ptr(NameExpr{.name = base});
        m.member = member;
        c.callee = mk_ptr(std::move(m));
        return cd::is_python_ffi_call(c);
    };
    expect(ffi_call("python_ffi", "call"), "ffi python_ffi.call");
    expect(!ffi_call("python_ffi", "other"), "ffi wrong member");
    expect(!ffi_call("other", "call"), "ffi wrong base");
    expect(cd::direct_call_name(nullptr) == std::nullopt,
           "direct name null");
    auto nm = mk_expr(NameExpr{.name = "inc"});
    expect(cd::direct_call_name(&nm).value() == "inc", "direct name");
    MemberExpr mm;
    mm.base = mk_ptr(NameExpr{.name = "m"});
    mm.member = "run";
    auto mem = mk_expr(std::move(mm));
    expect(cd::direct_call_name(&mem).value() == "run", "direct member");
    auto lit = mk_expr(curlee::parser::IntExpr{.lexeme = "1"});
    expect(cd::direct_call_name(&lit) == std::nullopt, "direct other");
    curlee::parser::Function fn;
    expect(!cd::has_signature_contracts(fn), "no contracts");
    fn.fuel_bound = curlee::parser::Pred{};
    expect(cd::has_signature_contracts(fn), "fuel contract");
    expect(cd::is_widening_unsigned(TypeKind::U8), "widen u8");
    expect(cd::is_widening_unsigned(TypeKind::U64), "widen u64");
    expect(!cd::is_widening_unsigned(TypeKind::Int), "widen int no");
    expect(cd::has_range_fact(TypeKind::U32), "range u32");
    expect(!cd::has_range_fact(TypeKind::U64), "range u64 no");
    expect(cd::unsigned_max_value_decimal(TypeKind::U8) == "255",
           "max u8");
    expect(cd::unsigned_max_value_decimal(TypeKind::U16) == "65535",
           "max u16");
    expect(cd::unsigned_max_value_decimal(TypeKind::U32) ==
               "4294967295",
           "max u32");
    expect(cd::unsigned_max_value_decimal(TypeKind::Int) ==
               "18446744073709551615",
           "max default");
    expect(cd::range_fact_kind_for_tag("U8") == TypeKind::U8, "tag u8");
    expect(cd::range_fact_kind_for_tag("w") == TypeKind::U16, "tag w");
    expect(cd::range_fact_kind_for_tag("l") == TypeKind::U32, "tag l");
    expect(cd::range_fact_kind_for_tag("b") == TypeKind::U8, "tag b");
    expect(cd::range_fact_kind_for_tag("U64") == std::nullopt,
           "tag u64 none");
    expect(cd::range_fact_kind_for_tag("zz") == std::nullopt,
           "tag junk none");
    expect(cd::fits_unsigned_kind(255, TypeKind::U8), "fits u8 edge");
    expect(!cd::fits_unsigned_kind(256, TypeKind::U8), "fits u8 over");
    expect(cd::fits_unsigned_kind(65535, TypeKind::U16), "fits u16");
    expect(!cd::fits_unsigned_kind(65536, TypeKind::U16),
           "fits u16 over");
    expect(cd::fits_unsigned_kind(100, TypeKind::U64), "fits u64");
    curlee::parser::ArrayLiteralExpr empty_arr;
    expect(!cd::any_array_list_element(
               empty_arr, [](const curlee::parser::Expr&) {
                   return true;
               }),
           "any empty list");
    curlee::parser::ArrayLiteralExpr list_arr;
    list_arr.list_elements.push_back(
        mk_expr(curlee::parser::IntExpr{.lexeme = "3"}));
    expect(cd::any_array_list_element(
               list_arr, [](const curlee::parser::Expr& e) {
                   const auto* i =
                       std::get_if<curlee::parser::IntExpr>(&e.node);
                   return i != nullptr && i->lexeme == "3";
               }),
           "any list hit");
}

static void expect_verified(std::string_view src, const char* what)
{
    const auto r = verify_program(src, what);
    if (!std::holds_alternative<curlee::verification::Verified>(r))
    {
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(r))
            std::cerr << "diag: " << d.message << "\n";
        fail(std::string("expected Verified: ") + what);
    }
}
static void expect_diag(std::string_view src, const char* what,
                        std::string_view needle)
{
    const auto r = verify_program(src, what);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(r))
        fail(std::string("expected diagnostics: ") + what);
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(r))
        std::cerr << "diag: " << d.message << "\n";
    if (!has_message_substr(
            std::get<std::vector<curlee::diag::Diagnostic>>(r), needle))
        fail(std::string("expected diag containing needle: ") + what);
}

static void check_float_ops()
{
    expect_verified(
        "fn m(a: F64, b: F64) -> F64\n"
        "  [ requires a >= 0.0 && a <= 10.0;\n"
        "    requires b >= 1.0 && b <= 10.0;\n"
        "    ensures result >= 0.0; ] {\n"
        "  return a * 2.0;\n}\n",
        "r12 float star");
    expect_verified(
        "fn m(a: F64, b: F64) -> F64\n"
        "  [ requires a >= 0.0 && a <= 10.0;\n"
        "    requires b >= 1.0 && b <= 10.0;\n"
        "    ensures result >= 0.0; ] {\n"
        "  return a / 2.0;\n}\n",
        "r12 float slash");
    expect_verified(
        "fn m(a: F64, b: F64) -> F64\n"
        "  [ requires a >= 0.0 && a <= 100.0;\n"
        "    requires b >= 0.0 && b <= 100.0;\n"
        "    ensures result >= 0.0 && result <= 100.0; ] {\n"
        "  if (a == b) { return a; }\n"
        "  if (a != b) { return b; }\n"
        "  return a;\n}\n",
        "r12 float equality");
    expect_verified(
        "fn m(a: F64, b: F64) -> F64\n"
        "  [ requires a >= 0.0 && a <= 100.0;\n"
        "    requires b >= 0.0 && b <= 100.0;\n"
        "    ensures result >= 0.0 && result <= 100.0; ] {\n"
        "  if (a > b) { return a; }\n"
        "  return b;\n}\n",
        "r12 float greater");
}

static void check_int_ops()
{
    expect_verified(
        "fn m(a: Int, b: Int) -> Int\n"
        "  [ requires a >= 0 && a <= 15;\n"
        "    requires b >= 0 && b <= 15;\n"
        "    ensures result >= 0; ] {\n"
        "  return (a & b) ^ (a << 1);\n}\n",
        "r12 int bitwise");
    expect_verified(
        "fn m(a: Int, b: Int) -> Int\n"
        "  [ requires a >= 0 && b >= 0; requires a > b || a == b;\n"
        "    ensures result >= 0; ] {\n"
        "  if (a > b) { return a; }\n"
        "  return b;\n}\n",
        "r12 int greater oror");
}

static void check_phys_port()
{
    expect_diag(
        "fn main(pm: cap phys.mem) -> U32 {\n"
        "  unsafe {\n"
        "    let v: U32 where v > 0 = phys_read_u32(4096);\n"
        "    return v;\n  }\n}\n",
        "r12 phys_read_u32 refinement",
        "cannot prove refinement on opaque MMIO read value");
    expect_diag(
        "fn f(pm: cap phys.mem) -> U8 [ ensures result > 0; ] {\n"
        "  unsafe {\n"
        "    return port_inb(0x60);\n  }\n}\n"
        "fn main() -> Int { return 0; }\n",
        "r12 port_inb ensures",
        "cannot prove ensures on opaque port I/O read result");
}

static void check_loops_calls()
{
    expect_verified(
        "fn main(n: Int) -> Int [ requires n >= 0; requires n <= 5;\n"
        "    ensures result <= 5; fuel 500; ] {\n"
        "  let i: Int = 0;\n"
        "  while (i < n)\n"
        "    [ invariant 0 <= i && i <= n; decreases n - i; ]\n"
        "  { i = i + 1; }\n"
        "  return i;\n}\n",
        "r12 while invariant");
    expect_verified(
        "fn inc(v: Int) -> Int [ requires v >= 0; ensures result == v + 1; ] {\n"
        "  return v + 1;\n}\n"
        "fn main() -> Int [ ensures result == 1; ] {\n"
        "  let r: Int = inc(0);\n  return r;\n}\n",
        "r12 call ensures");
    expect_diag(
        "fn inc(v: Int) -> Int [ requires v > 0; ensures result > v; ] {\n"
        "  return v + 1;\n}\n"
        "fn main() -> Int { let r: Int = inc(0);\n  return r; }\n",
        "r12 call requires violated", "requires clause not satisfied");
}

int main()
{
    check_helpers_direct();
    check_float_ops();
    check_int_ops();
    check_phys_port();
    check_loops_calls();
    std::cout << "coverage_r12_branches_tests: all passed\n";
    return 0;
}
