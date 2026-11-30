// SPDX-License-Identifier: Apache-2.0
// Coverage round cov5-C: small-file gaps in cli, codegen scan/emit,
// predicate lowering, total_expr_pred, resolver package/module_loader,
// plus the production-caller arms of the ast_walk.h walker matrix
// (the per-test-lambda arms live in their own test functions).
#include <curlee/cli/cli.h>

#include "cli_harness.h"

#include "../src/codegen/codegen_internal.h"
#include "../src/resolver/resolver_package_helpers.h"
#include <curlee/codegen/codegen.h>
#include <curlee/lexer/lexer.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/parser/parser.h>
#include <curlee/resolver/module_loader.h>
#include <curlee/resolver/package.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <curlee/verification/total_expr_pred.h>

#include <fstream>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace
{

using curlee::parser::Expr;
using curlee::parser::Pred;
using curlee::source::Span;

// ---------------------------------------------------------------------------
// include/curlee/resolver/package.h: name/version validation matrix.
// ---------------------------------------------------------------------------

void check_package_name_version_matrix()
{
    using curlee::resolver::valid_package_name;
    using curlee::resolver::valid_package_version;
    auto expect_name = [](std::string_view name, bool want, const char* what)
    {
        if (valid_package_name(name) != want)
        {
            fail(std::string("valid_package_name wrong for ") + what);
        }
    };
    auto expect_version = [](std::string_view version, bool want,
                             const char* what)
    {
        if (valid_package_version(version) != want)
        {
            fail(std::string("valid_package_version wrong for ") + what);
        }
    };

    // Happy: plain, dotted, dashed and underscored names all validate.
    expect_name("acme", true, "plain");
    expect_name("a.b_c-d", true, "dotted");
    expect_name("A0", true, "alnum");
    expect_name("9bad", true, "digit-leading");
    // Sad: empty, overlong, bad-leading and hostile names fail.
    expect_name("", false, "empty");
    expect_name(std::string(65, 'a'), false, "overlong");
    expect_name("-bad", false, "dash-leading");
    expect_name("bad!name", false, "punctuation");
    expect_name(".", false, "dot");
    expect_name("..", false, "dotdot");
    // Manifest edges: trailing junk in the version number fails, while
    // unknown keys are tolerated.
    {
        namespace fs = std::filesystem;
        const fs::path dir = temp_path("curlee_cov5c_manifests");
        fs::remove_all(dir);
        const fs::path junk = dir / "junk";
        write_text_file(junk / "curlee.package",
                        "CURLEE_PACKAGE_V1\nformat_version=1x\n"
                        "name=junk\nversion=1.0.0\n");
        std::string error;
        (void)curlee::resolver::load_package_manifest(junk, error);
        if (error.find("invalid package manifest format version") ==
            std::string::npos)
        {
            fail("expected trailing-junk version to fail: '" + error +
                 "'");
        }
        const fs::path extra = dir / "extra";
        write_text_file(extra / "curlee.package",
                        "CURLEE_PACKAGE_V1\nformat_version=1\n"
                        "zzz=ignored\nname=extra\nversion=1.0.0\n");
        error.clear();
        const auto manifest =
            curlee::resolver::load_package_manifest(extra, error);
        if (!error.empty())
        {
            fail("expected unknown keys to be tolerated: '" + error +
                 "'");
        }
        if (manifest.name != "extra" || manifest.version != "1.0.0")
        {
            fail("tolerant manifest fields wrong");
        }
        fs::remove_all(dir);
    }

    // Happy: strict MAJOR.MINOR.PATCH validates.
    expect_version("1.0.0", true, "zero");
    expect_version("10.20.30", true, "multi-digit");
    // Sad: empty, overlong, dot-count and part failures fail closed.
    expect_version("", false, "empty");
    expect_version(std::string(33, '1'), false, "overlong");
    expect_version("123", false, "no dots");
    expect_version("1.2", false, "single dot");
    expect_version("1.2.3.4", false, "extra dot");
    expect_version("1..3", false, "empty middle");
    expect_version("1.2.", false, "empty trailing");
    expect_version(".2.3", false, "empty leading");
    expect_version("1.2.x", false, "non-digit patch");
    expect_version("1.x.3", false, "non-digit minor");
    expect_version("x.2.3", false, "non-digit major");
}

// NOTE on src/resolver/module_loader.cpp:69: a module path that
// canonicalizes to the package root itself (e.g. `link.curlee` as a
// symlink to the package directory) yields a "." relative, not an
// empty one, so the empty() disjunct is unreachable on POSIX; the
// ".." escape arm is driven by the dir-symlink escape test in
// module_loader_cov3_tests.cpp. A marker records this above.

// ---------------------------------------------------------------------------
// src/verification/total_expr_pred.cpp: the generic Converter fallback has
// no predicate counterpart for box/pointer shapes and yields nothing.
// ---------------------------------------------------------------------------

void check_total_converter_hex_arms()
{
    // Happy: hexadecimal integer lexemes (lowercase and uppercase markers)
    // convert like decimal ones.
    using curlee::verification::total_expr_to_pred;
    const curlee::verification::NameSet no_params;
    const curlee::verification::NameSet no_ghosts;
    auto expect_some = [&](const char* lexeme, const char* what)
    {
        Expr e;
        e.node = curlee::parser::IntExpr{.lexeme = lexeme};
        if (!total_expr_to_pred(e, no_params, no_ghosts).has_value())
        {
            fail(std::string("expected ") + what + " to convert");
        }
    };
    expect_some("0x10", "lowercase hex");
    expect_some("0X1F", "uppercase hex");
}

void check_total_converter_box_ptr_arms()
{
    using curlee::verification::total_expr_to_pred;
    const curlee::verification::NameSet no_params;
    const curlee::verification::NameSet no_ghosts;
    auto expect_nothing = [&](Expr e, const char* what)
    {
        if (total_expr_to_pred(e, no_params, no_ghosts).has_value())
        {
            fail(std::string("expected ") + what + " to convert to nothing");
        }
    };
    {
        Expr e;
        e.node = curlee::parser::BoxNewExpr{};
        expect_nothing(std::move(e), "box_new");
    }
    {
        Expr e;
        e.node = curlee::parser::PtrOfExpr{};
        expect_nothing(std::move(e), "ptr_of");
    }
    {
        Expr e;
        e.node = curlee::parser::PtrReadExpr{};
        expect_nothing(std::move(e), "ptr_read");
    }
    {
        Expr e;
        e.node = curlee::parser::PtrAddrExpr{};
        expect_nothing(std::move(e), "ptr_addr");
    }
}

// ---------------------------------------------------------------------------
// src/verification/predicate_lowering.cpp: box_ok with a non-name argument
// and an undecodable string literal in a predicate both fail closed.
// ---------------------------------------------------------------------------

Pred mk_pred(auto node)
{
    return Pred{.span = Span{}, .node = std::move(node)};
}

void check_predicate_lowering_cov5c()
{
    namespace ver = curlee::verification;
    ver::Solver solver;
    ver::LoweringContext ctx(solver.context());
    auto is_diag = [](const ver::LoweringResult& r)
    {
        return std::holds_alternative<curlee::diag::Diagnostic>(r);
    };
    // Sad: box_ok over a non-name (here an Int literal) names the problem.
    {
        std::vector<Pred> args;
        args.push_back(mk_pred(curlee::parser::PredInt{"0"}));
        const Pred call = mk_pred(
            curlee::parser::PredCall{"box_ok", std::move(args)});
        const auto lowered = ver::lower_predicate_int(call, ctx);
        if (!is_diag(lowered))
        {
            fail("expected box_ok over a literal to fail");
        }
        const auto& message =
            std::get<curlee::diag::Diagnostic>(lowered).message;
        if (message.find("box_ok expects a Box binding name") ==
            std::string::npos)
        {
            fail("wrong diagnostic for box_ok over a literal: '" + message +
                 "'");
        }
    }
    // Sad: a bad escape in a predicate string reports the decoding problem.
    {
        const Pred lit = mk_pred(curlee::parser::PredString{"\"\\q\""});
        const auto lowered = ver::lower_predicate(lit, ctx);
        if (!is_diag(lowered))
        {
            fail("expected a bad predicate string escape to fail");
        }
        const auto& message =
            std::get<curlee::diag::Diagnostic>(lowered).message;
        if (message.find("unsupported escape") == std::string::npos)
        {
            fail("wrong diagnostic for bad predicate escape: '" + message +
                 "'");
        }
    }
    // Sad: a malformed string lexeme (no quotes) fails before decoding.
    {
        const Pred lit = mk_pred(curlee::parser::PredString{"q"});
        const auto lowered = ver::lower_predicate(lit, ctx);
        if (!is_diag(lowered))
        {
            fail("expected a malformed predicate string to fail");
        }
        const auto& message =
            std::get<curlee::diag::Diagnostic>(lowered).message;
        if (message.find("malformed string literal") == std::string::npos)
        {
            fail("wrong diagnostic for malformed string: '" + message +
                 "'");
        }
    }
    // Happy: len(result) lowers to the result string length when the
    // context tracks a result string.
    {
        ctx.result_string = solver.context().string_val("hi");
        std::vector<Pred> args;
        args.push_back(mk_pred(curlee::parser::PredName{"result"}));
        const Pred call =
            mk_pred(curlee::parser::PredCall{"len", std::move(args)});
        const auto lowered = ver::lower_predicate_int(call, ctx);
        if (is_diag(lowered))
        {
            fail("expected len(result) with a result string to lower");
        }
    }
    // Happy: an integer equality carries no string error and lowers.
    {
        curlee::parser::PredBinary eq;
        eq.op = curlee::lexer::TokenKind::EqualEqual;
        eq.lhs = std::make_unique<Pred>(
            mk_pred(curlee::parser::PredInt{"1"}));
        eq.rhs = std::make_unique<Pred>(
            mk_pred(curlee::parser::PredInt{"2"}));
        const auto lowered =
            ver::lower_predicate(mk_pred(std::move(eq)), ctx);
        if (is_diag(lowered))
        {
            fail("expected an integer equality to lower");
        }
    }
}

// ---------------------------------------------------------------------------
// src/codegen/codegen_ast_scan_box.cpp: forged null children take every
// defensive arm, and forged box payloads take every box-found arm.
// ---------------------------------------------------------------------------

Expr mk_expr(auto node)
{
    Expr e;
    e.node = std::move(node);
    return e;
}

std::unique_ptr<Expr> ptr_expr(Expr e)
{
    return std::make_unique<Expr>(std::move(e));
}

Expr int_lit()
{
    return mk_expr(curlee::parser::IntExpr{.lexeme = "1"});
}

Expr name_expr(const char* name)
{
    return mk_expr(curlee::parser::NameExpr{.name = name});
}

Expr boxed_new()
{
    return mk_expr(curlee::parser::BoxNewExpr{});
}

// src/resolver/resolver_package_helpers.h: member-chain collection over
// forged nodes takes the null-base and failed-recursion arms.
void check_collect_member_chain_arms()
{
    using curlee::resolver::detail::collect_member_chain;
    auto expect_chain = [](Expr e, bool want,
                           std::vector<std::string_view> want_parts,
                           const char* what)
    {
        std::vector<std::string_view> out;
        if (collect_member_chain(e, out) != want)
        {
            fail(std::string("collect_member_chain wrong for ") + what);
        }
        if (want && out != want_parts)
        {
            fail(std::string("collect_member_chain parts wrong for ") +
                 what);
        }
    };
    expect_chain(name_expr("a"), true, {"a"}, "bare name");
    {
        curlee::parser::MemberExpr m;
        m.base = ptr_expr(name_expr("a"));
        m.member = "x";
        expect_chain(mk_expr(std::move(m)), true, {"a", "x"},
                     "member chain");
    }
    {
        curlee::parser::MemberExpr m;
        m.member = "x";
        expect_chain(mk_expr(std::move(m)), false, {}, "null base");
    }
    {
        curlee::parser::MemberExpr m;
        m.base = ptr_expr(int_lit());
        m.member = "x";
        expect_chain(mk_expr(std::move(m)), false, {},
                     "non-name base");
    }
}

void check_scan_box_expr_arms()
{
    using curlee::codegen::expr_uses_box;
    using curlee::lexer::TokenKind;
    auto expect_box = [](Expr e, bool want, const char* what)
    {
        if (expr_uses_box(e) != want)
        {
            fail(std::string("expr_uses_box wrong for ") + what);
        }
    };
    // BoxNew itself is box.
    expect_box(boxed_new(), true, "bare box_new");
    // Calls: null callee is clean; a box callee or box argument is box.
    {
        curlee::parser::CallExpr c;
        c.args.push_back(int_lit());
        expect_box(mk_expr(std::move(c)), false, "call null callee");
    }
    // A box_free call is box by builtin name (the is_box_builtin_name
    // second arm).
    {
        curlee::parser::CallExpr c;
        c.callee = ptr_expr(name_expr("box_free"));
        c.args.push_back(name_expr("b"));
        expect_box(mk_expr(std::move(c)), true, "call box_free callee");
    }
    {
        curlee::parser::CallExpr c;
        c.callee = ptr_expr(boxed_new());
        c.args.push_back(int_lit());
        expect_box(mk_expr(std::move(c)), true, "call box callee");
    }
    {
        curlee::parser::CallExpr c;
        c.callee = ptr_expr(name_expr("f"));
        c.args.push_back(boxed_new());
        expect_box(mk_expr(std::move(c)), true, "call box argument");
    }
    // Unary/Binary/Group/Member: null sides are clean, box sides are box.
    {
        curlee::parser::UnaryExpr u;
        u.op = TokenKind::Minus;
        expect_box(mk_expr(std::move(u)), false, "unary null rhs");
    }
    {
        curlee::parser::UnaryExpr u;
        u.op = TokenKind::Minus;
        u.rhs = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(u)), true, "unary box rhs");
    }
    {
        curlee::parser::BinaryExpr b;
        b.op = TokenKind::Plus;
        b.rhs = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(b)), false, "binary null lhs");
    }
    {
        curlee::parser::BinaryExpr b;
        b.op = TokenKind::Plus;
        b.lhs = ptr_expr(name_expr("x"));
        b.rhs = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(b)), true, "binary box rhs");
    }
    {
        curlee::parser::BinaryExpr b;
        b.op = TokenKind::Plus;
        b.lhs = ptr_expr(boxed_new());
        b.rhs = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(b)), true, "binary box lhs");
    }
    {
        // A null right-hand side is clean (mirrors the null-lhs arm).
        curlee::parser::BinaryExpr b;
        b.op = TokenKind::Plus;
        b.lhs = ptr_expr(name_expr("x"));
        expect_box(mk_expr(std::move(b)), false, "binary null rhs");
    }
    {
        curlee::parser::GroupExpr g;
        expect_box(mk_expr(std::move(g)), false, "group null inner");
    }
    {
        curlee::parser::GroupExpr g;
        g.inner = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(g)), true, "group box inner");
    }
    {
        curlee::parser::MemberExpr m;
        m.member = "x";
        expect_box(mk_expr(std::move(m)), false, "member null base");
    }
    {
        curlee::parser::MemberExpr m;
        m.base = ptr_expr(boxed_new());
        m.member = "x";
        expect_box(mk_expr(std::move(m)), true, "member box base");
    }
    // Index: null base, box base and box index arms.
    {
        curlee::parser::IndexExpr i;
        i.index = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(i)), false, "index null base");
    }
    {
        curlee::parser::IndexExpr i;
        i.base = ptr_expr(boxed_new());
        i.index = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(i)), true, "index box base");
    }
    {
        curlee::parser::IndexExpr i;
        i.base = ptr_expr(name_expr("a"));
        i.index = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(i)), true, "index box index");
    }
    // Struct/array literals: null values are clean, box values are box.
    {
        curlee::parser::StructLiteralExpr s;
        s.type_name = "S";
        curlee::parser::StructLiteralExprField f;
        f.name = "x";
        s.fields.push_back(std::move(f));
        expect_box(mk_expr(std::move(s)), false, "struct null field");
    }
    {
        curlee::parser::StructLiteralExpr s;
        s.type_name = "S";
        expect_box(mk_expr(std::move(s)), false, "struct no fields");
    }
    {
        curlee::parser::StructLiteralExpr s;
        s.type_name = "S";
        curlee::parser::StructLiteralExprField f;
        f.name = "x";
        f.value = ptr_expr(boxed_new());
        s.fields.push_back(std::move(f));
        expect_box(mk_expr(std::move(s)), true, "struct box field");
    }
    {
        curlee::parser::ArrayLiteralExpr a;
        expect_box(mk_expr(std::move(a)), false, "array null value");
    }
    {
        curlee::parser::ArrayLiteralExpr a;
        a.value = ptr_expr(boxed_new());
        a.count_lexeme = "2";
        expect_box(mk_expr(std::move(a)), true, "array box value");
    }
    {
        curlee::parser::ArrayLiteralExpr a;
        a.is_list = true;
        a.list_elements.push_back(boxed_new());
        expect_box(mk_expr(std::move(a)), true, "array box element");
    }
    // Phys/port/runtime/addr: null sides are clean, box sides are box.
    {
        curlee::parser::PhysReadExpr r;
        expect_box(mk_expr(std::move(r)), false, "phys read null base");
    }
    {
        curlee::parser::PhysReadExpr r;
        r.base = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(r)), true, "phys read box base");
    }
    {
        curlee::parser::PhysWriteExpr w;
        w.value = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(w)), false, "phys write null base");
    }
    {
        curlee::parser::PhysWriteExpr w;
        w.base = ptr_expr(name_expr("p"));
        w.value = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(w)), true, "phys write box value");
    }
    {
        // A box base is box even when the value is clean.
        curlee::parser::PhysWriteExpr w;
        w.base = ptr_expr(boxed_new());
        w.value = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(w)), true, "phys write box base");
    }
    {
        curlee::parser::PortIOExpr p;
        p.op = "port_outb";
        p.value = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(p)), true, "port box value");
    }
    {
        curlee::parser::PortIOExpr p;
        p.op = "port_inb";
        p.port = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(p)), false, "port clean port no value");
    }
    {
        curlee::parser::PortIOExpr p;
        p.op = "port_outb";
        p.port = ptr_expr(boxed_new());
        p.value = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(p)), true, "port box port");
    }
    {
        curlee::parser::RuntimePhysReadExpr r;
        r.op = "phys_read_u8";
        expect_box(mk_expr(std::move(r)), false, "runtime read null addr");
    }
    {
        curlee::parser::RuntimePhysReadExpr r;
        r.op = "phys_read_u8";
        r.addr = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(r)), true, "runtime read box addr");
    }
    {
        curlee::parser::RuntimePhysWriteExpr w;
        w.op = "phys_write_u8";
        w.addr = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(w)), false, "runtime write null value");
    }
    {
        curlee::parser::RuntimePhysWriteExpr w;
        w.op = "phys_write_u8";
        w.addr = ptr_expr(int_lit());
        w.value = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(w)), true, "runtime write box value");
    }
    {
        // A box address is box even when the value is clean.
        curlee::parser::RuntimePhysWriteExpr w;
        w.op = "phys_write_u8";
        w.addr = ptr_expr(boxed_new());
        w.value = ptr_expr(int_lit());
        expect_box(mk_expr(std::move(w)), true, "runtime write box addr");
    }
    {
        curlee::parser::AddrOfExpr a;
        expect_box(mk_expr(std::move(a)), false, "addr_of null target");
    }
    {
        curlee::parser::AddrOfExpr a;
        a.target = ptr_expr(boxed_new());
        expect_box(mk_expr(std::move(a)), true, "addr_of box target");
    }
}

