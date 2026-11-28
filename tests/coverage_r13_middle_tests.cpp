// SPDX-License-Identifier: Apache-2.0
// Coverage round 13 (middle third of checker.cpp, L3485-L6969):
// both-arm drives for lower_expr error/success arms (unary, binary,
// float-mix, Phys/PortIO/RuntimePhys, AddrOf len/call, Index),
// discharge_* diagnostic arms, check_call early exits, check_return
// with no current function, and struct-field lookup misses. Direct
// AST drives use the include-the-TU idiom (typechecker-shadowed arms
// are reachable here); surface programs re-drive success paths.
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
        fail(what);
}

#define private public
#include "../src/verification/checker.cpp"
#undef private

using namespace curlee::verification;
using curlee::parser::Expr;
using ExprNode = decltype(Expr::node);
using TK = curlee::lexer::TokenKind;
using TKind = curlee::types::TypeKind;
static Expr mk(ExprNode node)
{
    Expr e;
    e.span = curlee::source::Span{.start = 0, .end = 1};
    e.node = std::move(node);
    return e;
}
static std::unique_ptr<Expr> ptr(ExprNode node)
{
    return std::make_unique<Expr>(mk(std::move(node)));
}
static std::unique_ptr<Expr> int_p(const char* lex)
{
    return ptr(curlee::parser::IntExpr{.lexeme = lex});
}
static std::unique_ptr<Expr> bool_p(bool v)
{
    return ptr(curlee::parser::BoolExpr{.value = v});
}
static std::unique_ptr<Expr> str_p()
{
    return ptr(curlee::parser::StringExpr{.lexeme = "\"x\""});
}
static std::unique_ptr<Expr> name_p(const char* n)
{
    return ptr(curlee::parser::NameExpr{.name = n});
}
using V = curlee::verification::Verifier;
static void expect_diag(V& v, Expr e, const char* needle, const char* what)
{
    const auto r = v.lower_expr(e);
    check(std::holds_alternative<curlee::diag::Diagnostic>(r), what);
    check(std::get<curlee::diag::Diagnostic>(r).message.find(needle) !=
              std::string::npos,
          what);
}
static void expect_value(V& v, Expr e, const char* what)
{
    const auto r = v.lower_expr(e);
    check(std::holds_alternative<ExprValue>(r), what);
}
static Expr bin(TK op, std::unique_ptr<Expr> lhs, std::unique_ptr<Expr> rhs)
{
    return mk(curlee::parser::BinaryExpr{
        .op = op, .lhs = std::move(lhs), .rhs = std::move(rhs)});
}
static Expr una(TK op, std::unique_ptr<Expr> rhs)
{
    return mk(curlee::parser::UnaryExpr{.op = op, .rhs = std::move(rhs)});
}

