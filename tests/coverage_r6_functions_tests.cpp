// SPDX-License-Identifier: Apache-2.0
// Round-6 uncovered FUNCTIONS: ast_walk.h, checker.cpp walkers,
// cost_model and ghost paths via public/internal test APIs.
// Dead-by-construction visit arms (emitter is_float_expr,
// cost_model leaf_instruction_cost, ghost CalleeCollector leaves)
// are NOT exercised here; they are reported as DEAD-CANDIDATE
// with caller-search proof in the round-6 evidence.
#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/cost_model.h>
#include <curlee/verification/ghost_unfold.h>
#include <curlee/verification/predicate_lowering.h>
#include "../src/verification/total_expr_totality.h"
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

#define private public
#include "../src/verification/checker.cpp"
#undef private

using curlee::lexer::TokenKind;
using ExprNode = decltype(curlee::parser::Expr::node);

static curlee::parser::Expr make_expr(curlee::source::Span span,
                                      ExprNode node)
{
    curlee::parser::Expr e;
    e.span = span;
    e.node = std::move(node);
    return e;
}

static std::unique_ptr<curlee::parser::Expr>
make_expr_ptr(curlee::parser::Expr&& e)
{
    return std::make_unique<curlee::parser::Expr>(std::move(e));
}

static curlee::parser::Expr name_expr(curlee::source::Span s,
                                      const char* id)
{
    return make_expr(s, curlee::parser::NameExpr{.name = id});
}

static curlee::parser::Expr int_expr(curlee::source::Span s)
{
    return make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
}