curlee::parser::TypeName plain_type(const char* name)
{
    curlee::parser::TypeName t;
    t.name = name;
    return t;
}

curlee::parser::TypeName box_type()
{
    curlee::parser::TypeName t;
    t.name = "Box";
    t.type_arg = std::string_view{"Int"};
    t.is_box = true;
    return t;
}

curlee::parser::Stmt mk_stmt(auto node)
{
    curlee::parser::Stmt s;
    s.node = std::move(node);
    return s;
}

std::unique_ptr<curlee::parser::Block> box_block()
{
    // A block whose only statement mentions a box payload.
    auto block = std::make_unique<curlee::parser::Block>();
    curlee::parser::LetStmt let;
    let.name = "b";
    let.type = plain_type("Int");
    let.value = boxed_new();
    block->stmts.push_back(mk_stmt(std::move(let)));
    return block;
}

void check_scan_box_stmt_arms()
{
    using curlee::codegen::block_uses_box;
    auto expect_block = [](curlee::parser::Block block, bool want,
                           const char* what)
    {
        if (block_uses_box(block) != want)
        {
            fail(std::string("block_uses_box wrong for ") + what);
        }
    };
    auto single = [&](curlee::parser::Stmt stmt)
    {
        curlee::parser::Block block;
        block.stmts.push_back(std::move(stmt));
        return block;
    };
    // Ghost lets: typeless bindings are clean, box-typed ones are box.
    {
        curlee::parser::GhostLetStmt g;
        g.name = "x";
        g.value = int_lit();
        expect_block(single(mk_stmt(std::move(g))), false,
                     "ghost let no type");
    }
    {
        curlee::parser::GhostLetStmt g;
        g.name = "x";
        g.type = box_type();
        g.value = int_lit();
        expect_block(single(mk_stmt(std::move(g))), true,
                     "ghost let box type");
    }
    {
        // A non-box annotation with a box value still uses the value.
        curlee::parser::GhostLetStmt g;
        g.name = "x";
        g.type = plain_type("Int");
        g.value = boxed_new();
        expect_block(single(mk_stmt(std::move(g))), true,
                     "ghost let box value");
    }
    // Returns: absent values are clean, box values are box.
    {
        curlee::parser::ReturnStmt r;
        expect_block(single(mk_stmt(std::move(r))), false,
                     "return no value");
    }
    {
        curlee::parser::ReturnStmt r;
        r.value = boxed_new();
        expect_block(single(mk_stmt(std::move(r))), true,
                     "return box value");
    }
    // Index assignment: a box index or box value is box.
    {
        curlee::parser::IndexAssignStmt a;
        a.name = "arr";
        a.index = boxed_new();
        a.value = int_lit();
        expect_block(single(mk_stmt(std::move(a))), true,
                     "index assign box index");
    }
    {
        curlee::parser::IndexAssignStmt a;
        a.name = "arr";
        a.index = int_lit();
        a.value = boxed_new();
        expect_block(single(mk_stmt(std::move(a))), true,
                     "index assign box value");
    }
    // Ifs: a box condition, box then-block or box else-block is box.
    {
        curlee::parser::IfStmt i;
        i.cond = boxed_new();
        expect_block(single(mk_stmt(std::move(i))), true,
                     "if box condition");
    }
    {
        curlee::parser::IfStmt i;
        i.cond = int_lit();
        i.then_block = box_block();
        expect_block(single(mk_stmt(std::move(i))), true,
                     "if box then block");
    }
    {
        curlee::parser::IfStmt i;
        i.cond = int_lit();
        i.then_block = std::make_unique<curlee::parser::Block>();
        i.else_block = box_block();
        expect_block(single(mk_stmt(std::move(i))), true,
                     "if box else block");
    }
    {
        curlee::parser::IfStmt i;
        i.cond = int_lit();
        i.then_block = std::make_unique<curlee::parser::Block>();
        expect_block(single(mk_stmt(std::move(i))), false,
                     "if clean no else");
    }
    {
        // A forged null then-block is clean (the parser always fills it).
        curlee::parser::IfStmt i;
        i.cond = int_lit();
        expect_block(single(mk_stmt(std::move(i))), false,
                     "if null then block");
    }
    // Whiles and blocks: box conditions and null/empty bodies.
    {
        curlee::parser::WhileStmt w;
        w.cond = boxed_new();
        expect_block(single(mk_stmt(std::move(w))), true,
                     "while box condition");
    }
    {
        curlee::parser::WhileStmt w;
        w.cond = int_lit();
        w.body = box_block();
        expect_block(single(mk_stmt(std::move(w))), true,
                     "while box body");
    }
    {
        // A forged null body is clean (the parser always fills it).
        curlee::parser::WhileStmt w;
        w.cond = int_lit();
        expect_block(single(mk_stmt(std::move(w))), false,
                     "while null body");
    }
    {
        curlee::parser::BlockStmt b;
        expect_block(single(mk_stmt(std::move(b))), false,
                     "block null body");
    }
    {
        curlee::parser::BlockStmt b;
        b.block = box_block();
        expect_block(single(mk_stmt(std::move(b))), true,
                     "block box body");
    }
    {
        curlee::parser::UnsafeStmt u;
        expect_block(single(mk_stmt(std::move(u))), false,
                     "unsafe null body");
    }
    {
        curlee::parser::UnsafeStmt u;
        u.body = box_block();
        expect_block(single(mk_stmt(std::move(u))), true,
                     "unsafe box body");
    }
    // Matches: a box scrutinee or a box arm body is box.
    {
        curlee::parser::MatchStmt m;
        m.value = boxed_new();
        expect_block(single(mk_stmt(std::move(m))), true,
                     "match box value");
    }
    {
        curlee::parser::MatchStmt m;
        m.value = int_lit();
        curlee::parser::MatchArm arm;
        arm.pattern.enum_name = "E";
        arm.pattern.variant_name = "A";
        arm.body = box_block();
        m.arms.push_back(std::move(arm));
        expect_block(single(mk_stmt(std::move(m))), true,
                     "match box arm");
    }
    {
        // A box arm followed by a clean arm: the second iteration sees
        // arms already true and skips re-evaluation.
        curlee::parser::MatchStmt m;
        m.value = int_lit();
        curlee::parser::MatchArm box_arm;
        box_arm.pattern.enum_name = "E";
        box_arm.pattern.variant_name = "A";
        box_arm.body = box_block();
        m.arms.push_back(std::move(box_arm));
        curlee::parser::MatchArm clean_arm;
        clean_arm.pattern.enum_name = "E";
        clean_arm.pattern.variant_name = "B";
        clean_arm.body = std::make_unique<curlee::parser::Block>();
        m.arms.push_back(std::move(clean_arm));
        expect_block(single(mk_stmt(std::move(m))), true,
                     "match box then clean arm");
    }
    {
        curlee::parser::MatchStmt m;
        m.value = int_lit();
        expect_block(single(mk_stmt(std::move(m))), false,
                     "match clean no arms");
    }
}

