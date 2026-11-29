// SPDX-License-Identifier: Apache-2.0
// Coverage round 13 (middle third of checker.cpp, L3485-L6969):
// both-arm drives for lower_expr error/success arms (unary, binary,
// float-mix, Phys/PortIO/RuntimePhys, AddrOf len/call, Index),
// discharge_* diagnostic arms, check_call early exits, check_return
// with no current function, and struct-field lookup misses. Direct
// AST drives use the include-the-TU idiom (typechecker-shadowed arms
// are reachable here); surface programs re-drive success paths.
#include <cstdint>
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_set>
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

static void check_ptr_provenance()
{
    // Issue #340, slice 1: `addr_of` provenance tracking and the
    // same-object byte-range deref obligation. Each scenario uses a fresh
    // Verifier so facts established for one shape cannot leak into another.
    curlee::types::TypeInfo type_info;
    const curlee::source::Span s{.start = 0, .end = 1};
    auto seed_array = [](V& target, const char* arr, TKind kind,
                         std::uint64_t len, std::uint64_t id)
    {
        target.array_meta_.insert_or_assign(
            arr, ArrayMeta{.elem_kind = kind, .len = len, .binding_id = id});
    };
    auto track_aof = [](V& target, const char* bind, const char* arr)
    {
        curlee::parser::AddrOfExpr aof;
        aof.target = name_p(arr);
        Expr src = mk(std::move(aof));
        target.track_addr_assignment(bind, src);
    };
    auto seed_eq_base = [](V& target, const char* bind, const z3::expr& base)
    {
        z3::expr sym = target.solver_.context().int_const(bind);
        target.lower_ctx_.int_vars.insert_or_assign(bind, sym);
        target.facts_.push_back(sym == base);
        return sym;
    };
    auto read_pa = []()
    {
        return mk(curlee::parser::RuntimePhysReadExpr{.op = "phys_read_u8",
                                                     .addr = name_p("pa")});
    };
    // Seed and track: `pa` addresses `pq: [U8; 16]`.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        check(v.addr_provenance_.contains("pa"), "r13m prov insert");
        seed_eq_base(v, "pa", v.addr_of_const("pq", 41));
        expect_value(v, read_pa(), "r13m prov deref ok");
        check(v.diags_.empty(), "r13m prov deref clean");
    }
    // Alias chains keep the object; re-tracking from a plain value erases.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        Expr alias = mk(curlee::parser::NameExpr{.name = "pa"});
        v.track_addr_assignment("pb", alias);
        check(v.addr_provenance_.contains("pb"), "r13m prov alias");
        Expr plain = mk(curlee::parser::IntExpr{.lexeme = "7"});
        v.track_addr_assignment("pa", plain);
        check(!v.addr_provenance_.contains("pa"), "r13m prov erase");
    }
    // Offset chains keep the object; anything else erases.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        v.track_addr_assignment("pc", bin(TK::Plus, name_p("pa"), int_p("1")));
        check(v.addr_provenance_.contains("pc"), "r13m prov plus lhs");
        v.track_addr_assignment("pd", bin(TK::Plus, int_p("1"), name_p("pa")));
        check(v.addr_provenance_.contains("pd"), "r13m prov plus rhs");
        v.track_addr_assignment("pe", bin(TK::Minus, name_p("pa"), int_p("1")));
        check(v.addr_provenance_.contains("pe"), "r13m prov minus");
        v.track_addr_assignment("pf", bin(TK::Amp, name_p("pa"), int_p("255")));
        check(!v.addr_provenance_.contains("pf"), "r13m prov erase amp");
        Expr neg = mk(curlee::parser::UnaryExpr{.op = TK::Minus,
                                               .rhs = name_p("pa")});
        v.track_addr_assignment("pg", neg);
        check(!v.addr_provenance_.contains("pg"), "r13m prov erase unary");
        curlee::parser::GroupExpr grp;
        grp.inner = name_p("pa");
        v.track_addr_assignment("ph", mk(std::move(grp)));
        check(v.addr_provenance_.contains("ph"), "r13m prov group");
    }
    // Shapes with no object erase: nulls, non-names, unknown arrays,
    // slices, boxes, struct elements, overflowed sizes, missing names,
    // null binary operands.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        Expr null_target =
            mk(curlee::parser::AddrOfExpr{.target = nullptr});
        v.track_addr_assignment("n1", null_target);
        Expr noname = mk(curlee::parser::AddrOfExpr{.target = int_p("1")});
        v.track_addr_assignment("n2", noname);
        track_aof(v, "n3", "nope");
        curlee::parser::AddrOfExpr grouped;
        {
            curlee::parser::GroupExpr outer;
            outer.inner = nullptr;
            grouped.target =
                std::make_unique<Expr>(mk(std::move(outer)));
        }
        Expr grouped_e = mk(std::move(grouped));
        v.track_addr_assignment("n4", grouped_e);
        curlee::parser::GroupExpr null_grp;
        null_grp.inner = nullptr;
        v.track_addr_assignment("n5", mk(std::move(null_grp)));
        curlee::parser::BinaryExpr null_lhs;
        null_lhs.op = TK::Plus;
        null_lhs.lhs = nullptr;
        null_lhs.rhs = name_p("pa");
        v.track_addr_assignment("n6", mk(std::move(null_lhs)));
        Expr missing = mk(curlee::parser::NameExpr{.name = "ghost_xyz"});
        v.track_addr_assignment("n7", missing);
        curlee::parser::BinaryExpr plus_null_rhs;
        plus_null_rhs.op = TK::Plus;
        plus_null_rhs.lhs = int_p("1");
        plus_null_rhs.rhs = nullptr;
        v.track_addr_assignment("n8", mk(std::move(plus_null_rhs)));
        v.track_addr_assignment("n9", bin(TK::Minus, int_p("1"), name_p("pa")));
        curlee::parser::AddrOfExpr grouped_ok;
        curlee::parser::GroupExpr inner_ok;
        inner_ok.inner = name_p("pq");
        grouped_ok.target = std::make_unique<Expr>(mk(std::move(inner_ok)));
        v.track_addr_assignment("g10", mk(std::move(grouped_ok)));
        check(v.addr_provenance_.contains("g10"), "r13m prov group unwrap");
        for (const char* n : {"n1", "n2", "n3", "n4", "n5", "n6", "n7", "n8",
                              "n9"})
        {
            check(!v.addr_provenance_.contains(n), "r13m prov null arm");
        }
        v.array_meta_.insert_or_assign(
            "sl", ArrayMeta{.elem_kind = TKind::U8,
                            .len = 0,
                            .symbolic_len = v.solver_.context().int_const("slen"),
                            .binding_id = 42});
        track_aof(v, "s1", "sl");
        v.array_meta_.insert_or_assign(
            "bx", ArrayMeta{.elem_kind = TKind::U8, .len = 4, .binding_id = 43});
        v.array_meta_.at("bx").is_box = true;
        track_aof(v, "s2", "bx");
        v.array_meta_.insert_or_assign(
            "st", ArrayMeta{.elem_kind = TKind::Struct, .len = 4, .binding_id = 44});
        track_aof(v, "s3", "st");
        v.array_meta_.insert_or_assign(
            "hg", ArrayMeta{.elem_kind = TKind::U64,
                            .len = 18446744073709551615ULL,
                            .binding_id = 45});
        track_aof(v, "s4", "hg");
        for (const char* n : {"s1", "s2", "s3", "s4"})
        {
            check(!v.addr_provenance_.contains(n), "r13m prov meta arm");
        }
    }
    // Element widths and access widths cover every admitted kind.
    {
        V v(type_info);
        check(v.addr_elem_byte_size(TKind::U8).value_or(0) == 1, "r13m width u8");
        check(v.addr_elem_byte_size(TKind::U16).value_or(0) == 2, "r13m width u16");
        check(v.addr_elem_byte_size(TKind::U32).value_or(0) == 4, "r13m width u32");
        check(v.addr_elem_byte_size(TKind::U64).value_or(0) == 8, "r13m width u64");
        check(v.addr_elem_byte_size(TKind::Int).value_or(0) == 8, "r13m width int");
        check(v.addr_elem_byte_size(TKind::F32).value_or(0) == 4, "r13m width f32");
        check(v.addr_elem_byte_size(TKind::F64).value_or(0) == 8, "r13m width f64");
        check(!v.addr_elem_byte_size(TKind::Struct).has_value(), "r13m width struct");
        check(!v.addr_elem_byte_size(TKind::Bool).has_value(), "r13m width bool");
        check(v.phys_access_width("U8") == 1, "r13m access u8");
        check(v.phys_access_width("U16") == 2, "r13m access u16");
        check(v.phys_access_width("U32") == 4, "r13m access u32");
        check(v.phys_access_width("U64") == 8, "r13m access u64");
    }
    // A constant out-of-bounds read records the object diagnostic and
    // lowering continues with the value, exactly like an out-of-bounds
    // array index.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        z3::expr base = v.addr_of_const("pq", 41);
        seed_eq_base(v, "pa", base + 16);
        const std::size_t before = v.diags_.size();
        expect_value(v, read_pa(), "r13m prov oob read lowers");
        check(v.diags_.size() == before + 1, "r13m prov oob read diag");
        check(v.diags_.back().message.find(
                  "physical memory read out of bounds for 'pq' (object size 16 bytes)") !=
                  std::string::npos,
              "r13m prov oob read text");
    }
    // A constant out-of-bounds write records the write diagnostic.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        z3::expr base = v.addr_of_const("pq", 41);
        seed_eq_base(v, "pa", base + 16);
        Expr w = mk(curlee::parser::RuntimePhysWriteExpr{.op = "phys_write_u8",
                                                         .addr = name_p("pa"),
                                                         .value = int_p("1")});
        const std::size_t before = v.diags_.size();
        expect_value(v, std::move(w), "r13m prov oob write lowers");
        check(v.diags_.size() == before + 1, "r13m prov oob write diag");
        check(v.diags_.back().message.find(
                  "physical memory write out of bounds for 'pq' (object size 16 bytes)") !=
                  std::string::npos,
              "r13m prov oob write text");
    }
    // An erased address stays trusted: no obligation, no diagnostic.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        Expr lit = mk(curlee::parser::RuntimePhysReadExpr{.op = "phys_read_u8",
                                                          .addr = int_p("16")});
        expect_value(v, std::move(lit), "r13m prov erased ok");
    }
    // A solver-unknown answer fails closed with the unknown diagnostic.
    {
        V v(type_info);
        z3::params p(v.solver_.context());
        p.set("rlimit", static_cast<unsigned>(1));
        v.solver_.solver_.set(p);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        z3::expr base = v.addr_of_const("pq", 41);
        seed_eq_base(v, "pa", base);
        z3::expr goal = v.solver_.context().bool_val(true);
        for (int i = 0; i < 200; ++i)
        {
            z3::expr xi = v.solver_.context().int_const(
                ("gap_n" + std::to_string(i)).c_str());
            goal = goal && ((xi * xi) == (i + 1));
        }
        v.facts_.push_back(goal);
        const std::size_t before = v.diags_.size();
        expect_value(v, read_pa(), "r13m prov unknown lowers");
        check(v.diags_.size() == before + 1, "r13m prov unknown diag");
        check(v.diags_.back().message.find("solver returned unknown") !=
                  std::string::npos,
              "r13m prov unknown suffix");
    }
    // In a single-pass loop body the proven access is recorded for the
    // strict-loops consumer, exactly like an array index access.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        seed_eq_base(v, "pa", v.addr_of_const("pq", 41));
        v.single_pass_depth_ = 1;
        expect_value(v, read_pa(), "r13m prov single pass lowers");
        check(!v.unproven_array_accesses_.empty(), "r13m prov single pass tracked");
    }
    // The cost-model re-lowering suppresses the obligation entirely.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        z3::expr base = v.addr_of_const("pq", 41);
        seed_eq_base(v, "pa", base + 16);
        v.bounds_check_enabled_ = false;
        expect_value(v, read_pa(), "r13m prov cost model silent");
        check(v.diags_.empty(), "r13m prov cost model clean");
    }
    // The obligation walk discharges a deref that is never lowered for a
    // value, in both the diagnostic and the clean case.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        Expr bad = mk(curlee::parser::RuntimePhysReadExpr{.op = "phys_read_u8",
                                                          .addr = str_p()});
        const std::size_t before = v.diags_.size();
        v.walk_expr_for_obligations(bad);
        check(v.diags_.size() == before + 1, "r13m prov walk diag");
        check(v.diags_.back().message.find("must be an integer") !=
                  std::string::npos,
              "r13m prov walk diag text");
    }
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        seed_eq_base(v, "pa", v.addr_of_const("pq", 41));
        v.walk_expr_for_obligations(read_pa());
        check(v.diags_.empty(), "r13m prov walk clean");
    }
    // A statement-position write discharges exactly once: directly in the
    // default mode, and through the walk under `strict_overflow`.
    {
        V v(type_info);
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        z3::expr base = v.addr_of_const("pq", 41);
        seed_eq_base(v, "pa", base + 16);
        curlee::parser::ExprStmt stmt;
        stmt.expr = mk(curlee::parser::RuntimePhysWriteExpr{.op = "phys_write_u8",
                                                            .addr = std::make_unique<Expr>(bin(TK::Plus, name_p("pa"), int_p("0"))),
                                                            .value = int_p("1")});
        v.check_stmt_node(stmt, s, TKind::Unit);
        check(v.diags_.size() == 1, "r13m prov stmt once");
        check(v.diags_.back().message.find(
                  "physical memory write out of bounds for 'pq'") !=
                  std::string::npos,
              "r13m prov stmt text");
    }
    {
        V v(type_info);
        v.strict_overflow_active_ = true;
        seed_array(v, "pq", TKind::U8, 16, 41);
        track_aof(v, "pa", "pq");
        z3::expr base = v.addr_of_const("pq", 41);
        seed_eq_base(v, "pa", base + 16);
        curlee::parser::ExprStmt stmt;
        stmt.expr = mk(curlee::parser::RuntimePhysWriteExpr{.op = "phys_write_u8",
                                                            .addr = std::make_unique<Expr>(bin(TK::Plus, name_p("pa"), int_p("0"))),
                                                            .value = int_p("1")});
        v.check_stmt_node(stmt, s, TKind::Unit);
        std::size_t oob_count = 0;
        for (const auto& d : v.diags_)
        {
            if (d.message.find("physical memory write out of bounds for 'pq'") !=
                std::string::npos)
            {
                ++oob_count;
            }
        }
        check(oob_count == 1, "r13m prov stmt strict once");
    }
}