// ast_walk.h: every Expr variant through for_each_subexpr.
static void check_ast_walk()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    int visits = 0;
    auto visit = [&](const curlee::parser::Expr&) { ++visits; };
    auto count_of = [&](curlee::parser::Expr e) {
        visits = 0;
        curlee::parser::for_each_subexpr(e, visit);
        return visits;
    };
    if (count_of(int_expr(s)) != 1) fail("ast_walk Int");
    if (count_of(make_expr(s, curlee::parser::FloatExpr{.lexeme = "1.5"})) != 1)
        fail("ast_walk Float");
    if (count_of(make_expr(s, curlee::parser::BoolExpr{.value = true})) != 1)
        fail("ast_walk Bool");
    if (count_of(make_expr(s, curlee::parser::StringExpr{.lexeme = "\"x\""})) != 1)
        fail("ast_walk String");
    if (count_of(name_expr(s, "x")) != 1) fail("ast_walk Name");
    if (count_of(make_expr(s, curlee::parser::ScopedNameExpr{.lhs = "m", .rhs = "x"})) != 1)
        fail("ast_walk ScopedName");
    if (count_of(make_expr(s, curlee::parser::PhysExpr{.element_kind = "U32", .lexeme = "0"})) != 1)
        fail("ast_walk Phys");
    if (count_of(make_expr(s, curlee::parser::RefArgExpr{.name = "a", .is_mut = false})) != 1)
        fail("ast_walk RefArg");
    { // Unary, Binary, Group
        curlee::parser::UnaryExpr u; u.op = TokenKind::Minus;
        u.rhs = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(u))) != 2) fail("ast_walk Unary");
        curlee::parser::BinaryExpr b; b.op = TokenKind::Plus;
        b.lhs = make_expr_ptr(int_expr(s)); b.rhs = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(b))) != 3) fail("ast_walk Binary");
        curlee::parser::GroupExpr g; g.inner = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(g))) != 2) fail("ast_walk Group");
    }
    { // Call, Member, Index
        curlee::parser::CallExpr c;
        c.callee = make_expr_ptr(name_expr(s, "f"));
        c.args.push_back(int_expr(s));
        if (count_of(make_expr(s, std::move(c))) != 3) fail("ast_walk Call");
        curlee::parser::MemberExpr m;
        m.base = make_expr_ptr(name_expr(s, "p")); m.member = "x";
        if (count_of(make_expr(s, std::move(m))) != 2) fail("ast_walk Member");
        curlee::parser::IndexExpr ix;
        ix.base = make_expr_ptr(name_expr(s, "a"));
        ix.index = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(ix))) != 3) fail("ast_walk Index");
    }
    { // PhysRead/Write, PortIO (value and no value), RuntimePhys*
        curlee::parser::PhysReadExpr r;
        r.base = make_expr_ptr(name_expr(s, "p"));
        if (count_of(make_expr(s, std::move(r))) != 2) fail("ast_walk PhysRead");
        curlee::parser::PhysWriteExpr w;
        w.base = make_expr_ptr(name_expr(s, "p"));
        w.value = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(w))) != 3) fail("ast_walk PhysWrite");
        curlee::parser::PortIOExpr pio; pio.op = "port_inb";
        pio.port = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(pio))) != 2) fail("ast_walk PortIO in");
        curlee::parser::PortIOExpr poo; poo.op = "port_outb";
        poo.port = make_expr_ptr(int_expr(s));
        poo.value = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(poo))) != 3) fail("ast_walk PortIO out");
        curlee::parser::RuntimePhysReadExpr rr; rr.op = "phys_read_u8";
        rr.addr = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(rr))) != 2) fail("ast_walk RuntimeRead");
        curlee::parser::RuntimePhysWriteExpr rw; rw.op = "phys_write_u8";
        rw.addr = make_expr_ptr(int_expr(s));
        rw.value = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(rw))) != 3) fail("ast_walk RuntimeWrite");
    }
    { // AddrOf, StructLiteral, ArrayLiteral (repeat and list)
        curlee::parser::AddrOfExpr a;
        a.target = make_expr_ptr(name_expr(s, "arr"));
        if (count_of(make_expr(s, std::move(a))) != 2) fail("ast_walk AddrOf");
        curlee::parser::StructLiteralExpr lit; lit.type_name = "S";
        curlee::parser::StructLiteralExprField f;
        f.span = s; f.name = "x"; f.value = make_expr_ptr(int_expr(s));
        lit.fields.push_back(std::move(f));
        if (count_of(make_expr(s, std::move(lit))) != 2) fail("ast_walk StructLit");
        curlee::parser::ArrayLiteralExpr arr;
        arr.value = make_expr_ptr(int_expr(s)); arr.count_lexeme = "2";
        if (count_of(make_expr(s, std::move(arr))) != 2) fail("ast_walk ArrayRepeat");
        curlee::parser::ArrayLiteralExpr lst; lst.is_list = true;
        lst.list_elements.push_back(int_expr(s));
        lst.list_elements.push_back(int_expr(s));
        if (count_of(make_expr(s, std::move(lst))) != 3) fail("ast_walk ArrayList");
    }
    { // BoxNew (full, length-only, empty), PtrOf, PtrRead, PtrAddr
        // (cov5-C: completes the walker-times-node-type matrix for this
        // caller; every Expr variant is visited through for_each_subexpr)
        curlee::parser::BoxNewExpr full; full.element_name = "Int";
        full.length = make_expr_ptr(int_expr(s));
        full.initial = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(full))) != 3) fail("ast_walk BoxNew");
        curlee::parser::BoxNewExpr len_only; len_only.element_name = "Int";
        len_only.length = make_expr_ptr(int_expr(s));
        if (count_of(make_expr(s, std::move(len_only))) != 2) fail("ast_walk BoxNewLen");
        curlee::parser::BoxNewExpr empty; empty.element_name = "Int";
        if (count_of(make_expr(s, std::move(empty))) != 1) fail("ast_walk BoxNewEmpty");
        auto expect_n = [](int got, int want, const char* what)
        {
            if (got != want) fail(what);
        };
        curlee::parser::PtrOfExpr pof;
        pof.target = make_expr_ptr(name_expr(s, "q"));
        expect_n(count_of(make_expr(s, std::move(pof))), 2, "ast_walk PtrOf");
        curlee::parser::PtrReadExpr prd;
        prd.base = make_expr_ptr(name_expr(s, "q"));
        expect_n(count_of(make_expr(s, std::move(prd))), 2, "ast_walk PtrRead");
        curlee::parser::PtrAddrExpr pad;
        pad.base = make_expr_ptr(name_expr(s, "q"));
        expect_n(count_of(make_expr(s, std::move(pad))), 2, "ast_walk PtrAddr");
        curlee::parser::TryExpr tr;
        tr.operand = make_expr_ptr(name_expr(s, "o"));
        expect_n(count_of(make_expr(s, std::move(tr))), 2, "ast_walk Try");
        expect_n(count_of(make_expr(s, curlee::parser::TryExpr{})), 1,
                 "ast_walk Try null");
    }
}