// The identifier collector walks box and checked-pointer shapes too:
// names nested inside them are collected like any other names.
void check_collect_identifiers_box_ptr()
{
    using curlee::codegen::collect_block_identifiers;
    curlee::parser::Block block;
    {
        // BoxNew with named length and initial.
        curlee::parser::LetStmt let;
        let.name = "b";
        let.type = box_type();
        curlee::parser::BoxNewExpr box;
        box.element_name = "Int";
        box.length = ptr_expr(name_expr("n"));
        box.initial = ptr_expr(name_expr("i"));
        let.value = mk_expr(std::move(box));
        block.stmts.push_back(mk_stmt(std::move(let)));
    }
    {
        // Checked-pointer shapes with named targets.
        curlee::parser::LetStmt let;
        let.name = "p";
        let.type = plain_type("Int");
        curlee::parser::PtrOfExpr ptr;
        ptr.target = ptr_expr(name_expr("q"));
        let.value = mk_expr(std::move(ptr));
        block.stmts.push_back(mk_stmt(std::move(let)));
    }
    {
        curlee::parser::LetStmt let;
        let.name = "r";
        let.type = plain_type("Int");
        curlee::parser::PtrReadExpr rd;
        rd.base = ptr_expr(name_expr("s"));
        let.value = mk_expr(std::move(rd));
        block.stmts.push_back(mk_stmt(std::move(let)));
    }
    {
        curlee::parser::LetStmt let;
        let.name = "a";
        let.type = plain_type("Int");
        curlee::parser::PtrAddrExpr ad;
        ad.base = ptr_expr(name_expr("t"));
        let.value = mk_expr(std::move(ad));
        block.stmts.push_back(mk_stmt(std::move(let)));
    }
    std::unordered_set<std::string_view> names;
    collect_block_identifiers(block, names);
    // The collector records binding names as well as nested names.
    const std::unordered_set<std::string_view> want = {"b", "p", "r",
                                                       "a", "n", "i",
                                                       "q", "s", "t"};
    if (names != want)
    {
        fail("collect_block_identifiers missed names inside box/ptr shapes");
    }
}

