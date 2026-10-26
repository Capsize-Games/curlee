// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary

#include <cstdlib>
#include <curlee/types/type.h>
#include <curlee/verification/ghost_unfold.h>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <curlee/verification/static_effects.h>
#include <curlee/verification/total_expr_pred.h>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

using curlee::lexer::TokenKind;
using curlee::parser::Pred;
using curlee::parser::PredBinary;
using curlee::parser::PredBool;
using curlee::parser::PredGroup;
using curlee::parser::PredInt;
using curlee::parser::PredName;
using curlee::parser::PredUnary;
using curlee::source::Span;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::parser::TypeName type_name(std::string_view name)
{
    curlee::parser::TypeName out;
    out.name = name;
    return out;
}

static curlee::parser::Expr int_expr(const char* lexeme)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::IntExpr{lexeme};
    return out;
}

static curlee::parser::Expr name_expr(std::string_view name)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::NameExpr{name};
    return out;
}

static curlee::parser::Expr call_expr(
    std::string_view callee, std::vector<curlee::parser::Expr> args)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::CallExpr{
        .callee = std::make_unique<curlee::parser::Expr>(
            name_expr(callee)),
        .args = std::move(args)};
    return out;
}

static curlee::parser::StaticVarDecl frame_static(std::string_view name)
{
    using namespace curlee::verification;
    curlee::parser::StaticVarDecl decl;
    decl.name = name;
    decl.type = type_name("Int");
    decl.value = int_expr("0");
    return decl;
}

static curlee::parser::Stmt assigns(std::string_view name,
                                   const char* value)
{
    using namespace curlee::verification;
    curlee::parser::Stmt stmt;
    stmt.node = curlee::parser::AssignStmt{.name = name,
                                           .value = int_expr(value)};
    return stmt;
}

static curlee::parser::Stmt calls(std::string_view callee)
{
    using namespace curlee::verification;
    curlee::parser::Stmt stmt;
    stmt.node = curlee::parser::ExprStmt{
        call_expr(callee, {})};
    return stmt;
}

static void add_frame_writers(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    program.statics.push_back(frame_static("s1"));
    program.statics.push_back(frame_static("s2"));
    curlee::parser::Function writer1;
    writer1.name = "writer1";
    writer1.modifies = std::vector<curlee::parser::ModifiesName>();
    writer1.modifies->push_back(
        curlee::parser::ModifiesName{.name = "s1"});
    writer1.body.stmts.push_back(assigns("s1", "1"));
    program.functions.push_back(std::move(writer1));
    curlee::parser::Function writer2;
    writer2.name = "writer2";
    writer2.modifies = std::vector<curlee::parser::ModifiesName>();
    writer2.modifies->push_back(
        curlee::parser::ModifiesName{.name = "s2"});
    writer2.body.stmts.push_back(assigns("s2", "2"));
    program.functions.push_back(std::move(writer2));
}

static void add_frame_callers(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function caller2;
    caller2.name = "caller2";
    caller2.modifies = std::vector<curlee::parser::ModifiesName>();
    caller2.modifies->push_back(
        curlee::parser::ModifiesName{.name = "s2"});
    caller2.body.stmts.push_back(calls("missing_fn"));
    caller2.body.stmts.push_back(calls("writer1"));
    program.functions.push_back(std::move(caller2));
    curlee::parser::Function caller3;
    caller3.name = "caller3";
    caller3.modifies = std::vector<curlee::parser::ModifiesName>();
    caller3.modifies->push_back(
        curlee::parser::ModifiesName{.name = "s2"});
    caller3.body.stmts.push_back(calls("writer2"));
    caller3.body.stmts.push_back(calls("writer1"));
    program.functions.push_back(std::move(caller3));
    curlee::parser::Function framed;
    framed.name = "framed";
    framed.modifies = std::vector<curlee::parser::ModifiesName>();
    framed.modifies->push_back(
        curlee::parser::ModifiesName{.name = "s1"});
    framed.body.stmts.push_back(calls("writer1"));
    program.functions.push_back(std::move(framed));
    curlee::parser::Function ext2;
    ext2.name = "ext2";
    ext2.is_extern = true;
    ext2.modifies = std::vector<curlee::parser::ModifiesName>();
    ext2.modifies->push_back(
        curlee::parser::ModifiesName{.name = "s1"});
    program.functions.push_back(std::move(ext2));
}

static void build_frame_program(curlee::parser::Program& program)
{
    add_frame_writers(program);
    add_frame_callers(program);
}

static std::vector<curlee::verification::FrameViolation> violations_of(
    const curlee::verification::StaticEffects& effects,
    std::string_view name)
{
    using namespace curlee::verification;
    std::vector<FrameViolation> found;
    for (const auto& violation : effects.frame_violations)
    {
        if (violation.function == name)
        {
            found.push_back(violation);
        }
    }
    return found;
}

static void check_frame_blame()
{
    using namespace curlee::verification;
    curlee::parser::Program program;
    build_frame_program(program);
    const StaticEffects effects = compute_static_effects(program);
    const auto caller2_hits = violations_of(effects, "caller2");
    if (caller2_hits.size() != 1 ||
        caller2_hits[0].callee != "writer1" ||
        caller2_hits[0].static_name != "s1")
    {
        fail("expected caller2 to blame writer1 for s1");
    }
    const auto caller3_hits = violations_of(effects, "caller3");
    if (caller3_hits.size() != 1 ||
        caller3_hits[0].callee != "writer1" ||
        caller3_hits[0].static_name != "s1")
    {
        fail("expected caller3 to skip writer2 and blame writer1");
    }
    if (!violations_of(effects, "framed").empty() ||
        !violations_of(effects, "ext2").empty() ||
        !violations_of(effects, "writer1").empty() ||
        !violations_of(effects, "writer2").empty())
    {
        fail("expected no violations for framed, extern, or writers");
    }
}


int main()
{
    check_frame_blame();

    std::cout << "verification_predicate_lowering_covm7_tests: all passed\n";
    return 0;
}