static curlee::parser::Expr ptr_of_p(const char* arr)
{
    curlee::parser::PtrOfExpr node;
    node.target = name_p(arr);
    return mk(std::move(node));
}

static curlee::parser::Expr ptr_read_p(std::unique_ptr<Expr> base)
{
    curlee::parser::PtrReadExpr node;
    node.base = std::move(base);
    return mk(std::move(node));
}

static Expr name_e(const char* n)
{
    return mk(curlee::parser::NameExpr{.name = n});
}

static void check_ptr_fragment()
{
    // Issue #340: `Ptr<T>` provenance, formation, reads, identity and
    // expiry, driven directly against the Verifier (type-checker-shadowed
    // defensive arms are reachable here).
    curlee::types::TypeInfo type_info;
    const curlee::source::Span s{.start = 0, .end = 1};

    // Element sizes cover every fragment kind; Int falls through to 8.
    check(V::ptr_elem_size(TKind::U8) == 1, "ptr size u8");
    check(V::ptr_elem_size(TKind::U16) == 2, "ptr size u16");
    check(V::ptr_elem_size(TKind::U32) == 4, "ptr size u32");
    check(V::ptr_elem_size(TKind::U64) == 8, "ptr size u64");
    check(V::ptr_elem_size(TKind::Int) == 8, "ptr size int");

    auto seed_ptr_array = [](V& target, const char* arr, TKind kind,
                             std::uint64_t len, std::uint64_t id)
    {
        target.array_meta_.insert_or_assign(
            arr, ArrayMeta{.elem_kind = kind, .len = len, .binding_id = id});
    };
    auto track_ptr = [](V& target, const char* bind, const char* arr)
    {
        Expr src = ptr_of_p(arr);
        target.track_ptr_assignment(bind, src);
    };

    // Resolution failures: every unresolvable shape yields no entry.
    {
        V v(type_info);
        curlee::parser::GroupExpr null_grp;
        null_grp.inner = nullptr;
        check(!v.ptr_provenance_of(mk(std::move(null_grp))).has_value(),
              "ptr prov group null");
        curlee::parser::PtrOfExpr null_of;
        null_of.target = nullptr;
        check(!v.ptr_provenance_of(mk(std::move(null_of))).has_value(),
              "ptr prov of null");
        curlee::parser::PtrOfExpr inner_null;
        {
            curlee::parser::GroupExpr g;
            g.inner = nullptr;
            inner_null.target =
                std::make_unique<Expr>(mk(std::move(g)));
        }
        check(!v.ptr_provenance_of(mk(std::move(inner_null))).has_value(),
              "ptr prov inner null");
        curlee::parser::PtrOfExpr non_name;
        non_name.target = int_p("1");
        check(!v.ptr_provenance_of(mk(std::move(non_name))).has_value(),
              "ptr prov non name");
        check(!v.ptr_provenance_of(ptr_of_p("ghost_xyz")).has_value(),
              "ptr prov meta miss");
        check(!v.ptr_provenance_of(mk(curlee::parser::IntExpr{.lexeme = "3"}))
                   .has_value(),
              "ptr prov int shape");
        check(!v.ptr_provenance_of(bin(TK::Star, name_p("p"), int_p("1")))
                   .has_value(),
              "ptr prov star");
        curlee::parser::BinaryExpr null_lhs;
        null_lhs.op = TK::Plus;
        null_lhs.lhs = nullptr;
        null_lhs.rhs = name_p("p");
        check(!v.ptr_provenance_of(mk(std::move(null_lhs))).has_value(),
              "ptr prov null lhs");
        curlee::parser::BinaryExpr null_rhs;
        null_rhs.op = TK::Minus;
        null_rhs.lhs = name_p("p");
        null_rhs.rhs = nullptr;
        check(!v.ptr_provenance_of(mk(std::move(null_rhs))).has_value(),
              "ptr prov null rhs");
        // Borrowed slices, Box arrays and non-scalar elements carry no
        // element provenance.
        v.array_meta_.insert_or_assign(
            "sl", ArrayMeta{.elem_kind = TKind::U8,
                            .len = 0,
                            .symbolic_len = v.solver_.context().int_const("slen"),
                            .binding_id = 7});
        check(!v.ptr_provenance_of(ptr_of_p("sl")).has_value(),
              "ptr prov slice");
        v.array_meta_.insert_or_assign(
            "bx", ArrayMeta{.elem_kind = TKind::U8,
                            .len = 4,
                            .binding_id = 8,
                            .is_box = true});
        check(!v.ptr_provenance_of(ptr_of_p("bx")).has_value(),
              "ptr prov box");
        seed_ptr_array(v, "st", TKind::Struct, 2, 9);
        check(!v.ptr_provenance_of(ptr_of_p("st")).has_value(),
              "ptr prov struct elem");
        // Minus with an unresolvable left side is not a k-plus-pointer.
        check(!v.ptr_provenance_of(bin(TK::Minus, name_p("ghost_x"), int_p("1")))
                   .has_value(),
              "ptr prov minus no lhs");
    }

    // Successful resolution, tracking, aliasing and arithmetic.
    {
        V v(type_info);
        seed_ptr_array(v, "pq", TKind::U8, 16, 41);
        track_ptr(v, "pa", "pq");
        check(v.ptr_provenance_.contains("pa"), "ptr track insert");
        auto prov = v.ptr_provenance_of(mk(curlee::parser::NameExpr{.name = "pa"}));
        check(prov.has_value() && prov->binding_id == 41 && prov->num_elems == 16,
              "ptr prov name");
        // k + p resolves through the right side.
        auto kplus = v.ptr_provenance_of(bin(TK::Plus, int_p("3"), name_p("pa")));
        check(kplus.has_value(), "ptr prov k plus");
        // Unresolvable right side erases.
        check(!v.ptr_provenance_of(bin(TK::Plus, int_p("3"), name_p("ghost_y")))
                   .has_value(),
              "ptr prov k plus miss");
        // Unlowerable left side erases.
        check(!v.ptr_provenance_of(bin(TK::Plus, name_p("ghost_z"), name_p("pa")))
                   .has_value(),
              "ptr prov k plus lhs fail");
        // A failing right side erases.
        check(!v.ptr_provenance_of(bin(TK::Plus, name_p("pa"), name_p("ghost_w")))
                   .has_value(),
              "ptr prov rhs fail");
        // Erasing assignment drops the entry.
        v.track_ptr_assignment("pa", mk(curlee::parser::IntExpr{.lexeme = "5"}));
        check(!v.ptr_provenance_.contains("pa"), "ptr track erase");
        // lookup_var lowers a tracked name to a Ptr-kind value.
        track_ptr(v, "pb", "pq");
        auto found = v.lookup_var("pb");
        check(found.has_value() && found->kind == TKind::Ptr, "ptr lookup");
        check(!v.lookup_var("ghost_q").has_value(), "ptr lookup miss");
    }

    // require_ptr_provenance: joins erase, dead objects error.
    {
        V v(type_info);
        seed_ptr_array(v, "pq", TKind::U8, 16, 41);
        const std::size_t before = v.diags_.size();
        check(!v.require_ptr_provenance(name_e("pa"), s, "read of").has_value(),
              "ptr require join");
        check(v.diags_.size() == before + 1, "ptr require join diag");
        check(v.diags_.back().message.find("re-derive") != std::string::npos,
              "ptr require join text");
        track_ptr(v, "pa", "pq");
        v.dead_ptr_objects_.insert(41);
        check(!v.require_ptr_provenance(name_e("pa"), s, "read of").has_value(),
              "ptr require dead");
        check(v.diags_.back().message.find("outlives its owner") != std::string::npos,
              "ptr require dead text");
        // The cost-model pricing path stays silent.
        v.bounds_check_enabled_ = false;
        const std::size_t quiet = v.diags_.size();
        check(!v.require_ptr_provenance(name_e("ghost_n"), s, "read of").has_value(),
              "ptr require quiet");
        check(v.diags_.size() == quiet, "ptr require quiet diag");
        v.bounds_check_enabled_ = true;
    }

    // Lowering arms: defensive shapes fail closed with diagnostics.
    {
        V v(type_info);
        seed_ptr_array(v, "pq", TKind::U8, 16, 41);
        curlee::parser::PtrOfExpr null_of;
        null_of.target = nullptr;
        expect_diag(v, mk(std::move(null_of)), "missing pointer target",
                    "ptr lower of null");
        curlee::parser::PtrOfExpr inner_null;
        {
            curlee::parser::GroupExpr g;
            g.inner = nullptr;
            inner_null.target =
                std::make_unique<Expr>(mk(std::move(g)));
        }
        expect_diag(v, mk(std::move(inner_null)), "missing pointer target",
                    "ptr lower of inner null");
        curlee::parser::PtrOfExpr non_name;
        non_name.target = int_p("1");
        expect_diag(v, mk(std::move(non_name)),
                    "ptr_of requires a fixed-size array binding",
                    "ptr lower of non name");
        expect_diag(v, ptr_of_p("ghost_m"),
                    "ptr_of requires a fixed-size array binding",
                    "ptr lower of meta miss");
        // A good construction lowers to a Ptr-kind value.
        auto good = v.lower_expr(ptr_of_p("pq"));
        check(std::holds_alternative<ExprValue>(good), "ptr lower of ok");
        check(std::get<ExprValue>(good).kind == TKind::Ptr, "ptr lower of kind");
        // Reads.
        curlee::parser::PtrReadExpr null_rd;
        null_rd.base = nullptr;
        expect_diag(v, mk(std::move(null_rd)), "missing pointer read base",
                    "ptr lower read null");
        Expr bad_read = ptr_read_p(name_p("ghost_r"));
        const std::size_t before = v.diags_.size();
        auto bad_res = v.lower_expr(bad_read);
        check(std::holds_alternative<ExprValue>(bad_res), "ptr read fail value");
        check(v.diags_.size() == before + 1, "ptr read fail diag");
        track_ptr(v, "pa", "pq");
        auto ok_read = v.lower_expr(ptr_read_p(name_p("pa")));
        check(std::holds_alternative<ExprValue>(ok_read), "ptr read ok");
        check(std::get<ExprValue>(std::move(ok_read)).kind == TKind::Int,
              "ptr read kind");
        // Addresses.
        curlee::parser::PtrAddrExpr null_ad;
        null_ad.base = nullptr;
        expect_diag(v, mk(std::move(null_ad)), "missing pointer address base",
                    "ptr lower addr null");
        Expr bad_addr = mk(curlee::parser::PtrAddrExpr{.base = name_p("ghost_a")});
        const std::size_t before_a = v.diags_.size();
        auto bad_a = v.lower_expr(bad_addr);
        check(std::holds_alternative<ExprValue>(bad_a), "ptr addr fail value");
        check(v.diags_.size() == before_a + 1, "ptr addr fail diag");
        auto ok_addr = v.lower_expr(mk(curlee::parser::PtrAddrExpr{.base = name_p("pa")}));
        check(std::holds_alternative<ExprValue>(ok_addr), "ptr addr ok");
    }

    // Pointer binary lowering: offsets, difference and identity.
    {
        V v(type_info);
        seed_ptr_array(v, "pq", TKind::U8, 16, 41);
        seed_ptr_array(v, "pr", TKind::U8, 16, 42);
        track_ptr(v, "pa", "pq");
        track_ptr(v, "pb", "pr");
        auto is_kind = [](V& vv, Expr e, TKind k, const char* what)
        {
            auto r = vv.lower_expr(e);
            check(std::holds_alternative<ExprValue>(r), what);
            check(std::get<ExprValue>(r).kind == k, what);
        };
        // A dead object resolves (its entry is still tracked) but fails
        // the liveness check, failing the whole operand closed with a
        // value of the right kind. (An erased name fails earlier, in
        // operand lowering, before the pointer path is reached.)
        v.dead_ptr_objects_.insert(41);
        is_kind(v, bin(TK::Plus, name_p("pa"), int_p("1")), TKind::Ptr,
                "ptr bin lhs fail");
        is_kind(v, bin(TK::Plus, int_p("1"), name_p("pa")), TKind::Ptr,
                "ptr bin rhs fail");
        is_kind(v, bin(TK::EqualEqual, name_p("pb"), name_p("pa")), TKind::Bool,
                "ptr bin rhs fail eq");
        v.dead_ptr_objects_.clear();
        // Cross-object difference and comparison.
        const std::size_t before = v.diags_.size();
        is_kind(v, bin(TK::Minus, name_p("pa"), name_p("pb")), TKind::Int,
                "ptr bin cross diff");
        check(v.diags_.back().message.find("cannot subtract pointers into different objects") !=
                  std::string::npos,
              "ptr bin cross diff text");
        is_kind(v, bin(TK::EqualEqual, name_p("pa"), name_p("pb")), TKind::Bool,
                "ptr bin cross eq");
        check(v.diags_.back().message.find("cannot compare pointers into different objects") !=
                  std::string::npos,
              "ptr bin cross eq text");
        check(v.diags_.size() == before + 2, "ptr bin cross diags");
        // Same-object difference, equality and inequality.
        is_kind(v, bin(TK::Minus, name_p("pa"), name_p("pa")), TKind::Int,
                "ptr bin same diff");
        is_kind(v, bin(TK::EqualEqual, name_p("pa"), name_p("pa")), TKind::Bool,
                "ptr bin same eq");
        is_kind(v, bin(TK::BangEqual, name_p("pa"), name_p("pa")), TKind::Bool,
                "ptr bin same ne");
        // Element offsets in both orders; formation failure records.
        is_kind(v, bin(TK::Plus, name_p("pa"), int_p("3")), TKind::Ptr,
                "ptr bin plus");
        is_kind(v, bin(TK::Minus, name_p("pa"), int_p("3")), TKind::Ptr,
                "ptr bin minus");
        is_kind(v, bin(TK::Plus, int_p("3"), name_p("pa")), TKind::Ptr,
                "ptr bin k plus");
        const std::size_t before_f = v.diags_.size();
        is_kind(v, bin(TK::Plus, name_p("pa"), int_p("100")), TKind::Ptr,
                "ptr bin formation fail");
        check(v.diags_.size() == before_f + 1, "ptr bin formation diag");
        check(v.diags_.back().message.find("pointer arithmetic out of bounds for 'pq'") !=
                  std::string::npos,
              "ptr bin formation text");
    }

    // Assignment refreshes from the right-hand side; unlowerable right-hand
    // sides fail closed.
    {
        V v(type_info);
        seed_ptr_array(v, "pq", TKind::U8, 16, 41);
        track_ptr(v, "pa", "pq");
        const curlee::source::Span s2{.start = 0, .end = 1};
        v.check_ptr_assignment("pa", bin(TK::Plus, name_p("pa"), int_p("2")), s2);
        check(v.ptr_provenance_.contains("pa"), "ptr assign track");
        curlee::parser::PtrOfExpr null_of;
        null_of.target = nullptr;
        const std::size_t before = v.diags_.size();
        v.check_ptr_assignment("pa", mk(std::move(null_of)), s2);
        check(v.diags_.size() == before + 1, "ptr assign fail diag");
    }

    // Offset bounds: pass, violation, solver-unknown and single-pass.
    {
        V v(type_info);
        seed_ptr_array(v, "pq", TKind::U8, 16, 41);
        track_ptr(v, "pa", "pq");
        auto prov = v.ptr_provenance_of(name_e("pa"));
        check(prov.has_value(), "ptr bounds prov");
        auto& ctx = v.solver_.context();
        v.check_ptr_offset_bounds(s, *prov, ctx.int_val(3), false, "pointer read");
        check(v.diags_.empty(), "ptr bounds pass clean");
        v.check_ptr_offset_bounds(s, *prov, ctx.int_val(30), false, "pointer read");
        check(v.diags_.size() == 1, "ptr bounds fail diag");
        check(v.diags_.back().message.find("pointer read out of bounds for 'pq'") !=
                  std::string::npos,
              "ptr bounds fail text");
        // Disabled checks stay silent.
        v.bounds_check_enabled_ = false;
        const std::size_t quiet = v.diags_.size();
        v.check_ptr_offset_bounds(s, *prov, ctx.int_val(30), false, "pointer read");
        check(v.diags_.size() == quiet, "ptr bounds quiet");
        v.bounds_check_enabled_ = true;
        // Solver-unknown answers fail closed. The offset is a symbol tied
        // to an in-bounds value by a fact (a concrete offset would
        // constant-fold without touching the solver budget), and the
        // context carries nonlinear facts so the tiny resource limit
        // aborts the proof instead of deciding it.
        {
            z3::params p(v.solver_.context());
            p.set("rlimit", static_cast<unsigned>(1));
            v.solver_.solver_.set(p);
            z3::expr off_sym = v.solver_.context().int_const("gap_off");
            v.facts_.push_back(off_sym == ctx.int_val(3));
            z3::expr goal = v.solver_.context().bool_val(true);
            for (int i = 0; i < 200; ++i)
            {
                z3::expr xi = v.solver_.context().int_const(
                    ("gap_p" + std::to_string(i)).c_str());
                goal = goal && ((xi * xi) == (i + 1));
            }
            v.facts_.push_back(goal);
            const std::size_t before = v.diags_.size();
            v.check_ptr_offset_bounds(s, *prov, off_sym, false, "pointer read");
            check(v.diags_.size() == before + 1, "ptr bounds unknown diag");
            check(v.diags_.back().message.find("solver returned unknown") !=
                      std::string::npos,
                  "ptr bounds unknown text");
            v.facts_.pop_back();
            v.facts_.pop_back();
        }
        // Single-pass loops record the span for the strict-loops consumer.
        v.single_pass_depth_ = 1;
        const std::size_t before_sp = v.unproven_array_accesses_.size();
        v.check_ptr_offset_bounds(s, *prov, ctx.int_val(3), false, "pointer read");
        check(v.unproven_array_accesses_.size() == before_sp + 1,
              "ptr bounds single pass");
        v.single_pass_depth_ = 0;
    }

    // Join forgetting skips shadowed names and erases the rest.
    {
        V v(type_info);
        seed_ptr_array(v, "pq", TKind::U8, 16, 41);
        track_ptr(v, "pa", "pq");
        track_ptr(v, "sh", "pq");
        std::unordered_set<std::string_view> assigned{"pa", "sh"};
        std::unordered_set<std::string_view> shadowed{"sh"};
        v.forget_ptr_joins(assigned, shadowed);
        check(!v.ptr_provenance_.contains("pa"), "ptr forget erase");
        check(v.ptr_provenance_.contains("sh"), "ptr forget shadow");
    }

    // Equivalence fragment: checked-pointer nodes are outside it.
    // Forged functions (a real program cannot name a `Ptr` in an
    // equivalence — capabilities are rejected from equiv parameters —
    // so direct calls drive the three `||` true arms).
    {
        auto issue_for = [](curlee::parser::Expr&& node_expr, const char* what)
        {
            curlee::types::TypeInfo unused_info;
            V v(unused_info);
            curlee::parser::Function f;
            f.name = "g";
            f.body.span = curlee::source::Span{.start = 0, .end = 1};
            curlee::parser::Stmt stmt;
            stmt.span = curlee::source::Span{.start = 0, .end = 1};
            stmt.node = curlee::parser::ExprStmt{.expr = std::move(node_expr)};
            f.body.stmts.push_back(std::move(stmt));
            const auto issue = v.equiv_body_issue(f);
            check(issue.has_value(), what);
            check(issue->find("outside the equivalence fragment") !=
                      std::string::npos,
                  what);
        };
        curlee::parser::PtrOfExpr of;
        of.target = name_p("q");
        issue_for(mk(std::move(of)), "ptr equiv of");
        curlee::parser::PtrReadExpr rd;
        rd.base = name_p("p");
        issue_for(mk(std::move(rd)), "ptr equiv read");
        curlee::parser::PtrAddrExpr ad;
        ad.base = name_p("p");
        issue_for(mk(std::move(ad)), "ptr equiv addr");
    }

    // Obligation and call walks descend through checked-pointer children;
    // null children are skipped without crashing.
    {
        V v(type_info);
        seed_ptr_array(v, "pq", TKind::U8, 16, 41);
        track_ptr(v, "pa", "pq");
        curlee::parser::PtrAddrExpr null_ad;
        null_ad.base = nullptr;
        v.walk_expr_for_obligations(mk(std::move(null_ad)));
        curlee::parser::PtrReadExpr null_rd;
        null_rd.base = nullptr;
        v.check_expr_for_calls(mk(std::move(null_rd)));
        curlee::parser::PtrAddrExpr null_ad2;
        null_ad2.base = nullptr;
        v.check_expr_for_calls(mk(std::move(null_ad2)));
        v.check_expr_for_calls(ptr_read_p(name_p("pa")));
        // Statement-position discharge records a failing read and passes a
        // good one silently; a null base fails closed with a diagnostic.
        const std::size_t before_d = v.diags_.size();
        v.discharge_ptr_read_obligation(
            ptr_read_p(std::make_unique<Expr>(
                bin(TK::Plus, name_p("pa"), int_p("100")))));
        check(v.diags_.size() == before_d + 1, "ptr discharge fail");
        const std::size_t before_ok = v.diags_.size();
        v.discharge_ptr_read_obligation(ptr_read_p(name_p("pa")));
        check(v.diags_.size() == before_ok, "ptr discharge ok");
        curlee::parser::PtrReadExpr null_discharge;
        null_discharge.base = nullptr;
        const std::size_t before_null = v.diags_.size();
        v.discharge_ptr_read_obligation(mk(std::move(null_discharge)));
        check(v.diags_.size() == before_null + 1, "ptr discharge null");
    }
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
    check_ptr_provenance();
    check_ptr_fragment();
    std::cout << "coverage_r13_middle_tests: all passed\n";
    return 0;
}