// ---------------------------------------------------------------------------
// src/codegen/codegen_emit_expr_mem.cpp: forged and hostile box/pointer
// payloads fail closed at emission with span-precise diagnostics.
// ---------------------------------------------------------------------------

struct ParsedProgram
{
    // Owns every lexeme the tokens and program borrow.
    std::string source;
    std::vector<curlee::lexer::Token> tokens;
    curlee::parser::Program program;
};

ParsedProgram parse_mutable_program(const std::string& src, const char* what)
{
    ParsedProgram out;
    out.source = src;
    const auto lexed = curlee::lexer::lex(out.source);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail(std::string("lex failed for ") + what);
    }
    out.tokens = std::move(std::get<std::vector<curlee::lexer::Token>>(
        lexed));
    auto parsed = curlee::parser::parse(out.tokens);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed for ") + what);
    }
    out.program = std::move(std::get<curlee::parser::Program>(parsed));
    return out;
}

std::string codegen_first_diag(curlee::parser::Program& program,
                               const curlee::types::TypeInfo* type_info,
                               const char* what)
{
    const auto result =
        curlee::codegen::codegen_freestanding_c(program, type_info);
    using Diags = std::vector<curlee::diag::Diagnostic>;
    if (!std::holds_alternative<Diags>(result))
    {
        fail(std::string("expected codegen to fail for ") + what);
    }
    const auto& diags = std::get<Diags>(result);
    if (diags.empty())
    {
        fail(std::string("expected a diagnostic for ") + what);
    }
    return diags[0].message;
}