static void check_unary_binary(V& v)
{
    expect_diag(v, una(TK::Minus, str_p()), "expects Int",
                "r13m unary diag rhs");
    expect_diag(v, una(TK::Minus, bool_p(true)),
                "unary '-' expects Int", "r13m unary minus bool");
    expect_diag(v, una(TK::Bang, int_p("1")), "unary '!' expects Bool",
                "r13m unary bang int");
    expect_diag(v, una(TK::Tilde, bool_p(false)),
                "unary '~' expects Int", "r13m unary tilde bool");
    expect_diag(v, una(TK::Plus, int_p("1")), "unsupported unary",
                "r13m unary unsupported");
    expect_value(v, una(TK::Minus, int_p("3")), "r13m unary minus int");
    expect_value(v, una(TK::Bang, bool_p(true)), "r13m unary bang bool");
    expect_diag(v, bin(TK::Plus, bool_p(true), bool_p(false)),
                "arithmetic expects Int", "r13m plus bool");
    expect_diag(v, bin(TK::Star, bool_p(true), int_p("2")),
                "'*' expects Int", "r13m star bool");
    expect_diag(v, bin(TK::Slash, bool_p(true), int_p("2")),
                "'/' expects Int", "r13m slash bool");
    expect_diag(v, bin(TK::Percent, bool_p(true), int_p("2")),
                "'%' expects Int", "r13m percent bool");
    expect_diag(v, bin(TK::Amp, bool_p(true), bool_p(false)),
                "bitwise operators expect", "r13m amp bool");
    expect_diag(v, bin(TK::EqualEqual, int_p("1"), bool_p(true)),
                "equality expects matching", "r13m eq mismatch");
    expect_diag(v, bin(TK::Less, bool_p(true), bool_p(false)),
                "comparison expects Int", "r13m less bool");
    expect_diag(v, bin(TK::AndAnd, int_p("1"), int_p("2")),
                "boolean operators expect Bool", "r13m andand int");
    expect_diag(v, bin(TK::Equal, int_p("1"), int_p("2")),
                "unsupported binary operator", "r13m binary default");
    expect_value(v, bin(TK::Plus, int_p("1"), int_p("2")), "r13m plus int");
    // Float mixed with Int, and float with unsupported operator.
    auto float_plus_int = bin(
        TK::Plus, ptr(curlee::parser::FloatExpr{.lexeme = "1.5"}), int_p("2"));
    expect_diag(v, std::move(float_plus_int),
                "cannot be combined with an", "r13m float plus int");
    auto float_amp = bin(TK::Amp,
                         ptr(curlee::parser::FloatExpr{.lexeme = "1.5"}),
                         ptr(curlee::parser::FloatExpr{.lexeme = "2.5"}));
    expect_diag(v, std::move(float_amp),
                "not supported on floating-point", "r13m float amp");
}

static void check_phys(V& v)
{
    expect_diag(v,
                mk(curlee::parser::PhysExpr{.element_kind = "U32",
                                            .lexeme = "xyz"}),
                "physical address must be a constant", "r13m phys lexeme");
    expect_diag(v,
                mk(curlee::parser::PhysExpr{.element_kind = "ZZZ",
                                            .lexeme = "4096"}),
                "unsupported Phys element kind", "r13m phys kind");
    expect_value(v,
                 mk(curlee::parser::PhysExpr{.element_kind = "U32",
                                             .lexeme = "4096"}),
                 "r13m phys ok");
    auto phys_base = [] {
        return ptr(curlee::parser::PhysExpr{.element_kind = "U32",
                                            .lexeme = "4096"});
    };
    expect_diag(v, mk(curlee::parser::PhysReadExpr{.base = str_p()}),
                "read() can only be called on a Phys",
                "r13m physread diag base");
    expect_diag(v, mk(curlee::parser::PhysReadExpr{.base = int_p("1")}),
                "read() can only be called on a Phys", "r13m physread kind");
    expect_value(v, mk(curlee::parser::PhysReadExpr{.base = phys_base()}),
                 "r13m physread ok");
    expect_diag(v,
                mk(curlee::parser::PhysWriteExpr{.base = str_p(),
                                                 .value = int_p("1")}),
                "write() can only be called on a Phys",
                "r13m physwrite diag base");
    expect_diag(v,
                mk(curlee::parser::PhysWriteExpr{.base = int_p("1"),
                                                 .value = int_p("1")}),
                "write() can only be called on a Phys", "r13m physwrite kind");
    expect_diag(v,
                mk(curlee::parser::PhysWriteExpr{.base = phys_base(),
                                                 .value = str_p()}),
                "write() value must be an integer",
                "r13m physwrite diag value");
    expect_diag(v,
                mk(curlee::parser::PhysWriteExpr{.base = name_p("nope"),
                                                 .value = int_p("1")}),
                "unknown name", "r13m physwrite unknown base");
    expect_value(v,
                 mk(curlee::parser::PhysWriteExpr{.base = phys_base(),
                                                  .value = int_p("7")}),
                 "r13m physwrite ok");
}