// checker.cpp walkers: direct for_each_* calls (cov3 precedent)
// plus the real walk_expr_for_obligations / check_expr_for_calls.
static void check_checker_walkers()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    int visits = 0;
    auto visit = [&](const curlee::parser::Expr&) { ++visits; };
    auto structural = [&](curlee::parser::Expr e) {
        visits = 0;
        bool h = v.for_each_structural_expr_child(e, visit);
        return std::pair{h, visits};
    };
    auto builtin = [&](curlee::parser::Expr e) {
        visits = 0;
        bool h = v.for_each_builtin_expr_child(e, visit);
        return std::pair{h, visits};
    };
    auto scall = [&](curlee::parser::Expr e) {
        visits = 0;
        bool h = v.for_each_structural_call_child(e, visit);
        return std::pair{h, visits};
    };
    auto bcall = [&](curlee::parser::Expr e) {
        visits = 0;
        bool h = v.for_each_builtin_call_child(e, visit);
        return std::pair{h, visits};
    };
    // Structural: handled aggregate kinds + unhandled leaves.
    {
        curlee::parser::ArrayLiteralExpr a;
        a.value = make_expr_ptr(int_expr(s));
        if (structural(make_expr(s, std::move(a))) != std::pair{true, 1})
            fail("structural ArrayLiteral");
        curlee::parser::StructLiteralExpr lit; lit.type_name = "S";
        curlee::parser::StructLiteralExprField f;
        f.span = s; f.name = "x"; f.value = make_expr_ptr(int_expr(s));
        lit.fields.push_back(std::move(f));
        if (structural(make_expr(s, std::move(lit))) != std::pair{true, 1})
            fail("structural StructLiteral");
        curlee::parser::BinaryExpr b; b.op = TokenKind::Plus;
        b.lhs = make_expr_ptr(int_expr(s)); b.rhs = make_expr_ptr(int_expr(s));
        if (structural(make_expr(s, std::move(b))) != std::pair{true, 2})
            fail("structural Binary");
    }
    if (structural(make_expr(s, curlee::parser::AddrOfExpr{})) != std::pair{false, 0})
        fail("structural AddrOf unhandled");
    {
        curlee::parser::IndexExpr ix;
        ix.base = make_expr_ptr(name_expr(s, "a"));
        ix.index = make_expr_ptr(int_expr(s));
        if (structural(make_expr(s, std::move(ix))) != std::pair{false, 0})
            fail("structural Index unhandled");
        curlee::parser::MemberExpr m;
        m.base = make_expr_ptr(name_expr(s, "p")); m.member = "x";
        if (structural(make_expr(s, std::move(m))) != std::pair{false, 0})
            fail("structural Member unhandled");
    }
    // Builtin: every non-phys kind falls through unhandled.
    if (builtin(make_expr(s, curlee::parser::ArrayLiteralExpr{})) != std::pair{false, 0})
        fail("builtin ArrayLiteral unhandled");
    if (builtin(make_expr(s, curlee::parser::BinaryExpr{})) != std::pair{false, 0})
        fail("builtin Binary unhandled");
    if (builtin(make_expr(s, curlee::parser::GroupExpr{})) != std::pair{false, 0})
        fail("builtin Group unhandled");
    if (builtin(make_expr(s, curlee::parser::IndexExpr{})) != std::pair{false, 0})
        fail("builtin Index unhandled");
    if (builtin(make_expr(s, curlee::parser::MemberExpr{})) != std::pair{false, 0})
        fail("builtin Member unhandled");
    if (builtin(make_expr(s, curlee::parser::StructLiteralExpr{})) != std::pair{false, 0})
        fail("builtin StructLiteral unhandled");
    if (builtin(make_expr(s, curlee::parser::UnaryExpr{})) != std::pair{false, 0})
        fail("builtin Unary unhandled");
    // Call walkers: structural/builtin dispatch.
    if (bcall(make_expr(s, curlee::parser::ArrayLiteralExpr{})) != std::pair{false, 0})
        fail("builtin-call ArrayLiteral unhandled");
    if (bcall(make_expr(s, curlee::parser::BinaryExpr{})) != std::pair{false, 0})
        fail("builtin-call Binary unhandled");
    if (bcall(make_expr(s, curlee::parser::CallExpr{})) != std::pair{false, 0})
        fail("builtin-call Call unhandled");
    if (bcall(make_expr(s, curlee::parser::GroupExpr{})) != std::pair{false, 0})
        fail("builtin-call Group unhandled");
    if (bcall(make_expr(s, curlee::parser::IndexExpr{})) != std::pair{false, 0})
        fail("builtin-call Index unhandled");
    if (bcall(make_expr(s, curlee::parser::MemberExpr{})) != std::pair{false, 0})
        fail("builtin-call Member unhandled");
    if (bcall(make_expr(s, curlee::parser::UnaryExpr{})) != std::pair{false, 0})
        fail("builtin-call Unary unhandled");
    {
        curlee::parser::CallExpr c;
        c.callee = make_expr_ptr(name_expr(s, "f"));
        if (scall(make_expr(s, std::move(c))) != std::pair{false, 0})
            fail("structural-call Call unhandled");
        curlee::parser::GroupExpr g; g.inner = make_expr_ptr(int_expr(s));
        if (scall(make_expr(s, std::move(g))) != std::pair{false, 0})
            fail("structural-call Group unhandled");
        curlee::parser::MemberExpr m;
        m.base = make_expr_ptr(name_expr(s, "p")); m.member = "x";
        if (scall(make_expr(s, std::move(m))) != std::pair{true, 1})
            fail("structural-call Member");
    }
    // visit_expr_if_set with a set child (cov10/cov11 shape).
    {
        auto child = make_expr_ptr(int_expr(s));
        visits = 0;
        curlee::verification::Verifier::visit_expr_if_set(child, visit);
        if (visits != 1) fail("visit_expr_if_set set child");
        std::unique_ptr<curlee::parser::Expr> empty;
        curlee::verification::Verifier::visit_expr_if_set(empty, visit);
        if (visits != 1) fail("visit_expr_if_set null child");
    }
    // Real obligation / call walks over aggregate kinds.
    {
        curlee::parser::ArrayLiteralExpr a;
        a.value = make_expr_ptr(int_expr(s));
        v.walk_expr_for_obligations(make_expr(s, std::move(a)));
        curlee::parser::AddrOfExpr ao;
        ao.target = make_expr_ptr(name_expr(s, "arr"));
        v.walk_expr_for_obligations(make_expr(s, std::move(ao)));
        curlee::parser::GroupExpr g; g.inner = make_expr_ptr(int_expr(s));
        auto grouped = make_expr(s, std::move(g));
        v.check_expr_for_calls(grouped);
        curlee::parser::BinaryExpr b; b.op = TokenKind::Plus;
        b.lhs = make_expr_ptr(int_expr(s)); b.rhs = make_expr_ptr(int_expr(s));
        v.check_expr_for_calls(make_expr(s, std::move(b)));
    }
}