void check_emit_box_forged_arms()
{
    const std::string box_src =
        "fn main() -> Int {\n"
        "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
        "  box_free(b);\n"
        "  return 0;\n"
        "}\n";
    auto find_box = [](curlee::parser::Program& program)
    {
        for (auto& fn : program.functions)
        {
            for (auto& stmt : fn.body.stmts)
            {
                auto* let =
                    std::get_if<curlee::parser::LetStmt>(&stmt.node);
                if (let == nullptr)
                {
                    continue;
                }
                if (auto* box = std::get_if<curlee::parser::BoxNewExpr>(
                        &let->value.node))
                {
                    return box;
                }
            }
        }
        return static_cast<curlee::parser::BoxNewExpr*>(nullptr);
    };
    // Sad: a missing length fails closed.
    {
        auto parsed = parse_mutable_program(box_src, "box forged");
        auto* box = find_box(parsed.program);
        if (box == nullptr)
        {
            fail("box fixture contains no box_new");
        }
        box->length.reset();
        const std::string msg =
            codegen_first_diag(parsed.program, nullptr, "null box length");
        if (msg.find("invalid box_new expression") == std::string::npos)
        {
            fail("wrong diagnostic for null box length: '" + msg + "'");
        }
    }
    // Sad: a missing initial fails closed.
    {
        auto parsed = parse_mutable_program(box_src, "box forged");
        auto* box = find_box(parsed.program);
        if (box == nullptr)
        {
            fail("box fixture contains no box_new");
        }
        box->initial.reset();
        const std::string msg =
            codegen_first_diag(parsed.program, nullptr, "null box initial");
        if (msg.find("invalid box_new expression") == std::string::npos)
        {
            fail("wrong diagnostic for null box initial: '" + msg + "'");
        }
    }
    // Sad: an unemittable length (array literal) fails the length arm.
    {
        auto parsed = parse_mutable_program(
            "fn main() -> Int {\n"
            "  let b: Box<[Int]> = box_new::<Int>([0; 2], 5);\n"
            "  box_free(b);\n"
            "  return 0;\n"
            "}\n",
            "box bad length");
        const std::string msg = codegen_first_diag(parsed.program, nullptr,
                                                   "box array length");
        if (msg.find("array literals are only supported") ==
            std::string::npos)
        {
            fail("wrong diagnostic for box array length: '" + msg + "'");
        }
    }
    // Sad: an unemittable initial fails the initial arm.
    {
        auto parsed = parse_mutable_program(
            "fn main() -> Int {\n"
            "  let b: Box<[Int]> = box_new::<Int>(2, [0; 2]);\n"
            "  box_free(b);\n"
            "  return 0;\n"
            "}\n",
            "box bad initial");
        const std::string msg = codegen_first_diag(parsed.program, nullptr,
                                                   "box array initial");
        if (msg.find("array literals are only supported") ==
            std::string::npos)
        {
            fail("wrong diagnostic for box array initial: '" + msg + "'");
        }
    }
}