static void check_port_runtime(V& v)
{
    expect_diag(v,
                mk(curlee::parser::PortIOExpr{.op = "port_bogus",
                                              .port = int_p("1")}),
                "unknown port I/O builtin", "r13m port bogus");
    expect_diag(v,
                mk(curlee::parser::PortIOExpr{.op = "port_inb",
                                              .port = str_p()}),
                "port I/O address must be an Int", "r13m port diag port");
    expect_diag(v,
                mk(curlee::parser::PortIOExpr{.op = "port_inb",
                                              .port = bool_p(true)}),
                "port I/O address must be an Int", "r13m port bool port");
    expect_diag(v,
                mk(curlee::parser::PortIOExpr{.op = "port_outb",
                                              .port = int_p("0x3F8"),
                                              .value = str_p()}),
                "port I/O write value must be an integer",
                "r13m portout diag value");
    expect_diag(v,
                mk(curlee::parser::PortIOExpr{.op = "port_outb",
                                              .port = int_p("0x3F8"),
                                              .value = bool_p(true)}),
                "port I/O write value must be an integer",
                "r13m portout bool value");
    expect_value(v,
                 mk(curlee::parser::PortIOExpr{.op = "port_outb",
                                               .port = int_p("0x3F8"),
                                               .value = int_p("65")}),
                 "r13m portout ok");
    expect_value(v,
                 mk(curlee::parser::PortIOExpr{.op = "port_inb",
                                               .port = int_p("0x3F8")}),
                 "r13m portin ok");
    expect_diag(v,
                mk(curlee::parser::RuntimePhysReadExpr{.op = "phys_read_zz",
                                                       .addr = int_p("1")}),
                "unknown runtime phys read builtin", "r13m rread bogus");
    expect_diag(v,
                mk(curlee::parser::RuntimePhysReadExpr{.op = "phys_read_u8",
                                                       .addr = str_p()}),
                "runtime phys read address must be an integer",
                "r13m rread diag addr");
    expect_diag(v,
                mk(curlee::parser::RuntimePhysReadExpr{.op = "phys_read_u8",
                                                       .addr = bool_p(true)}),
                "runtime phys read address must be an integer",
                "r13m rread bool addr");
    expect_value(v,
                 mk(curlee::parser::RuntimePhysReadExpr{.op = "phys_read_u8",
                                                        .addr = int_p("16")}),
                 "r13m rread ok");
    expect_diag(v,
                mk(curlee::parser::RuntimePhysWriteExpr{
                    .op = "phys_write_zz", .addr = int_p("1"),
                    .value = int_p("1")}),
                "unknown runtime phys write builtin", "r13m rwrite bogus");
    expect_diag(v,
                mk(curlee::parser::RuntimePhysWriteExpr{
                    .op = "phys_write_u8", .addr = str_p(),
                    .value = int_p("1")}),
                "runtime phys write address must be an integer",
                "r13m rwrite diag addr");
    expect_diag(v,
                mk(curlee::parser::RuntimePhysWriteExpr{
                    .op = "phys_write_u8", .addr = bool_p(true),
                    .value = int_p("1")}),
                "runtime phys write address must be an integer",
                "r13m rwrite bool addr");
    expect_diag(v,
                mk(curlee::parser::RuntimePhysWriteExpr{
                    .op = "phys_write_u8", .addr = int_p("1"),
                    .value = str_p()}),
                "runtime phys write value must be an integer",
                "r13m rwrite diag value");
    expect_diag(v,
                mk(curlee::parser::RuntimePhysWriteExpr{
                    .op = "phys_write_u8", .addr = int_p("1"),
                    .value = bool_p(true)}),
                "runtime phys write value must be an integer",
                "r13m rwrite bool value");
    expect_value(v,
                 mk(curlee::parser::RuntimePhysWriteExpr{
                     .op = "phys_write_u8", .addr = int_p("16"),
                     .value = int_p("65")}),
                 "r13m rwrite ok");
}