// declare_struct_array_var (global form), lower_checked_index,
// filter_diverged_arms instantiations.
static void check_checker_decl_index_filter()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::StructDeclField sfield;
    sfield.span = s; sfield.name = "x";
    sfield.type.span = s; sfield.type.name = "Int";
    curlee::parser::StructDecl sdecl;
    sdecl.span = s; sdecl.name = "S";
    sdecl.fields.push_back(sfield);
    v.struct_decls_["S"] = &sdecl;
    v.declare_struct_array_var("g_arr", "S", 4, true);
    v.declare_struct_array_var("l_arr", "S", 2, false);
    if (!v.array_meta_.contains("g_arr") || !v.array_meta_.contains("l_arr"))
        fail("declare_struct_array_var must register meta");
    if (!v.array_meta_.at("g_arr").global || v.array_meta_.at("l_arr").global)
        fail("declare_struct_array_var global flag");
    // lower_checked_index: Int index lowers, Bool index errors.
    curlee::verification::ArrayMeta meta;
    meta.elem_kind = curlee::types::TypeKind::Int; meta.len = 4;
    auto ok = v.lower_checked_index(s, "g_arr", int_expr(s), meta);
    if (ok.index() != 0)
        fail("lower_checked_index Int must lower");
    auto bad = v.lower_checked_index(
        s, "g_arr", make_expr(s, curlee::parser::BoolExpr{.value = true}), meta);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bad))
        fail("lower_checked_index Bool must error");
    // filter_diverged_arms: diverged arms are dropped per MapT.
    using namespace curlee::verification;
    auto& ctx = v.solver_.context();
    std::vector<bool> diverged{true, false};
    std::vector<std::unordered_map<std::string_view, z3::expr>> int_arms(2);
    int_arms[1].emplace("x", ctx.int_const("x1"));
    if (Verifier::filter_diverged_arms(diverged, int_arms).size() != 1)
        fail("filter_diverged_arms z3 map");
    std::vector<std::vector<z3::expr>> vec_arms(2);
    vec_arms[1].push_back(ctx.int_const("y1"));
    if (Verifier::filter_diverged_arms(diverged, vec_arms).size() != 1)
        fail("filter_diverged_arms z3 vector");
    std::vector<std::unordered_map<std::string_view,
                                   std::optional<FloatTerm>>>
        float_arms(2);
    if (Verifier::filter_diverged_arms(diverged, float_arms).size() != 1)
        fail("filter_diverged_arms float map");
    std::vector<bool> none{false, false};
    if (Verifier::filter_diverged_arms(none, int_arms).size() != 2)
        fail("filter_diverged_arms none diverged");
}