void check_emit_extern_box_return()
{
    // Sad: a Box return type cannot cross an extern boundary.
    auto parsed = parse_mutable_program(
        "extern fn ext() -> Box<[Int]>;\n"
        "fn main() -> Int {\n"
        "  return 0;\n"
        "}\n",
        "extern box return");
    const std::string msg =
        codegen_first_diag(parsed.program, nullptr, "extern box return");
    if (msg.find("Box<[T]> cannot cross an extern boundary") ==
        std::string::npos)
    {
        fail("wrong diagnostic for extern box return: '" + msg + "'");
    }
}

void check_emit_box_index_ptr_arms()
{
    // Sad: indexing a box variable with an unemittable index fails the
    // box-index arm rather than emitting a bad load.
    {
        auto parsed = parse_mutable_program(
            "fn main() -> Int {\n"
            "  let b: Box<[Int]> = box_new::<Int>(2, 0);\n"
            "  let v: Int = b[0];\n"
            "  box_free(b);\n"
            "  return v;\n"
            "}\n",
            "box index");
        auto* index = static_cast<curlee::parser::IndexExpr*>(nullptr);
        for (auto& stmt : parsed.program.functions[0].body.stmts)
        {
            auto* let = std::get_if<curlee::parser::LetStmt>(&stmt.node);
            if (let != nullptr)
            {
                auto* probe = std::get_if<curlee::parser::IndexExpr>(
                    &let->value.node);
                if (probe != nullptr)
                {
                    index = probe;
                }
            }
        }
        if (index == nullptr)
        {
            fail("box index fixture contains no index");
        }
        curlee::parser::ArrayLiteralExpr hostile;
        hostile.is_list = true;
        hostile.list_elements.push_back(int_lit());
        index->index = std::make_unique<Expr>(mk_expr(std::move(hostile)));
        const std::string msg = codegen_first_diag(parsed.program, nullptr,
                                                   "box index hostile");
        if (msg.find("array literals are only supported") ==
            std::string::npos)
        {
            fail("wrong diagnostic for box hostile index: '" + msg + "'");
        }
    }
    // Sad: a checked pointer read without a Ptr-typed base fails closed,
    // whether the base type is a different kind or entirely unknown.
    const std::string ptr_src =
        "fn main() -> Int {\n"
        "  let x: Int = 1;\n"
        "  return x;\n"
        "}\n";
    {
        auto parsed = parse_mutable_program(ptr_src, "ptr read");
        const auto checked =
            curlee::types::type_check(parsed.program);
        if (!std::holds_alternative<curlee::types::TypeInfo>(checked))
        {
            fail("ptr read fixture does not typecheck");
        }
        const auto& info = std::get<curlee::types::TypeInfo>(checked);
        // Wrap the Int-typed `x` in a ptr_read: the base has a type, but
        // it is not a Ptr.
        auto& ret = parsed.program.functions[0].body.stmts[1];
        auto* ret_stmt =
            std::get_if<curlee::parser::ReturnStmt>(&ret.node);
        if (ret_stmt == nullptr || !ret_stmt->value.has_value())
        {
            fail("ptr read fixture has no return value");
        }
        Expr base = std::move(*ret_stmt->value);
        curlee::parser::PtrReadExpr read;
        read.base = std::make_unique<Expr>(std::move(base));
        ret_stmt->value = mk_expr(std::move(read));
        const std::string msg = codegen_first_diag(parsed.program, &info,
                                                   "ptr read int base");
        if (msg.find("without a checked pointer type") == std::string::npos)
        {
            fail("wrong diagnostic for ptr read of Int: '" + msg + "'");
        }
    }
    {
        auto parsed = parse_mutable_program(ptr_src, "ptr read");
        const auto checked =
            curlee::types::type_check(parsed.program);
        if (!std::holds_alternative<curlee::types::TypeInfo>(checked))
        {
            fail("ptr read fixture does not typecheck");
        }
        const auto& info = std::get<curlee::types::TypeInfo>(checked);
        // A base with no recorded type fails the same arm the other way.
        auto& ret = parsed.program.functions[0].body.stmts[1];
        auto* ret_stmt =
            std::get_if<curlee::parser::ReturnStmt>(&ret.node);
        if (ret_stmt == nullptr || !ret_stmt->value.has_value())
        {
            fail("ptr read fixture has no return value");
        }
        Expr ghost;
        ghost.id = 1000000007u;
        ghost.node = curlee::parser::NameExpr{.name = "ghost"};
        curlee::parser::PtrReadExpr read;
        read.base = std::make_unique<Expr>(std::move(ghost));
        ret_stmt->value = mk_expr(std::move(read));
        const std::string msg = codegen_first_diag(parsed.program, &info,
                                                   "ptr read unknown base");
        if (msg.find("without a checked pointer type") == std::string::npos)
        {
            fail("wrong diagnostic for ptr read of unknown: '" + msg + "'");
        }
    }
}