static void check_index_addrof(V& v)
{
    expect_diag(v,
                mk(curlee::parser::AddrOfExpr{.target = int_p("1")}),
                "addr_of requires a fixed-size array", "r13m addrof noname");
    expect_diag(v,
                mk(curlee::parser::AddrOfExpr{.target = name_p("noarr")}),
                "addr_of requires a fixed-size array", "r13m addrof unknown");
    expect_diag(v, mk(curlee::parser::IndexExpr{.base = nullptr,
                                                .index = int_p("0")}),
                "invalid array index expression", "r13m index null");
    expect_diag(v,
                mk(curlee::parser::IndexExpr{.base = int_p("1"),
                                             .index = int_p("0")}),
                "only array bindings can be indexed", "r13m index noname");
    expect_diag(v,
                mk(curlee::parser::IndexExpr{.base = name_p("noarr"),
                                             .index = int_p("0")}),
                "unknown array", "r13m index unknown");
    // Array meta present but no array var term: second unknown arm.
    v.array_meta_.insert_or_assign(
        "ghostarr",
        ArrayMeta{.elem_kind = TKind::Int, .len = 4});
    expect_diag(v,
                mk(curlee::parser::IndexExpr{.base = name_p("ghostarr"),
                                             .index = int_p("0")}),
                "unknown array", "r13m index no term");
    // Real array: declare term, then diag-index and Bool-index arms.
    v.declare_array_var("arr", TKind::Int, 4);
    v.array_meta_.insert_or_assign(
        "arr", ArrayMeta{.elem_kind = TKind::Int,
                                               .len = 4});
    expect_diag(v,
                mk(curlee::parser::IndexExpr{.base = name_p("arr"),
                                             .index = str_p()}),
                "array index must be an Int", "r13m index diag idx");
    expect_diag(v,
                mk(curlee::parser::IndexExpr{.base = name_p("arr"),
                                             .index = bool_p(true)}),
                "array index must be an Int", "r13m index bool idx");
    expect_value(v,
                 mk(curlee::parser::IndexExpr{.base = name_p("arr"),
                                              .index = int_p("1")}),
                 "r13m index ok");
    expect_value(v,
                 mk(curlee::parser::AddrOfExpr{.target = name_p("arr")}),
                 "r13m addrof ok");
}