struct ParsedTyped
{
    std::shared_ptr<std::string> source;
    curlee::parser::Program program;
    curlee::types::TypeInfo type_info;
};

static ParsedTyped parse_typed(std::string src, const char* what)
{
    auto owned = std::make_shared<std::string>(std::move(src));
    auto lexed = curlee::lexer::lex(*owned);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
        fail(std::string("lex failed: ") + what);
    auto parsed = curlee::parser::parse(
        std::get<std::vector<curlee::lexer::Token>>(lexed));
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
        fail(std::string("parse failed: ") + what);
    auto program = std::get<curlee::parser::Program>(std::move(parsed));
    auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
        fail(std::string("type-check failed: ") + what);
    return {owned, std::move(program),
            std::get<curlee::types::TypeInfo>(std::move(typed))};
}

static void cost_ok(const std::string& src, const char* what)
{
    auto fixture = parse_typed(src, what);
    z3::context z3ctx;
    curlee::verification::LoweringContext lowering(z3ctx);
    curlee::verification::CostModel model(z3ctx);
    const std::unordered_map<std::string_view,
                             curlee::verification::CostModel::FuelEntry>
        table;
    const auto cost = model.cost_function(
        fixture.program.functions.back(), lowering, table);
    if (!std::holds_alternative<z3::expr>(cost))
        fail(std::string("cost must succeed: ") + what + ": " +
             std::get<curlee::diag::Diagnostic>(cost).message);
}