// ---------------------------------------------------------------------------
// src/cli/cli_impl.ipp: package/deploy/run/check argument handling and the
// unsupported-type verification tolerance, end to end through cli::run.
// ---------------------------------------------------------------------------

void write_manifest(const std::filesystem::path& dir, std::string_view name,
                    std::string_view version)
{
    write_text_file(dir / "curlee.package",
                    "CURLEE_PACKAGE_V1\nformat_version=1\nname=" +
                        std::string(name) + "\nversion=" +
                        std::string(version) + "\n");
}

void expect_cli(const std::vector<std::string>& argv, int want_rc,
                const char* want_err, const char* what)
{
    std::string out;
    std::string err;
    const int rc = run_cli_capture(argv, out, err);
    if (rc != want_rc)
    {
        fail(std::string("wrong exit code for ") + what + ": got " +
             std::to_string(rc) + ", stderr: " + err);
    }
    if (want_err != nullptr)
    {
        expect_contains(err, want_err, what);
    }
}

void check_cli_package_verify_args()
{
    // Bad: `package` without a verify subcommand explains the usage.
    expect_cli({"curlee", "package"}, 2,
               "expected curlee package verify <package-dir>",
               "package without args");
    // Bad: `package` with a non-verify subcommand explains the usage.
    expect_cli({"curlee", "package", "frobnicate", "x"}, 2,
               "expected curlee package verify <package-dir>",
               "package unknown subcommand");
}

void check_cli_package_flag_args()
{
    namespace fs = std::filesystem;
    unsetenv("CURLEE_STDLIB_ROOT");
    const fs::path dir = temp_path("curlee_cov5c_pkgflags");
    fs::remove_all(dir);
    const fs::path pkgdir = dir / "pkg-acme";
    write_manifest(pkgdir, "acme", "1.0.0");
    const fs::path entry = dir / "entry.curlee";
    write_text_file(entry,
                    "fn main() -> Int {\n  return 0;\n}\n");
    const fs::path lock = dir / "deps.lock";
    const std::string pkg = "--package=" + pkgdir.string();

    // Bad: a dangling --package flag names the problem (deps, run, check).
    expect_cli({"curlee", "deps", "lock", entry.string(), lock.string(),
                "--package"},
               2, "expected path after --package",
               "deps dangling package");
    expect_cli({"curlee", "run", entry.string(), "--package"}, 2,
               "expected path after --package", "run dangling package");
    expect_cli({"curlee", "check", entry.string(), "--package"}, 2,
               "expected path after --package", "check dangling package");
    // Bad: an empty --package= value names the problem (deps, run, check).
    expect_cli({"curlee", "deps", "lock", "--package=", entry.string(),
                lock.string()},
               2, "expected path after --package=",
               "deps empty package");
    expect_cli({"curlee", "run", "--package=", entry.string()}, 2,
               "expected path after --package=", "run empty package");
    expect_cli({"curlee", "check", "--package=", entry.string()}, 2,
               "expected path after --package=", "check empty package");
    // Happy: a valid --package dir flows through parsing (deps, check).
    expect_cli({"curlee", "deps", "lock", pkg, entry.string(),
                lock.string()},
               0, nullptr, "deps valid package");
    expect_cli({"curlee", "check", pkg, entry.string()}, 0, nullptr,
               "check valid package");
    // Happy: an absolute entry with an explicit --root skips the join.
    expect_cli({"curlee", "deps", "lock", "--root", dir.string(),
                entry.string(), lock.string()},
               0, nullptr, "deps absolute entry with root");
    fs::remove_all(dir);
}