static void check_calls_misc(V& v)
{
    // discharge_index_obligation pushes the diagnostic (5166/5168).
    const std::size_t before = v.diags_.size();
    v.discharge_index_obligation(mk(curlee::parser::NameExpr{.name = "nope"}));
    check(v.diags_.size() == before + 1, "r13m discharge diag");
    v.discharge_index_obligation(mk(curlee::parser::IntExpr{.lexeme = "1"}));
    check(v.diags_.size() == before + 1, "r13m discharge ok");
    // discharge_struct_array_member: non-Index base returns false.
    curlee::parser::MemberExpr member;
    member.base = name_p("plain");
    member.member = "x";
    auto member_expr = mk(curlee::parser::MemberExpr{
        .base = name_p("plain"), .member = "x"});
    check(!v.discharge_struct_array_member(member_expr, member),
          "r13m discharge struct member false");
    // check_call: sig with null decl walks args and returns (6144).
    FunctionSig sig;
    sig.decl = nullptr;
    sig.params = {TKind::Int};
    v.functions_.insert_or_assign("callee_r13m", sig);
    curlee::parser::CallExpr call;
    call.callee = name_p("callee_r13m");
    call.args.push_back(mk(curlee::parser::IntExpr{.lexeme = "1"}));
    v.check_call(call);
    // check_call: arg-count mismatch walks args and returns (6228).
    curlee::parser::Function fn_decl;
    FunctionSig sig2;
    sig2.decl = &fn_decl;
    sig2.params = {TKind::Int, TKind::Int};
    v.functions_.insert_or_assign("callee2_r13m", sig2);
    curlee::parser::CallExpr call2;
    call2.callee = name_p("callee2_r13m");
    call2.args.push_back(mk(curlee::parser::IntExpr{.lexeme = "1"}));
    v.check_call(call2);
    // len() on an unknown array name (4391/4393).
    {
        curlee::parser::CallExpr len_call;
        len_call.callee = name_p("len");
        len_call.args.push_back(mk(curlee::parser::NameExpr{.name = "noarr"}));
        auto len_expr = mk(std::move(len_call));
        const auto lr = v.lower_expr(len_expr);
        check(std::holds_alternative<curlee::diag::Diagnostic>(lr),
              "r13m len unknown");
    }
    // Non-linear multiplication of two variables (3856/3858).
    v.declare_var("va", TKind::Int);
    v.declare_var("vb", TKind::Int);
    expect_diag(v, bin(TK::Star, name_p("va"), name_p("vb")),
                "non-linear multiplication", "r13m star nonlinear");
    // Global-read argument to a non-modelled callee (6183/6185).
    v.opaque_global_vars_.insert("gname");
    {
        curlee::parser::Function fn3;
        FunctionSig sig3;
        sig3.decl = &fn3;
        sig3.params = {TKind::U8};
        v.functions_.insert_or_assign("callee3_r13m", sig3);
        curlee::parser::CallExpr call3;
        call3.callee = name_p("callee3_r13m");
        call3.args.push_back(mk(curlee::parser::NameExpr{.name = "gname"}));
        v.check_call(call3);
    }
    // Short-circuit second-operand arms (3741/3950/4003/4025/3869).
    expect_diag(v,
                una(TK::Tilde,
                    ptr(curlee::parser::PhysExpr{.element_kind = "U32",
                                                 .lexeme = "4096"})),
                "unary '~' expects Int", "r13m tilde phys");
    expect_diag(v, bin(TK::Amp, int_p("1"), bool_p(true)),
                "bitwise operators expect", "r13m amp rhs bad");
    expect_diag(v, bin(TK::Less, int_p("1"), bool_p(true)),
                "comparison expects Int", "r13m less rhs bad");
    expect_diag(v, bin(TK::AndAnd, bool_p(true), int_p("1")),
                "boolean operators expect Bool", "r13m andand rhs bad");
    expect_value(v, bin(TK::Star, name_p("va"), int_p("2")),
                 "r13m star var lit");
    // discharge_struct_array_member: known non-Struct array (5192).
    {
        curlee::parser::MemberExpr mem;
        mem.base = ptr(curlee::parser::IndexExpr{.base = name_p("arr"),
                                                 .index = int_p("0")});
        mem.member = "x";
        auto mem_expr = mk(curlee::parser::MemberExpr{
            .base = ptr(curlee::parser::IndexExpr{.base = name_p("arr"),
                                                  .index = int_p("0")}),
            .member = "x"});
        check(!v.discharge_struct_array_member(mem_expr, mem),
              "r13m discharge struct nonstruct");
    }
    // Ghost snapshot lowering: value and diagnostic arms (4945).
    {
        curlee::parser::GhostLetStmt ghost;
        ghost.name = "snap_r13m";
        ghost.value = mk(curlee::parser::IntExpr{.lexeme = "7"});
        FunctionSig sig_ghost;
        sig_ghost.ghost_lets = {&ghost};
        auto ctx = v.lower_ctx_;
        v.lower_callee_snapshots(sig_ghost, ctx);
        curlee::parser::GhostLetStmt ghost_bad;
        ghost_bad.name = "snapbad_r13m";
        ghost_bad.value = mk(curlee::parser::StringExpr{.lexeme = "\"x\""});
        FunctionSig sig_ghost_bad;
        sig_ghost_bad.ghost_lets = {&ghost_bad};
        v.lower_callee_snapshots(sig_ghost_bad, ctx);
    }
    // check_return with no current function returns early (6731).
    curlee::parser::ReturnStmt ret;
    v.check_return(ret, curlee::source::Span{.start = 0, .end = 1},
                   TKind::Int);
    // Phys read/write with Group-wrapped base: kind is Phys but the
    // element kind cannot be determined (4085/4125).
    {
        auto grouped = [] {
            return ptr(curlee::parser::GroupExpr{
                .inner = ptr(curlee::parser::PhysExpr{.element_kind = "U32",
                                                      .lexeme = "4096"})});
        };
        expect_diag(v, mk(curlee::parser::PhysReadExpr{.base = grouped()}),
                    "cannot determine Phys element kind", "r13m physread elem");
        expect_diag(v,
                    mk(curlee::parser::PhysWriteExpr{.base = grouped(),
                                                     .value = int_p("1")}),
                    "cannot determine Phys element kind", "r13m physwrite elem");
    }
    // discharge_struct_array_member with Index base, unknown array.
    {
        curlee::parser::MemberExpr mem;
        mem.base = ptr(curlee::parser::IndexExpr{.base = name_p("noarr"),
                                                 .index = int_p("0")});
        mem.member = "x";
        auto mem_expr = mk(curlee::parser::MemberExpr{
            .base = ptr(curlee::parser::IndexExpr{.base = name_p("noarr"),
                                                  .index = int_p("0")}),
            .member = "x"});
        check(!v.discharge_struct_array_member(mem_expr, mem),
              "r13m discharge struct index unknown");
    }
    // Tilde on a float operand (3741 phys-kind operand arm).
    expect_diag(v,
                una(TK::Tilde, ptr(curlee::parser::FloatExpr{.lexeme = "1.5"})),
                "unary '~' expects Int", "r13m tilde float");
    // check_return: null decl walks obligations (6755); kind mismatch
    // with ensures present drains and returns (6799/6801).
    {
        FunctionSig sig_ret;
        sig_ret.decl = nullptr;
        v.current_function_ = sig_ret;
        curlee::parser::ReturnStmt ret2;
        ret2.value = mk(curlee::parser::IntExpr{.lexeme = "1"});
        v.check_return(ret2, curlee::source::Span{.start = 0, .end = 1},
                       TKind::Int);
        curlee::parser::Function fn_ret;
        fn_ret.ensures.push_back(curlee::parser::Pred{});
        FunctionSig sig_ret2;
        sig_ret2.decl = &fn_ret;
        v.current_function_ = sig_ret2;
        v.check_return(ret2, curlee::source::Span{.start = 0, .end = 1},
                       TKind::Bool);
        v.current_function_ = std::nullopt;
    }
    // Struct field lookup miss returns nullptr (6950), hit returns field.
    curlee::parser::StructDecl decl;
    curlee::parser::StructDeclField field;
    field.name = "x";
    field.type.name = "Int";
    decl.fields.push_back(field);
    check(V::find_struct_decl_field(decl, "zz") == nullptr,
          "r13m struct field miss");
    check(V::find_struct_decl_field(decl, "x") != nullptr,
          "r13m struct field hit");
    // lower_struct_literal_field with unknown field: nullopt (6969).
    curlee::parser::StructLiteralExprField lit_field;
    lit_field.name = "zz";
    lit_field.value = int_p("1");
    check(!v.lower_struct_literal_field(decl, lit_field).has_value(),
          "r13m literal field unknown");
    curlee::parser::StructLiteralExprField known_field;
    known_field.name = "x";
    known_field.value = int_p("3");
    check(v.lower_struct_literal_field(decl, known_field).has_value(),
          "r13m literal field known");
}

int main()
{
    curlee::types::TypeInfo type_info;
    V v(type_info);
    v.declare_var("arr", TKind::Int);
    check_unary_binary(v);
    check_phys(v);
    check_port_runtime(v);
    check_index_addrof(v);
    check_calls_misc(v);
    std::cout << "coverage_r13_middle_tests: all passed\n";
    return 0;
}