// cost_model: programs whose leaf/aggregate exprs route through
// cost_expr (ArrayLiteral/Index/Member/Struct/group/unary/binary).
static void check_cost_model()
{
    cost_ok("fn main() -> Int { let a: [Int; 3] = [1, 2, 3];\n"
            "  return a[0] + a[1]; }\n", "cost index+binary");
    cost_ok("fn main() -> Int { let a: [Int; 2] = [7; 2];\n"
            "  return a[1]; }\n", "cost array repeat");
    cost_ok("struct P { x: Int; }\n"
            "fn main() -> Int { let p: P = P { x: 3 };\n"
            "  return p.x + -(p.x); }\n", "cost member+struct+unary");
    cost_ok("fn main() -> Int { return (1 + 2) * 3; }\n",
            "cost group binary");
    // Recursive call in the fuel graph fails closed (hits
    // recursive_call_in_fuel_graph in cost_model_helpers.h).
    auto fixture = parse_typed(
        "fn f(n: Int) -> Int [ fuel 100; ] { return f(n); }\n"
        "fn main() -> Int [ fuel 100; ] { return f(1); }\n",
        "cost recursion");
    z3::context z3ctx;
    curlee::verification::LoweringContext lowering(z3ctx);
    curlee::verification::CostModel model(z3ctx);
    std::unordered_map<std::string_view,
                       curlee::verification::CostModel::FuelEntry>
        table;
    const auto& f_fn = fixture.program.functions.front();
    table.emplace("f", curlee::verification::CostModel::FuelEntry{
                           .declared_bound = &f_fn.fuel_bound.value(),
                           .decl = &f_fn, .is_extern = false});
    const auto cost = model.cost_function(
        fixture.program.functions.back(), lowering, table);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(cost))
        fail("recursive cost must fail closed");
}

// ghost_unfold: qualifying ghost bodies (Int/Bool/name/binary/call)
// through unfoldable_ghost_bodies. PredFloat/PredForall/PredIndex/
// PredMember/PredOld leaves are never produced by
// total_expr_to_pred, so they are reported dead, not exercised.
static void check_ghost_unfold()
{
    auto fixture = parse_typed(
        "ghost fn sq(v: Int) -> Int { return v * 2; }\n"
        "ghost fn inc(v: Int) -> Int { return sq(v) + 1; }\n"
        "fn main() -> Int { return inc(2); }\n", "ghost unfold");
    const auto table =
        curlee::verification::unfoldable_ghost_bodies(fixture.program);
    if (!table.contains("sq") || !table.contains("inc"))
        fail("ghost bodies must unfold");
    auto empty = parse_typed("fn main() -> Int { return 1; }\n",
                             "ghost none");
    if (!curlee::verification::unfoldable_ghost_bodies(empty.program)
             .empty())
        fail("no ghost fns must give empty table");
}

// emitter: float-shape fallback without TypeInfo (reachable arms:
// Float/Group/Unary/Binary only; phys/addr/array arms are dead).
static void check_emitter_float()
{
    auto emit_src = [](const std::string& src, const char* what) {
        auto owned = std::make_shared<std::string>(src);
        auto lexed = curlee::lexer::lex(*owned);
        if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
            fail(std::string("emit lex failed: ") + what);
        auto parsed = curlee::parser::parse(
            std::get<std::vector<curlee::lexer::Token>>(lexed));
        if (!std::holds_alternative<curlee::parser::Program>(parsed))
            fail(std::string("emit parse failed: ") + what);
        auto prog = std::get<curlee::parser::Program>(std::move(parsed));
        const auto emitted = curlee::compiler::emit_bytecode(prog);
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                emitted))
            fail(std::string("emit failed: ") + what);
    };
    emit_src("fn main() -> F64 { return -1.5; }\n", "emit unary float");
    emit_src("fn main() -> F64 { return 1.5 + 2.5; }\n", "emit binary float");
    emit_src("fn main() -> F64 { return (1.5); }\n", "emit group float");
}

int main()
{
    check_ast_walk();
    check_checker_walkers();
    check_checker_decl_index_filter();
    check_cost_model();
    check_ghost_unfold();
    check_emitter_float();
    std::cout << "coverage_r6_functions_tests: all passed\n";
    return 0;
}