void check_cli_package_import_lock()
{
    // Happy: locking an entry that imports a package module pins the
    // package dependency id; a non-matching package in the list is
    // skipped while pinning.
    namespace fs = std::filesystem;
    const fs::path dir = temp_path("curlee_cov5c_pkglock");
    fs::remove_all(dir);
    const fs::path pkg_hello = dir / "pkgs" / "hello";
    write_manifest(pkg_hello, "hello", "1.0.0");
    write_text_file(pkg_hello / "greet.curlee",
                    "fn greet() -> Int {\n  return 40;\n}\n");
    const fs::path pkg_decoy = dir / "pkgs" / "decoy";
    write_manifest(pkg_decoy, "decoy", "9.9.9");
    write_text_file(pkg_decoy / "other.curlee",
                    "fn other() -> Int {\n  return 1;\n}\n");
    const fs::path entry = dir / "app" / "main.curlee";
    write_text_file(entry,
                    "import pkg.hello.greet;\n\n"
                    "fn main() -> Int {\n"
                    "  return pkg.hello.greet.greet();\n}\n");
    const fs::path lock = dir / "app" / "deps.lock";
    expect_cli({"curlee", "deps", "lock",
                "--package=" + pkg_decoy.string(),
                "--package=" + pkg_hello.string(), entry.string(),
                lock.string()},
               0, nullptr, "deps lock with package import");
    std::error_code ec;
    if (!fs::exists(lock, ec))
    {
        fail("expected deps lock to write a lockfile");
    }
    std::ifstream in(lock, std::ios::binary);
    std::string pinned((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
    expect_contains(pinned, "pkg/hello@1.0.0", "package pin");
    fs::remove_all(dir);
}

void check_cli_package_root_failures()
{
    namespace fs = std::filesystem;
    const fs::path dir = temp_path("curlee_cov5c_pkgroots");
    fs::remove_all(dir);
    const fs::path entry = dir / "entry.curlee";
    write_text_file(entry,
                    "fn main() -> Int {\n  return 0;\n}\n");
    const fs::path lock = dir / "deps.lock";
    const fs::path empty = dir / "empty-pkg";
    fs::create_directories(empty);

    // Bad: a package dir without a manifest fails the load.
    expect_cli({"curlee", "deps", "lock",
                "--package=" + empty.string(), entry.string(),
                lock.string()},
               1, "error: deps lock failed: ", "deps missing manifest");
    expect_cli({"curlee", "run", "--package=" + empty.string(),
                entry.string()},
               1, "error: run failed: ", "run missing manifest");
    // Bad: two package dirs sharing a manifest name fail the load.
    const fs::path dup_a = dir / "dup-a";
    const fs::path dup_b = dir / "dup-b";
    write_manifest(dup_a, "dup", "1.0.0");
    write_manifest(dup_b, "dup", "2.0.0");
    expect_cli({"curlee", "deps", "lock", "--package=" + dup_a.string(),
                "--package=" + dup_b.string(), entry.string(),
                lock.string()},
               1, "duplicate package name 'dup'",
               "deps duplicate package");
    fs::remove_all(dir);
}

void check_cli_unsupported_type_tolerance()
{
    namespace fs = std::filesystem;
    const fs::path dir = temp_path("curlee_cov5c_stringtol");
    fs::remove_all(dir);
    const std::string ghost =
        "ghost fn g(x: String) -> Int { return 0; }\n"
        "fn main() -> Int { return 0; }\n";
    // Happy: a program whose only verification diagnostic is an
    // unsupported-type notice still checks clean.
    const fs::path entry = dir / "entry.curlee";
    write_text_file(entry, ghost);
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", entry.string()}, out, err);
        if (rc != 0)
        {
            fail("expected unsupported-type-only check to pass: " + err);
        }
    }
    // Happy: the same tolerance applies to imported modules.
    const fs::path mod = dir / "ghostmod.curlee";
    write_text_file(mod,
                    "ghost fn g(x: String) -> Int { return 0; }\n"
                    "fn helper() -> Int { return 0; }\n");
    const fs::path importer = dir / "importer.curlee";
    write_text_file(importer,
                    "import ghostmod;\n"
                    "fn main() -> Int { return 0; }\n");
    {
        std::string out;
        std::string err;
        const int rc = run_cli_capture(
            {"curlee", "check", importer.string()}, out, err);
        if (rc != 0)
        {
            fail("expected unsupported-type-only import to pass: " + err);
        }
    }
    fs::remove_all(dir);
}

} // namespace

int main()
{
    check_package_name_version_matrix();
    check_total_converter_box_ptr_arms();
    check_predicate_lowering_cov5c();
    check_collect_member_chain_arms();
    check_total_converter_hex_arms();
    check_scan_box_expr_arms();
    check_scan_box_stmt_arms();
    check_collect_identifiers_box_ptr();
    check_emit_extern_box_return();
    check_emit_box_forged_arms();
    check_emit_box_index_ptr_arms();
    check_cli_package_verify_args();
    check_cli_package_flag_args();
    check_cli_package_import_lock();
    check_cli_package_root_failures();
    check_cli_unsupported_type_tolerance();
    std::cout << "coverage_cov5c_smallfile_tests: all passed\n";
    return 0;
}
