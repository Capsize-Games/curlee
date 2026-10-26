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

static Pred make_binary(TokenKind op, Pred lhs, Pred rhs)
{
    PredBinary binary{.op = op,
                      .lhs = std::make_unique<Pred>(std::move(lhs)),
                      .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(binary)};
}

static Pred make_name(std::string_view name)
{
    return Pred{.span = Span{}, .node = PredName{.name = name}};
}

static Pred make_int(std::string_view lexeme)
{
    return Pred{.span = Span{},
                    .node = PredInt{.lexeme = std::string(lexeme)}};
}

static curlee::parser::Function::Param int_param(std::string_view name)
{
    curlee::parser::Function::Param out;
    out.name = name;
    out.type = type_name("Int");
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

static curlee::parser::StaticVarDecl int_static(std::string_view name,
                                               bool ext,
                                               bool constant)
{
    using namespace curlee::verification;
    curlee::parser::StaticVarDecl decl;
    decl.name = name;
    decl.type = type_name("Int");
    decl.value = int_expr("0");
    decl.is_extern = ext;
    decl.is_const = constant;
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

static void add_writer_bad(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function writer;
    writer.name = "writer";
    writer.modifies = std::vector<curlee::parser::ModifiesName>();
    writer.modifies->push_back(
        curlee::parser::ModifiesName{.name = "s"});
    writer.body.stmts.push_back(assigns("s", "1"));
    writer.ensures.push_back(make_binary(TokenKind::Greater,
                                         make_name("s"),
                                         make_int("0")));
    program.functions.push_back(std::move(writer));
    curlee::parser::Function bad;
    bad.name = "bad";
    bad.modifies = std::vector<curlee::parser::ModifiesName>();
    bad.body.stmts.push_back(assigns("s", "2"));
    program.functions.push_back(std::move(bad));
}

static void add_caller_relay(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function caller;
    caller.name = "caller";
    caller.modifies = std::vector<curlee::parser::ModifiesName>();
    caller.modifies->push_back(
        curlee::parser::ModifiesName{.name = "e"});
    caller.body.stmts.push_back(calls("writer"));
    caller.body.stmts.push_back(calls("missing_fn"));
    program.functions.push_back(std::move(caller));
    curlee::parser::Function relay;
    relay.name = "relay";
    relay.body.stmts.push_back(calls("writer"));
    program.functions.push_back(std::move(relay));
}

static void add_shad_rest(curlee::parser::Program& program)
{
    using namespace curlee::verification;
    curlee::parser::Function shad;
    shad.name = "shad";
    shad.params.push_back(int_param("s"));
    shad.ensures.push_back(make_binary(TokenKind::Greater,
                                       make_name("s"),
                                       make_int("0")));
    program.functions.push_back(std::move(shad));
    curlee::parser::Function ext;
    ext.name = "ext";
    ext.is_extern = true;
    program.functions.push_back(std::move(ext));
    curlee::parser::Function plain;
    plain.name = "plain";
    program.functions.push_back(std::move(plain));
    curlee::parser::Function selfy;
    selfy.name = "selfy";
    selfy.body.stmts.push_back(calls("selfy"));
    selfy.body.stmts.push_back(assigns("s", "3"));
    program.functions.push_back(std::move(selfy));
    curlee::parser::Function pickey;
    pickey.name = "pickey";
    pickey.modifies = std::vector<curlee::parser::ModifiesName>();
    pickey.modifies->push_back(
        curlee::parser::ModifiesName{.name = "nosuch"});
    program.functions.push_back(std::move(pickey));
}

static void build_effects_program(curlee::parser::Program& program)
{
    program.statics.push_back(int_static("s", false, false));
    program.statics.push_back(int_static("e", true, false));
    program.statics.push_back(int_static("cold", false, true));
    add_writer_bad(program);
    add_caller_relay(program);
    add_shad_rest(program);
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

static void check_effects_writes()
{
    using namespace curlee::verification;
    curlee::parser::Program program;
    build_effects_program(program);
    const StaticEffects effects = compute_static_effects(program);
    if (!effects.writes_of("writer").contains("s"))
    {
        fail("expected writer to write s");
    }
    if (!effects.writes_of("caller").contains("e"))
    {
        fail("expected caller to write its declared frame");
    }
    if (!effects.writes_of("relay").contains("s"))
    {
        fail("expected relay to write s through writer");
    }
    if (!effects.writes_of("ext").contains("e"))
    {
        fail("expected an extern fn to write the extern static");
    }
    if (!effects.writes_of("selfy").contains("s"))
    {
        fail("expected selfy to write s");
    }
    if (!effects.writes_of("nope").empty())
    {
        fail("expected unknown writes to be empty");
    }
}

static void check_effects_frames()
{
    using namespace curlee::verification;
    curlee::parser::Program program;
    build_effects_program(program);
    const StaticEffects effects = compute_static_effects(program);
    const auto bad_hits = violations_of(effects, "bad");
    if (bad_hits.size() != 1 || !bad_hits[0].callee.empty() ||
        bad_hits[0].static_name != "s")
    {
        fail("expected one direct frame violation for bad");
    }
    const auto caller_hits = violations_of(effects, "caller");
    if (caller_hits.size() != 1 ||
        caller_hits[0].callee != "writer" ||
        caller_hits[0].static_name != "s")
    {
        fail("expected one transitive frame violation for caller");
    }
    if (!violations_of(effects, "writer").empty() ||
        !violations_of(effects, "pickey").empty())
    {
        fail("expected no frame violation for writer or pickey");
    }
}

static void check_effects_contracts()
{
    using namespace curlee::verification;
    curlee::parser::Program program;
    build_effects_program(program);
    const StaticEffects effects = compute_static_effects(program);
    if (!effects.contract_statics_of("writer").contains("s"))
    {
        fail("expected writer's contract to mention s");
    }
    if (!effects.contract_statics_of("shad").empty() ||
        !effects.contract_statics_of("nope").empty())
    {
        fail("expected no contract statics for shad or nope");
    }
    if (!effects.mentions_static("caller", "s"))
    {
        fail("expected caller to mention s via writer");
    }
    if (!effects.mentions_static("caller", "e"))
    {
        fail("expected caller to mention its framed static e");
    }
    if (effects.mentions_static("nope", "s"))
    {
        fail("expected no mention of s by nope");
    }
    if (!effects.touches_of("caller").contains("s"))
    {
        fail("expected caller to touch s");
    }
    if (!effects.touches_of("ext").empty() ||
        !effects.touches_of("nope").empty())
    {
        fail("expected ext and nope to touch nothing");
    }
}


int main()
{
    check_effects_writes();
    check_effects_frames();
    check_effects_contracts();

    std::cout << "verification_predicate_lowering_covm6_tests: all passed\n";
    return 0;
}
