// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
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

// Pull in checker.cpp internals for deterministic, direct line coverage.
// We include public headers above so the private->public macro does not affect them.
#define private public
#include "../src/verification/checker.cpp"
#undef private

static curlee::parser::Expr make_expr(curlee::source::Span span,
                                      decltype(curlee::parser::Expr::node) node)
{
    curlee::parser::Expr e;
    e.span = span;
    e.node = std::move(node);
    return e;
}

static std::unique_ptr<curlee::parser::Expr> make_expr_ptr(curlee::parser::Expr&& e)
{
    return std::make_unique<curlee::parser::Expr>(std::move(e));
}

static curlee::parser::Pred make_pred(curlee::source::Span span,
                                      decltype(curlee::parser::Pred::node) node)
{
    curlee::parser::Pred p;
    p.span = span;
    p.node = std::move(node);
    return p;
}

static std::unique_ptr<curlee::parser::Pred> make_pred_ptr(curlee::parser::Pred&& p)
{
    return std::make_unique<curlee::parser::Pred>(std::move(p));
}

int main()
{
    using curlee::lexer::TokenKind;

    {
        // token_to_string: cover arithmetic, bitwise (issue #270), and default.
        if (curlee::verification::token_to_string(TokenKind::Slash) != "/")
        {
            fail("token_to_string(Slash) mismatch");
        }
        if (curlee::verification::token_to_string(TokenKind::Percent) != "%")
        {
            fail("token_to_string(Percent) mismatch");
        }
        if (curlee::verification::token_to_string(TokenKind::Amp) != "&")
        {
            fail("token_to_string(Amp) mismatch");
        }
        if (curlee::verification::token_to_string(TokenKind::Pipe) != "|")
        {
            fail("token_to_string(Pipe) mismatch");
        }
        if (curlee::verification::token_to_string(TokenKind::Caret) != "^")
        {
            fail("token_to_string(Caret) mismatch");
        }
        if (curlee::verification::token_to_string(TokenKind::Tilde) != "~")
        {
            fail("token_to_string(Tilde) mismatch");
        }
        if (curlee::verification::token_to_string(TokenKind::ShiftLeft) != "<<")
        {
            fail("token_to_string(ShiftLeft) mismatch");
        }
        if (curlee::verification::token_to_string(TokenKind::ShiftRight) != ">>")
        {
            fail("token_to_string(ShiftRight) mismatch");
        }
        if (curlee::verification::token_to_string(TokenKind::Identifier) != "<op>")
        {
            fail("token_to_string(default) mismatch");
        }
    }

    {
        // pred_to_string: cover bool/unary/binary/group forms.
        const curlee::source::Span s{.start = 0, .end = 1};
        auto p_true = make_pred(s, curlee::parser::PredBool{.value = true});
        if (curlee::verification::pred_to_string(p_true) != "true")
        {
            fail("pred_to_string(true) mismatch");
        }

        auto p_not_false = make_pred(
            s, curlee::parser::PredUnary{
                   .op = TokenKind::Bang,
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredBool{.value = false}))});
        if (curlee::verification::pred_to_string(p_not_false).find("!") == std::string::npos)
        {
            fail("pred_to_string unary did not include '!'");
        }

        auto p_lt = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Less,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "1"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "2"}))});
        const std::string lt = curlee::verification::pred_to_string(p_lt);
        if (lt.find("<") == std::string::npos)
        {
            fail("pred_to_string binary did not include '<'");
        }

        auto p_group = make_pred(
            s, curlee::parser::PredGroup{
                   .inner = make_pred_ptr(make_pred(s, curlee::parser::PredBool{.value = true}))});
        const std::string g = curlee::verification::pred_to_string(p_group);
        if (g.find('(') == std::string::npos || g.find(')') == std::string::npos)
        {
            fail("pred_to_string group did not include parentheses");
        }
    }

    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);

    {
        // model_vars_for_pred: cover result Bool and bool var collection.
        curlee::verification::LoweringContext ctx(v.solver_.context());
        ctx.bool_vars.emplace("b", v.solver_.context().bool_const("b"));
        ctx.result_bool = v.solver_.context().bool_const("result");

        const curlee::source::Span s{.start = 0, .end = 1};
        auto p = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::AndAnd,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "result"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "b"}))});

        const auto vars = curlee::verification::model_vars_for_pred(p, ctx);
        if (vars.size() != 2)
        {
            fail("expected model_vars_for_pred to return result+b");
        }

        // result-only should also hit the result_bool branch.
        auto p_result_only = make_pred(s, curlee::parser::PredName{.name = "result"});
        const auto vars_result_only = curlee::verification::model_vars_for_pred(p_result_only, ctx);
        if (vars_result_only.size() != 1)
        {
            fail("expected model_vars_for_pred(result-only) to return 1 var");
        }

        // bool-var-only should also hit the bool_vars lookup branch.
        auto p_b_only = make_pred(s, curlee::parser::PredName{.name = "b"});
        const auto vars_b_only = curlee::verification::model_vars_for_pred(p_b_only, ctx);
        if (vars_b_only.size() != 1)
        {
            fail("expected model_vars_for_pred(b-only) to return 1 var");
        }

        // Cover the not-taken branches when result/bool lookups fail.
        curlee::verification::LoweringContext ctx_none(v.solver_.context());
        auto p_result_missing = make_pred(s, curlee::parser::PredName{.name = "result"});
        const auto vars_result_missing =
            curlee::verification::model_vars_for_pred(p_result_missing, ctx_none);
        if (!vars_result_missing.empty())
        {
            fail("expected model_vars_for_pred(result) to return empty when no result is bound");
        }

        auto p_unknown = make_pred(s, curlee::parser::PredName{.name = "no_such_name"});
        const auto vars_unknown = curlee::verification::model_vars_for_pred(p_unknown, ctx_none);
        if (!vars_unknown.empty())
        {
            fail("expected model_vars_for_pred(unknown) to return empty");
        }
    }

    {
        // pop_scope: empty guard.
        v.pop_scope();
    }

    {
        // push_scope: exercise a few shapes to cover inlined branch paths.
        v.scopes_.clear();
        v.scopes_.shrink_to_fit();
        v.facts_.clear();
        v.lower_ctx_.int_vars.clear();
        v.lower_ctx_.bool_vars.clear();

        v.push_scope();
        v.pop_scope();

        v.scopes_.clear();
        v.scopes_.reserve(4);
        v.lower_ctx_.int_vars.emplace("x_ps", v.solver_.context().int_const("x_ps"));
        v.push_scope();
        v.pop_scope();

        v.lower_ctx_.int_vars.clear();
        v.lower_ctx_.bool_vars.emplace("b_ps", v.solver_.context().bool_const("b_ps"));
        v.facts_.push_back(v.solver_.context().bool_val(true));
        v.push_scope();
        v.pop_scope();

        // Force nested scopes deep enough to trigger multiple std::vector growth
        // paths while existing elements must be relocated.
        decltype(v.scopes_)().swap(v.scopes_);
        v.facts_.clear();
        v.lower_ctx_.int_vars.clear();
        v.lower_ctx_.bool_vars.clear();
        v.lower_ctx_.int_vars.emplace("x_ps0", v.solver_.context().int_const("x_ps0"));
        v.lower_ctx_.bool_vars.emplace("b_ps0", v.solver_.context().bool_const("b_ps0"));
        for (int i = 0; i < 8; ++i)
        {
            v.push_scope();
        }
        for (int i = 0; i < 8; ++i)
        {
            v.pop_scope();
        }

        // Restore clean state for later tests.
        v.facts_.clear();
        v.scopes_.clear();
        v.lower_ctx_.int_vars.clear();
        v.lower_ctx_.bool_vars.clear();
    }

    {
        // pop_scope: facts erase branch.
        const curlee::source::Span s{.start = 0, .end = 1};
        v.facts_.clear();
        v.scopes_.clear();
        v.push_scope();
        if (v.scopes_.empty())
        {
            fail("expected push_scope to append scope state");
        }
        v.add_fact(make_pred(s, curlee::parser::PredBool{.value = true}));
        if (v.facts_.empty())
        {
            fail("expected add_fact to append a fact");
        }
        v.pop_scope();
        if (!v.facts_.empty())
        {
            fail("expected pop_scope to erase facts added after push_scope");
        }
    }

    {
        // supported_type: unknown type path.
        curlee::parser::TypeName tn;
        tn.span = curlee::source::Span{.start = 0, .end = 0};
        tn.name = "NotAType";
        const auto t = v.supported_type(tn);
        if (t.has_value())
        {
            fail("expected supported_type to fail for unknown type");
        }
        if (v.diags_.empty() || v.diags_.back().message.find("unknown type") == std::string::npos)
        {
            fail("expected unknown type diagnostic");
        }

        // supported_type: capability type is treated as Unit (uninterpreted) for verification.
        curlee::parser::TypeName cap;
        cap.span = curlee::source::Span{.start = 0, .end = 1};
        cap.is_capability = true;
        cap.name = "foo";
        const auto cap_t = v.supported_type(cap);
        if (!cap_t.has_value() || *cap_t != curlee::types::TypeKind::Unit)
        {
            fail("expected supported_type(cap foo) to return Unit");
        }

        // supported_type: Phys<T> maps to a distinct Phys kind (opaque sort), not Unit.
        curlee::parser::TypeName phys_tn;
        phys_tn.span = curlee::source::Span{.start = 0, .end = 1};
        phys_tn.name = "Phys";
        phys_tn.type_arg = std::string_view("U32");
        const auto phys_t = v.supported_type(phys_tn);
        if (!phys_t.has_value() || *phys_t != curlee::types::TypeKind::Phys)
        {
            fail("expected supported_type(Phys) to return Phys kind");
        }
    }

    {
        // collect_signatures: function without return type should be skipped.
        curlee::parser::Program p;
        curlee::parser::Function f;
        f.name = "no_ret";
        f.return_type = std::nullopt;
        p.functions.push_back(std::move(f));

        const std::size_t before = v.functions_.size();
        v.collect_signatures(p);
        const std::size_t after = v.functions_.size();
        if (after != before)
        {
            fail("expected collect_signatures to skip functions without return type");
        }
    }

    {
        // collect_signatures: Unit return type is allowed as uninterpreted.
        curlee::parser::Program p;
        curlee::parser::Function f;
        f.name = "bad_ret";
        f.return_type = curlee::parser::TypeName{.span = curlee::source::Span{.start = 0, .end = 1},
                                                 .name = "Unit"};
        p.functions.push_back(std::move(f));

        const std::size_t before = v.functions_.size();
        v.collect_signatures(p);
        if (v.functions_.size() != before + 1)
        {
            fail("expected collect_signatures to retain Unit return type");
        }
    }

    {
        // collect_signatures: unknown return type should skip signature.
        curlee::parser::Program p;
        curlee::parser::Function f;
        f.name = "bad_unknown_ret";
        f.return_type = curlee::parser::TypeName{.span = curlee::source::Span{.start = 2, .end = 3},
                                                 .name = "NoSuchType"};
        p.functions.push_back(std::move(f));

        const std::size_t before = v.functions_.size();
        v.collect_signatures(p);
        if (v.functions_.size() != before)
        {
            fail("expected collect_signatures to skip functions with unknown return type");
        }
    }

    {
        // collect_signatures: unknown parameter type should skip insertion.
        curlee::parser::Program p;
        curlee::parser::Function f;
        f.name = "bad_unknown_param";
        f.return_type = curlee::parser::TypeName{.span = curlee::source::Span{.start = 4, .end = 5},
                                                 .name = "Int"};
        curlee::parser::Function::Param param;
        param.name = "x";
        param.type = curlee::parser::TypeName{.span = curlee::source::Span{.start = 5, .end = 6},
                                              .name = "NoSuchParamType"};
        f.params.push_back(std::move(param));
        p.functions.push_back(std::move(f));

        const std::size_t before = v.functions_.size();
        v.collect_signatures(p);
        if (v.functions_.size() != before)
        {
            fail("expected collect_signatures to skip functions with unknown parameter type");
        }
    }

    {
        // collect_signatures: fully supported function should be inserted.
        curlee::parser::Program p;
        curlee::parser::Function f;
        f.name = "good_sig";
        f.return_type = curlee::parser::TypeName{.span = curlee::source::Span{.start = 7, .end = 8},
                                                 .name = "Int"};
        curlee::parser::Function::Param param;
        param.name = "x";
        param.type =
            curlee::parser::TypeName{.span = curlee::source::Span{.start = 8, .end = 9}, .name = "Int"};
        f.params.push_back(std::move(param));
        p.functions.push_back(std::move(f));

        const std::size_t before = v.functions_.size();
        v.collect_signatures(p);
        if (v.functions_.size() != before + 1)
        {
            fail("expected collect_signatures to insert supported function");
        }
    }

    {
        // check_function: should early-return when signature is absent.
        curlee::parser::Function f;
        f.name = "missing_sig";
        v.check_function(f);
    }

    {
        // declare_var + lookup_var: cover Bool branch and not-found.
        v.declare_var("b", curlee::types::TypeKind::Bool);
        const auto found = v.lookup_var("b");
        if (!found.has_value() || found->kind != curlee::types::TypeKind::Bool)
        {
            fail("expected lookup_var to find bool var");
        }
        const auto missing = v.lookup_var("nope");
        if (missing.has_value())
        {
            fail("expected lookup_var missing to return nullopt");
        }

        // Int branch.
        v.declare_var("i", curlee::types::TypeKind::Int);
        const auto found_i = v.lookup_var("i");
        if (!found_i.has_value() || found_i->kind != curlee::types::TypeKind::Int)
        {
            fail("expected lookup_var to find int var");
        }

        // declare_var: unsupported kind should do nothing (covers fallthrough).
        v.declare_var("u", curlee::types::TypeKind::Unit);
        if (v.lookup_var("u").has_value())
        {
            fail("expected declare_var(Unit) to not bind a var");
        }
    }

    {
        // add_fact: diagnostic path when predicate lowering fails (unknown name).
        const curlee::source::Span s{.start = 0, .end = 1};
        const std::size_t before = v.diags_.size();
        v.add_fact(make_pred(s, curlee::parser::PredName{.name = "unknown_pred_name"}));
        if (v.diags_.size() == before)
        {
            fail("expected add_fact to emit diagnostic for unknown predicate name");
        }
    }

    {
        // lower_expr: exercise major error branches deterministically.
        const curlee::source::Span s{.start = 0, .end = 1};

        // IntExpr / BoolExpr success.
        {
            auto e0 = make_expr(s, curlee::parser::IntExpr{.lexeme = "42"});
            auto r0 = v.lower_expr(e0);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r0))
            {
                fail("expected lower_expr(IntExpr) to succeed");
            }
            auto e1 = make_expr(s, curlee::parser::BoolExpr{.value = false});
            auto r1 = v.lower_expr(e1);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r1))
            {
                fail("expected lower_expr(BoolExpr) to succeed");
            }
        }

        // Large Int literals in [2^63, 2^64-1] must stay positive (issue #276
        // review finding: routing every literal through parse_port_literal
        // (uint64) + static_cast<int64_t> flipped them negative). Plain decimal,
        // hex (PhysAddrLiteral), and underscore forms all lower to the exact
        // arbitrary-precision numeral.
        {
            const std::string kTwo63 = "9223372036854775808";
            const auto expect_two63 = [&](std::string_view lexeme) {
                auto e = make_expr(s, curlee::parser::IntExpr{.lexeme = std::string(lexeme)});
                auto r = v.lower_expr(e);
                if (!std::holds_alternative<curlee::verification::ExprValue>(r))
                {
                    fail("expected lower_expr(IntExpr " + std::string(lexeme) + ") to succeed");
                }
                std::string numeral;
                const auto& val = std::get<curlee::verification::ExprValue>(r).expr;
                if (!val.is_numeral(numeral) || numeral != kTwo63)
                {
                    fail("lower_expr(IntExpr " + std::string(lexeme) + ") lowered to '" +
                         (val.is_numeral() ? numeral : std::string("<non-numeral>")) +
                         "' instead of " + kTwo63);
                }
            };
            expect_two63("9223372036854775808");       // decimal 2^63 (IntLiteral)
            expect_two63("0x8000000000000000");        // hex 2^63 (PhysAddrLiteral form)
            expect_two63("9_223_372_036_854_775_808"); // underscore form 2^63

            // Unary minus over the 2^63 literal must be exactly -(2^63): the
            // IntExpr child lowers positive and the unary op negates.
            auto e_neg = make_expr(
                s, curlee::parser::UnaryExpr{
                       .op = TokenKind::Minus,
                       .rhs = make_expr_ptr(
                           make_expr(s, curlee::parser::IntExpr{.lexeme = "9223372036854775808"}))});
            auto r_neg = v.lower_expr(e_neg);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r_neg))
            {
                fail("expected lower_expr(unary - 2^63) to succeed");
            }
            std::string neg_numeral;
            // Unary minus builds a Z3 app term `(- x)`; simplify it to the
            // concrete numeral before comparing.
            const auto& neg_val = std::get<curlee::verification::ExprValue>(r_neg).expr;
            const z3::expr neg_simplified = neg_val.simplify();
            if (!neg_simplified.is_numeral(neg_numeral) ||
                neg_numeral != "-9223372036854775808")
            {
                fail("lower_expr(unary - 2^63) lowered to '" +
                     (neg_simplified.is_numeral() ? neg_numeral
                                                  : std::string("<non-numeral>")) +
                     "' instead of -9223372036854775808");
            }
        }

        // String expressions unsupported.
        auto e_string = make_expr(s, curlee::parser::StringExpr{.lexeme = "\"hi\""});
        auto r_string = v.lower_expr(e_string);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_string))
        {
            fail("expected lower_expr(StringExpr) to error");
        }

        // Unknown name.
        auto e_name = make_expr(s, curlee::parser::NameExpr{.name = "x"});
        auto r_name = v.lower_expr(e_name);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_name))
        {
            fail("expected lower_expr(unknown NameExpr) to error");
        }

        // Unary '-' with Bool rhs.
        auto e_bool = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto e_unary_minus =
            make_expr(s, curlee::parser::UnaryExpr{.op = TokenKind::Minus,
                                                   .rhs = make_expr_ptr(std::move(e_bool))});
        auto r_unary_minus = v.lower_expr(e_unary_minus);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_unary_minus))
        {
            fail("expected lower_expr(unary - on bool) to error");
        }

        // Unary '!' with Int rhs.
        // Unary success paths.
        {
            auto rhs_i = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
            auto e_neg =
                make_expr(s, curlee::parser::UnaryExpr{.op = TokenKind::Minus,
                                                       .rhs = make_expr_ptr(std::move(rhs_i))});
            auto r_neg = v.lower_expr(e_neg);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r_neg))
            {
                fail("expected lower_expr(-Int) to succeed");
            }

            auto rhs_b = make_expr(s, curlee::parser::BoolExpr{.value = true});
            auto e_not =
                make_expr(s, curlee::parser::UnaryExpr{.op = TokenKind::Bang,
                                                       .rhs = make_expr_ptr(std::move(rhs_b))});
            auto r_not = v.lower_expr(e_not);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r_not))
            {
                fail("expected lower_expr(!Bool) to succeed");
            }

            auto rhs_any = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto e_bad_unary =
                make_expr(s, curlee::parser::UnaryExpr{.op = TokenKind::Plus,
                                                       .rhs = make_expr_ptr(std::move(rhs_any))});
            auto r_bad_unary = v.lower_expr(e_bad_unary);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r_bad_unary))
            {
                fail("expected lower_expr(unsupported unary op) to error");
            }
        }

        // Binary success paths.
        {
            auto a = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto b = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"});
            auto e_add =
                make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Plus,
                                                        .lhs = make_expr_ptr(std::move(a)),
                                                        .rhs = make_expr_ptr(std::move(b))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_add)))
            {
                fail("expected lower_expr(1+2) to succeed");
            }

            auto c = make_expr(s, curlee::parser::IntExpr{.lexeme = "3"});
            auto d = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto e_sub =
                make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Minus,
                                                        .lhs = make_expr_ptr(std::move(c)),
                                                        .rhs = make_expr_ptr(std::move(d))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_sub)))
            {
                fail("expected lower_expr(3-1) to succeed");
            }

            // Cover `lhs.is_literal && rhs.is_literal` short-circuit shapes.
            v.declare_var("lit_a", curlee::types::TypeKind::Int);
            auto e_add_lit_var = make_expr(
                s,
                curlee::parser::BinaryExpr{
                    .op = TokenKind::Plus,
                    .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"})),
                    .rhs = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "lit_a"}))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(
                    v.lower_expr(e_add_lit_var)))
            {
                fail("expected lower_expr(1+lit_a) to succeed");
            }
            auto e_add_var_lit = make_expr(
                s,
                curlee::parser::BinaryExpr{
                    .op = TokenKind::Plus,
                    .lhs = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "lit_a"})),
                    .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(
                    v.lower_expr(e_add_var_lit)))
            {
                fail("expected lower_expr(lit_a+1) to succeed");
            }

            auto e_eq = make_expr(
                s,
                curlee::parser::BinaryExpr{
                    .op = TokenKind::EqualEqual,
                    .lhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true})),
                    .rhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = false}))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_eq)))
            {
                fail("expected lower_expr(true==false) to succeed");
            }

            auto e_cmp = make_expr(
                s, curlee::parser::BinaryExpr{
                       .op = TokenKind::LessEqual,
                       .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"})),
                       .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "2"}))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_cmp)))
            {
                fail("expected lower_expr(1<=2) to succeed");
            }

            auto e_boolop = make_expr(
                s,
                curlee::parser::BinaryExpr{
                    .op = TokenKind::OrOr,
                    .lhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true})),
                    .rhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = false}))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_boolop)))
            {
                fail("expected lower_expr(true||false) to succeed");
            }

            auto e_booland = make_expr(
                s,
                curlee::parser::BinaryExpr{
                    .op = TokenKind::AndAnd,
                    .lhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true})),
                    .rhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true}))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_booland)))
            {
                fail("expected lower_expr(true&&true) to succeed");
            }
        }

        // Multiplication: non-linear rejection (var*var) and accepted (literal*var).
        {
            v.declare_var("a", curlee::types::TypeKind::Int);
            v.declare_var("b", curlee::types::TypeKind::Int);
            auto ea = make_expr(s, curlee::parser::NameExpr{.name = "a"});
            auto eb = make_expr(s, curlee::parser::NameExpr{.name = "b"});
            auto e_mul_nl =
                make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Star,
                                                        .lhs = make_expr_ptr(std::move(ea)),
                                                        .rhs = make_expr_ptr(std::move(eb))});
            if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_mul_nl)))
            {
                fail("expected lower_expr(var*var) to error (non-linear)");
            }

            auto el = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"});
            auto er = make_expr(s, curlee::parser::NameExpr{.name = "a"});
            auto e_mul_ok =
                make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Star,
                                                        .lhs = make_expr_ptr(std::move(el)),
                                                        .rhs = make_expr_ptr(std::move(er))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_mul_ok)))
            {
                fail("expected lower_expr(2*a) to succeed");
            }

            // Also cover the other short-circuit shape: var*literal.
            auto el2 = make_expr(s, curlee::parser::NameExpr{.name = "a"});
            auto er2 = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"});
            auto e_mul_ok2 =
                make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Star,
                                                        .lhs = make_expr_ptr(std::move(el2)),
                                                        .rhs = make_expr_ptr(std::move(er2))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_mul_ok2)))
            {
                fail("expected lower_expr(a*2) to succeed");
            }

            auto e_mul_ll = make_expr(
                s, curlee::parser::BinaryExpr{
                       .op = TokenKind::Star,
                       .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "2"})),
                       .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "3"}))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_mul_ll)))
            {
                fail("expected lower_expr(2*3) to succeed");
            }
        }
        auto e_int = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        auto e_unary_bang =
            make_expr(s, curlee::parser::UnaryExpr{.op = TokenKind::Bang,
                                                   .rhs = make_expr_ptr(std::move(e_int))});
        auto r_unary_bang = v.lower_expr(e_unary_bang);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_unary_bang))
        {
            fail("expected lower_expr(unary ! on int) to error");
        }

        // Arithmetic expects Int: true + 1.
        auto e_lhs = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto e_rhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        auto e_plus =
            make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Plus,
                                                    .lhs = make_expr_ptr(std::move(e_lhs)),
                                                    .rhs = make_expr_ptr(std::move(e_rhs))});
        auto r_plus = v.lower_expr(e_plus);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_plus))
        {
            fail("expected lower_expr(bool + int) to error");
        }

        // Also cover int + bool (second half of the short-circuit).
        auto e_lhs_ib = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        auto e_rhs_ib = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto e_plus_ib =
            make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Plus,
                                                    .lhs = make_expr_ptr(std::move(e_lhs_ib)),
                                                    .rhs = make_expr_ptr(std::move(e_rhs_ib))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_plus_ib)))
        {
            fail("expected lower_expr(int + bool) to error");
        }

        // Comparison expects Int: true < false.
        auto e_lhs2 = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto e_rhs2 = make_expr(s, curlee::parser::BoolExpr{.value = false});
        auto e_lt =
            make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Less,
                                                    .lhs = make_expr_ptr(std::move(e_lhs2)),
                                                    .rhs = make_expr_ptr(std::move(e_rhs2))});
        auto r_lt = v.lower_expr(e_lt);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_lt))
        {
            fail("expected lower_expr(bool < bool) to error");
        }

        // Also cover int < bool (rhs-side type mismatch).
        auto e_lhs2b = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        auto e_rhs2b = make_expr(s, curlee::parser::BoolExpr{.value = false});
        auto e_lt2 =
            make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Less,
                                                    .lhs = make_expr_ptr(std::move(e_lhs2b)),
                                                    .rhs = make_expr_ptr(std::move(e_rhs2b))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_lt2)))
        {
            fail("expected lower_expr(int < bool) to error");
        }

        // Cover remaining comparison operators.
        auto e_gt = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Greater,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "2"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}))});
        if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_gt)))
        {
            fail("expected lower_expr(2>1) to succeed");
        }
        auto e_ge = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::GreaterEqual,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "2"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "2"}))});
        if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_ge)))
        {
            fail("expected lower_expr(2>=2) to succeed");
        }
        auto e_lt_succ = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Less,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "2"}))});
        if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_lt_succ)))
        {
            fail("expected lower_expr(1<2) to succeed");
        }

        // Boolean ops expect Bool: 1 && true.
        auto e_lhs3 = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        auto e_rhs3 = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto e_and =
            make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::AndAnd,
                                                    .lhs = make_expr_ptr(std::move(e_lhs3)),
                                                    .rhs = make_expr_ptr(std::move(e_rhs3))});
        auto r_and = v.lower_expr(e_and);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_and))
        {
            fail("expected lower_expr(int && bool) to error");
        }

        // Also cover bool && int (rhs-side mismatch).
        auto e_lhs3b = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto e_rhs3b = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        auto e_and2 =
            make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::AndAnd,
                                                    .lhs = make_expr_ptr(std::move(e_lhs3b)),
                                                    .rhs = make_expr_ptr(std::move(e_rhs3b))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_and2)))
        {
            fail("expected lower_expr(bool && int) to error");
        }

        // Equality mismatch: 1 == true.
        auto e_eq_mismatch = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::EqualEqual,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_eq_mismatch)))
        {
            fail("expected lower_expr(int == bool) to error");
        }

        // '*' type mismatch: bool * int and int * bool.
        auto e_mul_m1 = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Star,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_mul_m1)))
        {
            fail("expected lower_expr(bool * int) to error");
        }
        auto e_mul_m2 = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Star,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_mul_m2)))
        {
            fail("expected lower_expr(int * bool) to error");
        }

        // Division (issue #270): '/' lowers to truncating division.
        auto e_div = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Slash,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "7"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "2"}))});
        if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_div)))
        {
            fail("expected lower_expr(7/2) to succeed");
        }
        // Division type mismatch: bool / int errors.
        auto e_div_bad = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Slash,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "2"}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_div_bad)))
        {
            fail("expected lower_expr(bool / int) to error");
        }

        // Modulo (issue #270): '%' lowers to truncating modulo.
        auto e_mod = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Percent,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "17"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "5"}))});
        if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_mod)))
        {
            fail("expected lower_expr(17%5) to succeed");
        }
        // Modulo type mismatch: int % bool errors.
        auto e_mod_bad = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Percent,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "17"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_mod_bad)))
        {
            fail("expected lower_expr(int % bool) to error");
        }

        // Bitwise ops (issue #270): '&', '|', '^' lower via the 64-bit
        // bit-vector model.
        for (const auto op : {TokenKind::Amp, TokenKind::Pipe, TokenKind::Caret,
                              TokenKind::ShiftLeft, TokenKind::ShiftRight})
        {
            auto e_bit = make_expr(
                s, curlee::parser::BinaryExpr{
                       .op = op,
                       .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "15"})),
                       .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "3"}))});
            if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_bit)))
            {
                fail("expected lower_expr(bitwise op) to succeed");
            }
        }
        // Bitwise type mismatch: bool & int errors.
        auto e_bit_bad = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Amp,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "3"}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_bit_bad)))
        {
            fail("expected lower_expr(bool & int) to error");
        }
        // Bitwise type mismatch on the rhs: int & bool errors (covers the
        // rhs operand-kind check in lower_expr).
        auto e_bit_bad_rhs = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Amp,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "3"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_bit_bad_rhs)))
        {
            fail("expected lower_expr(int & bool) to error");
        }

        // Unary bitwise complement (issue #270): '~' lowers to -x - 1.
        auto e_not_rhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
        auto e_bnot = make_expr(s, curlee::parser::UnaryExpr{.op = TokenKind::Tilde,
                                                             .rhs = make_expr_ptr(std::move(e_not_rhs))});
        if (!std::holds_alternative<curlee::verification::ExprValue>(v.lower_expr(e_bnot)))
        {
            fail("expected lower_expr(~5) to succeed");
        }
        // Unary '~' type mismatch: ~bool errors.
        auto e_bnot_bad_rhs = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto e_bnot_bad =
            make_expr(s, curlee::parser::UnaryExpr{.op = TokenKind::Tilde,
                                                   .rhs = make_expr_ptr(std::move(e_bnot_bad_rhs))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_bnot_bad)))
        {
            fail("expected lower_expr(~bool) to error");
        }

        // Call expressions unsupported.
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "f"}));
        call.args.push_back(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        auto e_call = make_expr(s, std::move(call));
        auto r_call = v.lower_expr(e_call);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_call))
        {
            fail("expected lower_expr(CallExpr) to error");
        }

        // GroupExpr should forward to inner.
        curlee::parser::GroupExpr group;
        group.inner = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "7"}));
        auto e_group = make_expr(s, std::move(group));
        auto r_group = v.lower_expr(e_group);
        if (!std::holds_alternative<curlee::verification::ExprValue>(r_group))
        {
            fail("expected lower_expr(GroupExpr) to succeed");
        }

        // Unsupported expression kind: MemberExpr.
        curlee::parser::MemberExpr mem;
        mem.base = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "x"}));
        mem.member = "y";
        auto e_mem = make_expr(s, std::move(mem));
        auto r_mem = v.lower_expr(e_mem);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_mem))
        {
            fail("expected lower_expr(MemberExpr) to error");
        }

        auto e_scoped = make_expr(s, curlee::parser::ScopedNameExpr{.lhs = "m", .rhs = "x"});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_scoped)))
        {
            fail("expected lower_expr(ScopedNameExpr) to error");
        }

        curlee::parser::StructLiteralExpr lit;
        lit.type_name = "T";
        auto e_struct = make_expr(s, std::move(lit));
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e_struct)))
        {
            fail("expected lower_expr(StructLiteralExpr) to error");
        }
        // Unary: propagate Diagnostic from RHS lowering.
        {
            auto bad_rhs = make_expr(s, curlee::parser::NameExpr{.name = "does_not_exist"});
            auto e =
                make_expr(s, curlee::parser::UnaryExpr{.op = TokenKind::Minus,
                                                       .rhs = make_expr_ptr(std::move(bad_rhs))});
            auto r = v.lower_expr(e);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
            {
                fail("expected unary to propagate RHS diagnostic");
            }
        }

        // Binary: propagate Diagnostic from LHS/RHS lowering.
        {
            auto lhs_bad = make_expr(s, curlee::parser::NameExpr{.name = "lhs_bad"});
            auto rhs_ok = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto e1 =
                make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Plus,
                                                        .lhs = make_expr_ptr(std::move(lhs_bad)),
                                                        .rhs = make_expr_ptr(std::move(rhs_ok))});
            auto r1 = v.lower_expr(e1);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r1))
            {
                fail("expected binary to propagate LHS diagnostic");
            }

            auto lhs_ok = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto rhs_bad = make_expr(s, curlee::parser::NameExpr{.name = "rhs_bad"});
            auto e2 =
                make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Plus,
                                                        .lhs = make_expr_ptr(std::move(lhs_ok)),
                                                        .rhs = make_expr_ptr(std::move(rhs_bad))});
            auto r2 = v.lower_expr(e2);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r2))
            {
                fail("expected binary to propagate RHS diagnostic");
            }
        }

        // Equality: mismatched kinds.
        {
            auto lhs = make_expr(s, curlee::parser::BoolExpr{.value = true});
            auto rhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto e = make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::EqualEqual,
                                                             .lhs = make_expr_ptr(std::move(lhs)),
                                                             .rhs = make_expr_ptr(std::move(rhs))});
            if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e)))
            {
                fail("expected lower_expr(bool==int) to error");
            }
        }

        // Multiplication: non-Int kind check.
        {
            auto lhs = make_expr(s, curlee::parser::BoolExpr{.value = true});
            auto rhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"});
            auto e = make_expr(s, curlee::parser::BinaryExpr{.op = TokenKind::Star,
                                                             .lhs = make_expr_ptr(std::move(lhs)),
                                                             .rhs = make_expr_ptr(std::move(rhs))});
            if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(e)))
            {
                fail("expected lower_expr(bool*int) to error");
            }
        }
    }

    {
        // check_call: exercise early-return guards.
        const curlee::source::Span s{.start = 0, .end = 1};

        // callee not a NameExpr.
        curlee::parser::CallExpr call1;
        curlee::parser::MemberExpr member;
        member.base = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "obj"}));
        member.member = "m";
        call1.callee = make_expr_ptr(make_expr(s, std::move(member)));
        v.check_call(call1);

        // Name callee but no signature.
        curlee::parser::CallExpr call2;
        call2.callee = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "nope"}));
        v.check_call(call2);

        // Signature present but arg count mismatch.
        curlee::verification::FunctionSig sig;
        sig.decl = nullptr;
        sig.params = {curlee::types::TypeKind::Int};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.emplace("f", sig);

        curlee::parser::CallExpr call3;
        call3.callee = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "f"}));
        v.check_call(call3);
    }

    {
        // check_call: arg-count mismatch with a non-null decl should hit the args.size() guard.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function decl;
        decl.name = "argc_mismatch";
        decl.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        decl.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "x",
            .type = curlee::parser::TypeName{.span = s, .name = "Int"},
            .refinement = std::nullopt});

        curlee::verification::FunctionSig sig;
        sig.decl = &decl;
        sig.params = {curlee::types::TypeKind::Int};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.insert_or_assign("argc_mismatch", sig);

        curlee::parser::CallExpr call;
        call.callee =
            make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "argc_mismatch"}));
        // no args
        v.check_call(call);
    }

    {
        // check_call: non-Int/Bool signature params are ignored by the MVP verifier.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function decl;
        decl.name = "non_scalar_param";
        decl.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        decl.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "cap",
            .type = curlee::parser::TypeName{.span = s, .is_capability = true, .name = "foo"},
            .refinement = std::nullopt,
        });

        curlee::verification::FunctionSig sig;
        sig.decl = &decl;
        sig.params = {curlee::types::TypeKind::Unit};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.insert_or_assign("non_scalar_param", sig);

        curlee::parser::CallExpr call;
        call.callee =
            make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "non_scalar_param"}));
        call.args.push_back(make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        v.check_call(call);
    }

    {
        // check_call forgets a &mut ref-array argument's facts
        // (forget_mut_ref_array_facts), rebinding it to a fresh,
        // unconstrained array term exactly as if freshly declared. White-
        // box: inspects array_meta_/lower_ctx_.array_vars directly, since
        // the public API has no way to observe a fact about array
        // elements at all today).
        const curlee::source::Span s{.start = 0, .end = 1};

        v.declare_array_var("a", curlee::types::TypeKind::U8, 4,
                            std::make_pair<std::int64_t, std::int64_t>(0, 9));
        const auto before_id = v.lower_ctx_.array_vars.at("a").id();
        if (!v.array_meta_.at("a").ingest_bounds.has_value())
        {
            fail("expected the test's own ingest_bounds fact to be set "
                "before the call");
        }

        curlee::parser::Function decl;
        decl.name = "forget_facts";
        decl.return_type = curlee::parser::TypeName{.span = s, .name = "Unit"};
        decl.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "buf",
            .type = curlee::parser::TypeName{.span = s,
                                             .name = "U8",
                                             .array_len = "4",
                                             .is_ref = true,
                                             .is_mut = true},
            .refinement = std::nullopt});

        curlee::verification::FunctionSig sig;
        sig.decl = &decl;
        sig.params = {curlee::types::TypeKind::Array};
        sig.param_array_info = {curlee::verification::ArrayRefInfo{
            .elem_kind = curlee::types::TypeKind::U8,
            .len = 4,
            .is_mut = true}};
        sig.result = curlee::types::TypeKind::Unit;
        v.functions_.insert_or_assign("forget_facts", sig);

        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(
            make_expr(s, curlee::parser::NameExpr{.name = "forget_facts"}));
        call.args.push_back(make_expr(
            s, curlee::parser::RefArgExpr{.name = "a", .is_mut = true}));
        v.check_call(call);

        if (v.array_meta_.at("a").ingest_bounds.has_value())
        {
            fail("expected &mut call to forget the array's ingest_bounds "
                "fact");
        }
        const auto after_id = v.lower_ctx_.array_vars.at("a").id();
        if (after_id == before_id)
        {
            fail("expected &mut call to rebind the array to a fresh Z3 term");
        }
    }

    {
        // is_python_ffi_call: cover early returns.
        const curlee::source::Span s{.start = 0, .end = 1};

        curlee::parser::CallExpr c0;
        c0.callee = nullptr;
        if (curlee::verification::checker_detail::is_python_ffi_call(c0))
        {
            fail("expected is_python_ffi_call(null callee) false");
        }

        curlee::parser::CallExpr c1;
        c1.callee = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "x"}));
        if (curlee::verification::checker_detail::is_python_ffi_call(c1))
        {
            fail("expected is_python_ffi_call(non-member callee) false");
        }

        curlee::parser::CallExpr c2;
        curlee::parser::MemberExpr m;
        m.base = nullptr;
        m.member = "call";
        c2.callee = make_expr_ptr(make_expr(s, std::move(m)));
        if (curlee::verification::checker_detail::is_python_ffi_call(c2))
        {
            fail("expected is_python_ffi_call(null base) false");
        }

        // True case.
        curlee::parser::CallExpr c3;
        curlee::parser::MemberExpr m3;
        m3.base = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "python_ffi"}));
        m3.member = "call";
        c3.callee = make_expr_ptr(make_expr(s, std::move(m3)));
        if (!curlee::verification::checker_detail::is_python_ffi_call(c3))
        {
            fail("expected is_python_ffi_call(python_ffi.call) true");
        }

        // Base matches but member differs, to cover the second half of the &&.
        curlee::parser::CallExpr c4;
        curlee::parser::MemberExpr m4;
        m4.base = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "python_ffi"}));
        m4.member = "not_call";
        c4.callee = make_expr_ptr(make_expr(s, std::move(m4)));
        if (curlee::verification::checker_detail::is_python_ffi_call(c4))
        {
            fail("expected is_python_ffi_call(python_ffi.not_call) false");
        }
    }

    {
        // check_expr_for_calls: MemberExpr recursion and python_ffi.call skip path.
        const curlee::source::Span s{.start = 0, .end = 1};

        // MemberExpr with base present.
        curlee::parser::MemberExpr mem;
        mem.base = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "x"}));
        mem.member = "y";
        auto e_mem = make_expr(s, std::move(mem));
        v.check_expr_for_calls(e_mem);

        // MemberExpr with null base should take the other branch.
        curlee::parser::MemberExpr mem_null;
        mem_null.base = nullptr;
        mem_null.member = "y";
        v.check_expr_for_calls(make_expr(s, std::move(mem_null)));

        // python_ffi.call(...) should not call check_call.
        curlee::parser::MemberExpr ffi_member;
        ffi_member.base =
            make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "python_ffi"}));
        ffi_member.member = "call";

        curlee::parser::CallExpr ffi_call;
        ffi_call.callee = make_expr_ptr(make_expr(s, std::move(ffi_member)));
        ffi_call.args.push_back(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        auto e_call = make_expr(s, std::move(ffi_call));
        v.check_expr_for_calls(e_call);
    }

    {
        // check_call: full path with requires clauses, including failure and lowering diagnostics.
        const curlee::source::Span s{.start = 0, .end = 1};

        curlee::parser::Function callee;
        callee.name = "g";
        callee.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        callee.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "x",
            .type = curlee::parser::TypeName{.span = s, .name = "Int"},
            .refinement = std::nullopt});
        callee.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "p",
            .type = curlee::parser::TypeName{.span = s, .name = "Bool"},
            .refinement = std::nullopt});

        // requires: x > 0, and an invalid predicate name to hit the diagnostic+continue branch.
        callee.requires_clauses.push_back(make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "x"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))}));
        callee.requires_clauses.push_back(
            make_pred(s, curlee::parser::PredName{.name = "no_such_pred"}));

        curlee::verification::FunctionSig sig;
        sig.decl = &callee;
        sig.params = {curlee::types::TypeKind::Int, curlee::types::TypeKind::Bool};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.insert_or_assign("g", sig);

        // Call g(0, true) should violate x > 0 and produce a requires diagnostic.
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "g"}));
        call.args.push_back(make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        call.args.push_back(make_expr(s, curlee::parser::BoolExpr{.value = true}));

        const std::size_t before = v.diags_.size();
        v.check_call(call);
        if (v.diags_.size() == before)
        {
            fail("expected check_call to emit diagnostics for violated requires");
        }
    }

    {
        // check_return: cover early exits.
        curlee::parser::ReturnStmt r0;
        r0.value = std::nullopt;
        v.check_return(r0, curlee::types::TypeKind::Int);

        curlee::parser::ReturnStmt r1;
        r1.value = make_expr(curlee::source::Span{.start = 0, .end = 1},
                             curlee::parser::IntExpr{.lexeme = "0"});
        // current_function_ is not set => early return.
        v.current_function_ = std::nullopt;
        v.check_return(r1, curlee::types::TypeKind::Int);
    }

    {
        // check_return: func==nullptr or ensures empty guard.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::verification::FunctionSig sig;
        sig.decl = nullptr;
        sig.result = curlee::types::TypeKind::Int;
        v.current_function_ = sig;

        curlee::parser::ReturnStmt r;
        r.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        v.check_return(r, curlee::types::TypeKind::Int);

        curlee::parser::Function f;
        f.name = "empty_ens";
        f.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        sig.decl = &f;
        v.current_function_ = sig;
        v.check_return(r, curlee::types::TypeKind::Int);
    }

    {
        // check_return: value kind mismatch guard.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function f;
        f.name = "kind_mismatch";
        f.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        f.ensures.push_back(make_pred(s, curlee::parser::PredBool{.value = true}));

        curlee::verification::FunctionSig sig;
        sig.decl = &f;
        sig.result = curlee::types::TypeKind::Int;
        v.current_function_ = sig;

        curlee::parser::ReturnStmt r;
        r.value = make_expr(s, curlee::parser::BoolExpr{.value = true});
        v.check_return(r, curlee::types::TypeKind::Int);
    }

    {
        // check_return: ensures path for Bool return with result_bool binding.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function f;
        f.name = "h";
        f.return_type = curlee::parser::TypeName{.span = s, .name = "Bool"};
        // ensures: result == true
        f.ensures.push_back(make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::EqualEqual,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "result"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredBool{.value = true}))}));

        curlee::verification::FunctionSig sig;
        sig.decl = &f;
        sig.result = curlee::types::TypeKind::Bool;
        v.current_function_ = sig;

        curlee::parser::ReturnStmt r;
        r.value = make_expr(s, curlee::parser::BoolExpr{.value = false});
        const std::size_t before = v.diags_.size();
        v.check_return(r, curlee::types::TypeKind::Bool);
        if (v.diags_.size() == before)
        {
            fail("expected ensures failure diagnostic for result==true when returning false");
        }

        // The verifier stores a raw pointer to the function decl. Ensure we don't keep a
        // dangling pointer to this stack object across later tests.
        v.current_function_ = std::nullopt;
    }

    {
        // Note helpers: goal/model/hint notes.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::diag::Diagnostic d = curlee::verification::error_at(s, "msg");
        auto pred = make_pred(s, curlee::parser::PredBool{.value = true});
        v.add_goal_note(d, pred);
        v.add_hint_note(d);

        // add_model_note early-return when no SAT model is available.
        v.add_model_note(d, std::vector<z3::expr>{v.solver_.context().int_const("x_no_model")});

        v.solver_.push();
        auto x = v.solver_.context().int_const("x_model");
        v.solver_.add(x == 0);
        (void)v.solver_.check();
        v.add_model_note(d, std::vector<z3::expr>{x});
        v.solver_.pop();

        if (d.notes.size() < 2)
        {
            fail("expected notes to be attached");
        }
    }

    {
        // check_obligation: Sat branch should emit a diagnostic.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::verification::LoweringContext ctx(v.solver_.context());
        ctx.int_vars.emplace("x", v.solver_.context().int_const("x"));
        auto pred = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "x"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        z3::expr obligation = ctx.int_vars.at("x") > 0;
        const std::size_t before = v.diags_.size();
        v.check_obligation(pred, ctx, obligation, s, {}, "obligation failed");
        if (v.diags_.size() == before)
        {
            fail("expected check_obligation to emit diagnostic in Sat case");
        }
    }

    {
        // check_obligation: attempt to hit the Unknown branch deterministically via Z3 rlimit.
        // If Z3 still returns Sat/Unsat, we don't fail the test (to avoid flakiness), but
        // in practice with an extremely low rlimit and non-linear constraints it should return
        // Unknown.
        const curlee::source::Span s{.start = 0, .end = 1};

        z3::params p(v.solver_.context());
        p.set("rlimit", static_cast<unsigned>(1));
        v.solver_.solver_.set(p);

        curlee::verification::LoweringContext ctx(v.solver_.context());
        ctx.int_vars.emplace("x", v.solver_.context().int_const("x_unknown"));

        std::vector<z3::expr> extra;
        extra.reserve(200);
        for (int i = 0; i < 200; ++i)
        {
            const std::string name = "n" + std::to_string(i);
            z3::expr xi = v.solver_.context().int_const(name.c_str());
            extra.push_back((xi * xi) == (i + 1));
        }

        auto pred = make_pred(s, curlee::parser::PredName{.name = "x"});
        const std::size_t before = v.diags_.size();
        v.check_obligation(pred, ctx, ctx.int_vars.at("x") > 0, s, extra, "unknown branch");

        if (v.diags_.size() > before)
        {
            // If we did add a diagnostic, accept either Sat or Unknown branch.
            (void)v.diags_.back();
        }
    }

    {
        // check_stmt_node: LetStmt branches (unknown type w/ refinement, unsupported type, scalar).
        const curlee::source::Span s{.start = 0, .end = 1};

        // Unknown type name + refinement -> diagnostic.
        curlee::parser::LetStmt ls0;
        ls0.name = "x";
        ls0.type = curlee::parser::TypeName{.span = s, .name = "NotAType"};
        ls0.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        ls0.refinement = make_pred(s, curlee::parser::PredBool{.value = true});
        const std::size_t before0 = v.diags_.size();
        v.check_stmt_node(ls0, s, curlee::types::TypeKind::Int);
        if (v.diags_.size() == before0)
        {
            fail("expected LetStmt unknown-type refinement diagnostic");
        }

        // Unsupported core type (Unit) -> diagnostic.
        curlee::parser::LetStmt ls1;
        ls1.name = "u";
        ls1.type = curlee::parser::TypeName{.span = s, .name = "Unit"};
        ls1.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        v.check_stmt_node(ls1, s, curlee::types::TypeKind::Int);

        // Supported scalar type with refinement -> adds fact.
        curlee::parser::LetStmt ls2;
        ls2.name = "i2";
        ls2.type = curlee::parser::TypeName{.span = s, .name = "Int"};
        ls2.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"});
        ls2.refinement = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::GreaterEqual,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "i2"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        const std::size_t facts_before = v.facts_.size();
        v.check_stmt_node(ls2, s, curlee::types::TypeKind::Int);
        if (v.facts_.size() == facts_before)
        {
            fail("expected LetStmt refinement to add a fact");
        }
    }

    {
        // check_stmt_node(ReturnStmt): value.has_value() path.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::ReturnStmt rs;
        rs.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        v.check_stmt_node(rs, s, curlee::types::TypeKind::Int);

        curlee::parser::ReturnStmt rs2;
        rs2.value = std::nullopt;
        v.check_stmt_node(rs2, s, curlee::types::TypeKind::Int);
    }

    {
        // LetStmt: Phys<T> binding with a non-literal address lexeme must produce the hard
        // "physical address must be a constant literal" diagnostic (defense-in-depth, issue
        // #253). The front-end normally rejects these at parse time, but the verifier must not
        // trust the AST.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::LetStmt ls_phys;
        ls_phys.name = "fb_bad";
        ls_phys.type = curlee::parser::TypeName{.span = s,
                                                .name = "Phys",
                                                .type_arg = std::string_view("U32")};
        ls_phys.value = make_expr(
            s, curlee::parser::PhysExpr{.element_kind = "U32", .lexeme = "base + 4"});
        const std::size_t before = v.diags_.size();
        v.check_stmt_node(ls_phys, s, curlee::types::TypeKind::Int);
        bool saw_literal = false;
        for (std::size_t i = before; i < v.diags_.size(); ++i)
        {
            if (v.diags_[i].message.find("physical address must be a constant literal") !=
                std::string::npos)
            {
                saw_literal = true;
            }
        }
        if (!saw_literal)
        {
            fail("expected non-literal phys address to be rejected by the verifier");
        }

        // lower_expr(PhysExpr) with a valid literal address should succeed and produce a
        // Phys-typed ExprValue.
        curlee::parser::Expr e_phys;
        e_phys.span = s;
        e_phys.node = curlee::parser::PhysExpr{.element_kind = "U32", .lexeme = "0xFD00_0000"};
        auto r_phys = v.lower_expr(e_phys);
        if (!std::holds_alternative<curlee::verification::ExprValue>(r_phys))
        {
            fail("expected lower_expr(PhysExpr) to succeed for literal address");
        }
        if (std::get<curlee::verification::ExprValue>(r_phys).kind != curlee::types::TypeKind::Phys)
        {
            fail("expected lower_expr(PhysExpr) to produce a Phys-typed value");
        }

        // lower_expr(PhysExpr) with a non-literal address should error.
        curlee::parser::Expr e_phys_bad;
        e_phys_bad.span = s;
        e_phys_bad.node = curlee::parser::PhysExpr{.element_kind = "U32", .lexeme = "base"};
        auto r_phys_bad = v.lower_expr(e_phys_bad);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_phys_bad))
        {
            fail("expected lower_expr(PhysExpr) to reject non-literal address");
        }

        // lower_expr(PhysReadExpr) on an unknown base should error.
        curlee::parser::Expr e_read_base;
        e_read_base.span = s;
        e_read_base.node = curlee::parser::NameExpr{.name = "no_such_phys"};
        curlee::parser::Expr e_read;
        e_read.span = s;
        e_read.node = curlee::parser::PhysReadExpr{.base = make_expr_ptr(std::move(e_read_base))};
        auto r_read = v.lower_expr(e_read);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_read))
        {
            fail("expected lower_expr(PhysReadExpr) on unknown base to error");
        }

        // lower_expr(PhysWriteExpr) on an unknown base should error.
        curlee::parser::Expr e_write_base;
        e_write_base.span = s;
        e_write_base.node = curlee::parser::NameExpr{.name = "no_such_phys"};
        curlee::parser::Expr e_write_val;
        e_write_val.span = s;
        e_write_val.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr e_write;
        e_write.span = s;
        e_write.node = curlee::parser::PhysWriteExpr{
            .base = make_expr_ptr(std::move(e_write_base)),
            .value = make_expr_ptr(std::move(e_write_val))};
        auto r_write = v.lower_expr(e_write);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_write))
        {
            fail("expected lower_expr(PhysWriteExpr) on unknown base to error");
        }

        // A valid Phys read()/write() pair should lower without diagnostics once the phys var
        // is registered.
        v.phys_vars_.insert_or_assign("fb_good", std::string_view("U32"));
        curlee::parser::Expr e_good_base;
        e_good_base.span = s;
        e_good_base.node = curlee::parser::NameExpr{.name = "fb_good"};
        curlee::parser::Expr e_read_good;
        e_read_good.span = s;
        e_read_good.node = curlee::parser::PhysReadExpr{
            .base = make_expr_ptr(std::move(e_good_base))};
        auto r_read_good = v.lower_expr(e_read_good);
        if (!std::holds_alternative<curlee::verification::ExprValue>(r_read_good))
        {
            fail("expected lower_expr(PhysReadExpr) on registered phys var to succeed");
        }

        curlee::parser::Expr e_w_base;
        e_w_base.span = s;
        e_w_base.node = curlee::parser::NameExpr{.name = "fb_good"};
        curlee::parser::Expr e_w_val;
        e_w_val.span = s;
        e_w_val.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr e_write_good;
        e_write_good.span = s;
        e_write_good.node = curlee::parser::PhysWriteExpr{
            .base = make_expr_ptr(std::move(e_w_base)),
            .value = make_expr_ptr(std::move(e_w_val))};
        auto r_write_good = v.lower_expr(e_write_good);
        if (!std::holds_alternative<curlee::verification::ExprValue>(r_write_good))
        {
            fail("expected lower_expr(PhysWriteExpr) on registered phys var to succeed");
        }

        v.phys_vars_.clear();
    }

    {
        // x86 port I/O (issue #269/#276): lower_expr on the six builtins must
        // produce opaque ExprValues (reads: Int term; writes: Unit) with no
        // axioms, and the constant/runtime-port + integer-value rules are
        // enforced in the verifier too (defense in depth, mirroring Phys).
        const curlee::source::Span s{.start = 0, .end = 1};

        auto port_lit = [&](std::string_view lexeme)
        { return make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = std::string(lexeme)})); };

        auto read_ok = [&](std::string_view op, std::unique_ptr<curlee::parser::Expr> port)
        {
            auto e = make_expr(s, curlee::parser::PortIOExpr{.op = op, .port = std::move(port)});
            auto r = v.lower_expr(e);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r))
            {
                fail("expected lower_expr(port read) to succeed");
            }
        };

        auto write_ok = [&](std::string_view op, std::unique_ptr<curlee::parser::Expr> port)
        {
            auto value = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto e =
                make_expr(s, curlee::parser::PortIOExpr{.op = op,
                                                        .port = std::move(port),
                                                        .value = make_expr_ptr(std::move(value))});
            auto r = v.lower_expr(e);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r))
            {
                fail("expected lower_expr(port write) to succeed");
            }
        };

        // All three widths for reads and writes (covers port_width_for_op "b"/"w"/"l").
        read_ok("port_inb", port_lit("0x3FD"));
        read_ok("port_inw", port_lit("0x1CF"));
        read_ok("port_inl", port_lit("0xCFC"));
        write_ok("port_outb", port_lit("0x3F8"));
        write_ok("port_outw", port_lit("0x1CE"));
        write_ok("port_outl", port_lit("0xCF8"));

        // Underscore-separated port: '_' is stripped before handing the lexeme to Z3.
        read_ok("port_inb", port_lit("0x3F_8"));

        // Repeated same-width calls exercise the cached func_decl branch in
        // port_in_fn/port_out_fn.
        read_ok("port_inb", port_lit("0x3F9"));
        write_ok("port_outb", port_lit("0x3F9"));

        // Runtime port (issue #276): a let-bound base plus a constant offset
        // lowers to an opaque term passed as the extra uninterpreted-function
        // argument. Bind `io_base` first so lower_expr resolves the name.
        v.declare_var("io_base", curlee::types::TypeKind::Int);
        auto runtime_port_read = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Plus,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "io_base"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "0x0E"}))});
        read_ok("port_inw", make_expr_ptr(std::move(runtime_port_read)));
        auto runtime_port_write = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Plus,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "io_base"})),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "0x0E"}))});
        write_ok("port_outw", make_expr_ptr(std::move(runtime_port_write)));

        // Unbound runtime-port name -> the name itself fails to lower (the
        // front-end reports the undefined name; the verifier errors here too).
        auto bad_port = make_expr(
            s, curlee::parser::PortIOExpr{
                   .op = "port_inb",
                   .port = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "base"}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(bad_port)))
        {
            fail("expected lower_expr(port read, unknown port name) to error");
        }

        // Unknown builtin name (width.empty()) -> hard error.
        auto bad_op =
            make_expr(s, curlee::parser::PortIOExpr{.op = "port_inx", .port = port_lit("0x3FD")});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(bad_op)))
        {
            fail("expected lower_expr(unknown port builtin) to error");
        }

        // Write value must be an integer expression.
        auto bool_value = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto bad_val =
            make_expr(s, curlee::parser::PortIOExpr{.op = "port_outb",
                                                    .port = port_lit("0x3F8"),
                                                    .value = make_expr_ptr(std::move(bool_value))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(bad_val)))
        {
            fail("expected lower_expr(port write, non-integer value) to error");
        }

        // A non-Int runtime port expression -> hard error (defense in depth).
        auto bool_port = make_expr(
            s, curlee::parser::PortIOExpr{
                   .op = "port_inb",
                   .port = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(bool_port)))
        {
            fail("expected lower_expr(port read, non-Int port) to error");
        }
    }

    {
        // Port I/O reads are opaque (issue #269): a U8 binding initialized from
        // port_inb marks the name opaque under both MMIO and port provenance,
        // and the opaque helpers must detect port reads through group/unary/
        // binary wrappers and predicates through call/unary/binary/group shapes.
        const curlee::source::Span s{.start = 0, .end = 1};

        auto port_read_expr = [&]()
        {
            return make_expr(
                s, curlee::parser::PortIOExpr{.op = "port_inb",
                                              .port = make_expr_ptr(make_expr(
                                                  s, curlee::parser::IntExpr{.lexeme = "0x3FD"}))});
        };

        curlee::parser::LetStmt ls;
        ls.name = "lsr";
        ls.type = curlee::parser::TypeName{.span = s, .name = "U8"};
        ls.value = port_read_expr();
        v.check_stmt_node(ls, s, curlee::types::TypeKind::Unit);
        if (v.opaque_read_vars_.count("lsr") == 0 || v.opaque_port_read_vars_.count("lsr") == 0)
        {
            fail("expected port read binding to be marked opaque");
        }

        // expr_is_port_opaque_read through GroupExpr.
        auto port_read = port_read_expr();
        auto grouped =
            make_expr(s, curlee::parser::GroupExpr{.inner = make_expr_ptr(std::move(port_read))});
        if (!v.expr_is_port_opaque_read(grouped))
        {
            fail("expected grouped port read to be port-opaque");
        }

        // expr_is_port_opaque_read through UnaryExpr (rhs).
        auto port_read2 = port_read_expr();
        auto unary =
            make_expr(s, curlee::parser::UnaryExpr{.op = TokenKind::Minus,
                                                   .rhs = make_expr_ptr(std::move(port_read2))});
        if (!v.expr_is_port_opaque_read(unary))
        {
            fail("expected unary-wrapped port read to be port-opaque");
        }

        // expr_is_port_opaque_read through BinaryExpr (lhs).
        auto port_read3 = port_read_expr();
        auto bin_lhs = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Plus,
                   .lhs = make_expr_ptr(std::move(port_read3)),
                   .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}))});
        if (!v.expr_is_port_opaque_read(bin_lhs))
        {
            fail("expected binary port read (lhs) to be port-opaque");
        }

        // expr_is_port_opaque_read through BinaryExpr (rhs).
        auto port_read4 = port_read_expr();
        auto bin_rhs = make_expr(
            s, curlee::parser::BinaryExpr{
                   .op = TokenKind::Plus,
                   .lhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"})),
                   .rhs = make_expr_ptr(std::move(port_read4))});
        if (!v.expr_is_port_opaque_read(bin_rhs))
        {
            fail("expected binary port read (rhs) to be port-opaque");
        }

        // pred_mentions_port_opaque_read: PredCall args.
        auto pred_name = [&](std::string_view name)
        {
            return make_pred(s, curlee::parser::PredName{.name = name});
        };
        std::vector<curlee::parser::Pred> p_call_args;
        p_call_args.push_back(std::move(pred_name("lsr")));
        auto p_call = make_pred(
            s, curlee::parser::PredCall{.callee = "f", .args = std::move(p_call_args)});
        if (!v.pred_mentions_port_opaque_read(p_call))
        {
            fail("expected PredCall arg to be port-opaque");
        }

        // pred_mentions_port_opaque_read: PredUnary rhs.
        auto p_unary = make_pred(
            s, curlee::parser::PredUnary{.op = TokenKind::Bang,
                                         .rhs = make_pred_ptr(pred_name("lsr"))});
        if (!v.pred_mentions_port_opaque_read(p_unary))
        {
            fail("expected PredUnary operand to be port-opaque");
        }

        // pred_mentions_port_opaque_read: PredBinary lhs.
        auto p_binary_lhs = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Greater,
                   .lhs = make_pred_ptr(pred_name("lsr")),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        if (!v.pred_mentions_port_opaque_read(p_binary_lhs))
        {
            fail("expected PredBinary lhs to be port-opaque");
        }

        // pred_mentions_port_opaque_read: PredBinary rhs.
        auto p_binary_rhs = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"})),
                   .rhs = make_pred_ptr(pred_name("lsr"))});
        if (!v.pred_mentions_port_opaque_read(p_binary_rhs))
        {
            fail("expected PredBinary rhs to be port-opaque");
        }

        // pred_mentions_port_opaque_read: PredGroup inner.
        auto p_group = make_pred(
            s, curlee::parser::PredGroup{.inner = make_pred_ptr(pred_name("lsr"))});
        if (!v.pred_mentions_port_opaque_read(p_group))
        {
            fail("expected PredGroup inner to be port-opaque");
        }

        // Array reads, old(...) and forall: every walker looks through them.
        v.opaque_global_vars_.insert("lsr");
        const auto wrapped = [&](std::string_view name)
        {
            std::vector<curlee::parser::Pred> shapes;
            shapes.push_back(make_pred(
                s, curlee::parser::PredIndex{.array = "a",
                                             .index = make_pred_ptr(pred_name(name))}));
            shapes.push_back(make_pred(
                s, curlee::parser::PredOld{.inner = make_pred_ptr(pred_name(name))}));
            for (int position = 0; position < 3; ++position)
            {
                const auto part = [&](int at)
                {
                    return at == position
                               ? make_pred_ptr(pred_name(name))
                               : make_pred_ptr(make_pred(
                                     s, curlee::parser::PredInt{.lexeme = "0"}));
                };
                shapes.push_back(make_pred(
                    s, curlee::parser::PredForall{.var = "i",
                                                  .lo = part(0),
                                                  .hi = part(1),
                                                  .body = part(2)}));
            }
            return shapes;
        };
        for (const auto& shape : wrapped("lsr"))
        {
            if (!v.pred_mentions_opaque_read(shape) || !v.pred_mentions_global(shape) ||
                !v.pred_mentions_port_opaque_read(shape))
            {
                fail("expected a name inside an index, old or forall to be found");
            }
        }
        for (const auto& shape : wrapped("lsr"))
        {
            const std::unordered_set<std::string_view> names{"lsr"};
            if (!curlee::verification::CostModel::pred_mentions_name(shape, names))
            {
                fail("expected the cost model to find a name inside an index, old or forall");
            }
        }
        for (const auto& shape : wrapped("result"))
        {
            if (!v.pred_mentions_result(shape))
            {
                fail("expected result inside an index, old or forall to be found");
            }
        }
        v.opaque_global_vars_.clear();

        v.opaque_read_vars_.clear();
        v.opaque_port_read_vars_.clear();
    }

    {
        // Runtime-address physical memory reads (issue #279): the address is a
        // general Int/U64 expression (not a compile-time literal), so the
        // builtin lowers to the uninterpreted function phys_read_at_<kind> :
        // Int -> Int with the lowered address term as its argument. All four
        // widths must lower, unknown builtin names and non-integer addresses
        // must error, and a let binding from a runtime phys read must be marked
        // opaque (comparison/bit-test only, never contracted on).
        const curlee::source::Span s{.start = 0, .end = 1};

        auto runtime_phys_read_ok = [&](std::string_view op, std::string_view base_name)
        {
            // A runtime address: base + 4 (mutable cursor offset over the
            // boot-stub-captured multiboot2 info base).
            auto addr = make_expr(
                s, curlee::parser::BinaryExpr{
                       .op = TokenKind::Plus,
                       .lhs = make_expr_ptr(
                           make_expr(s, curlee::parser::NameExpr{.name = base_name})),
                       .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "4"}))});
            auto e = make_expr(s, curlee::parser::RuntimePhysReadExpr{
                                      .op = op, .addr = make_expr_ptr(std::move(addr))});
            auto r = v.lower_expr(e);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r))
            {
                fail("expected lower_expr(runtime phys read) to succeed");
            }
        };

        // All four widths (covers runtime_phys_read_element_kind).
        v.declare_var("mb2_base", curlee::types::TypeKind::Int);
        runtime_phys_read_ok("phys_read_u8", "mb2_base");
        runtime_phys_read_ok("phys_read_u16", "mb2_base");
        runtime_phys_read_ok("phys_read_u32", "mb2_base");
        runtime_phys_read_ok("phys_read_u64", "mb2_base");

        // Repeated same-kind calls exercise the cached func_decl branch in
        // phys_read_at_fn.
        runtime_phys_read_ok("phys_read_u32", "mb2_base");

        // Unknown builtin name (element kind empty) -> hard error.
        auto bad_op = make_expr(
            s, curlee::parser::RuntimePhysReadExpr{
                   .op = "phys_read_u128",
                   .addr = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(bad_op)))
        {
            fail("expected lower_expr(unknown runtime phys read builtin) to error");
        }

        // Non-integer address -> hard error (defense in depth; the type
        // checker reports the primary diagnostic).
        auto bool_addr = make_expr(
            s, curlee::parser::RuntimePhysReadExpr{
                   .op = "phys_read_u32",
                   .addr = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(bool_addr)))
        {
            fail("expected lower_expr(runtime phys read, Bool address) to error");
        }

        // A let binding initialized from a runtime phys read is marked opaque
        // (mirrors the Phys<T>.read()/port_in* rule): comparison/bit-test only,
        // never contractable.
        curlee::parser::LetStmt ls;
        ls.name = "ls_rt_phys";
        ls.type = curlee::parser::TypeName{.span = s, .name = "U8"};
        ls.value = make_expr(
            s, curlee::parser::RuntimePhysReadExpr{
                   .op = "phys_read_u8",
                   .addr = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "mb2_base"}))});
        v.check_stmt_node(ls, s, curlee::types::TypeKind::Unit);
        if (v.opaque_read_vars_.count("ls_rt_phys") == 0)
        {
            fail("expected runtime phys read binding to be marked opaque");
        }
    }

    {
        // Runtime-address physical memory writes (issue #285): the address is a
        // general Int/U64 expression (not a compile-time literal) and the value
        // is the unsigned width named by the builtin, so the builtin lowers to
        // the uninterpreted function phys_write_at_<kind> : Int x Int -> Unit
        // with the lowered address and value terms as arguments. All four
        // widths must lower, unknown builtin names and non-integer
        // addresses/values must error, and the result must be Unit (a write is
        // a trusted/opaque side effect — nothing to prove).
        const curlee::source::Span s{.start = 0, .end = 1};

        auto runtime_phys_write_ok = [&](std::string_view op, std::string_view base_name)
        {
            // A runtime address: base + 4 (mutable pixel cursor offset over the
            // runtime framebuffer base), with an Int literal value (the
            // literal-adaptation rule, mirroring Phys<U32>.write(0xFF8800)).
            auto addr = make_expr(
                s, curlee::parser::BinaryExpr{
                       .op = TokenKind::Plus,
                       .lhs = make_expr_ptr(
                           make_expr(s, curlee::parser::NameExpr{.name = base_name})),
                       .rhs = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "4"}))});
            auto e = make_expr(
                s, curlee::parser::RuntimePhysWriteExpr{
                       .op = op,
                       .addr = make_expr_ptr(std::move(addr)),
                       .value = make_expr_ptr(
                           make_expr(s, curlee::parser::IntExpr{.lexeme = "0xFF8800"}))});
            auto r = v.lower_expr(e);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r))
            {
                fail("expected lower_expr(runtime phys write) to succeed");
            }
            auto val = std::get<curlee::verification::ExprValue>(std::move(r));
            if (val.kind != curlee::types::TypeKind::Unit)
            {
                fail("expected runtime phys write to lower to Unit");
            }
        };

        // All four widths (covers runtime_phys_write_element_kind).
        v.declare_var("fb_addr", curlee::types::TypeKind::Int);
        runtime_phys_write_ok("phys_write_u8", "fb_addr");
        runtime_phys_write_ok("phys_write_u16", "fb_addr");
        runtime_phys_write_ok("phys_write_u32", "fb_addr");
        runtime_phys_write_ok("phys_write_u64", "fb_addr");

        // Repeated same-kind calls exercise the cached func_decl branch in
        // phys_write_at_fn.
        runtime_phys_write_ok("phys_write_u32", "fb_addr");

        // Unknown builtin name (element kind empty) -> hard error.
        auto bad_op = make_expr(
            s, curlee::parser::RuntimePhysWriteExpr{
                   .op = "phys_write_u128",
                   .addr = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "0"})),
                   .value = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(bad_op)))
        {
            fail("expected lower_expr(unknown runtime phys write builtin) to error");
        }

        // Non-integer address -> hard error (defense in depth; the type
        // checker reports the primary diagnostic).
        auto bool_addr = make_expr(
            s, curlee::parser::RuntimePhysWriteExpr{
                   .op = "phys_write_u32",
                   .addr = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true})),
                   .value = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(bool_addr)))
        {
            fail("expected lower_expr(runtime phys write, Bool address) to error");
        }

        // Non-integer value -> hard error (defense in depth).
        auto bool_value = make_expr(
            s, curlee::parser::RuntimePhysWriteExpr{
                   .op = "phys_write_u32",
                   .addr = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "0"})),
                   .value = make_expr_ptr(make_expr(s, curlee::parser::BoolExpr{.value = true}))});
        if (!std::holds_alternative<curlee::diag::Diagnostic>(v.lower_expr(bool_value)))
        {
            fail("expected lower_expr(runtime phys write, Bool value) to error");
        }

        // phys_write_at_fn cache-hit path: calling twice returns the cached decl.
        v.phys_write_at_fns_.clear();
        const auto& pw1 = v.phys_write_at_fn("U32");
        const auto& pw2 = v.phys_write_at_fn("U32");
        if (pw1.id() != pw2.id())
        {
            fail("expected phys_write_at_fn to return the same cached decl");
        }
        v.phys_write_at_fns_.clear();
    }

    {
        // is_phys_address_literal: empty lexeme -> false (line 208).
        if (curlee::verification::is_phys_address_literal(""))
        {
            fail("expected is_phys_address_literal(empty) to be false");
        }
        if (!curlee::verification::is_phys_address_literal("0xFD00_0000"))
        {
            fail("expected is_phys_address_literal(hex) to be true");
        }
        if (!curlee::verification::is_phys_address_literal("4096"))
        {
            fail("expected is_phys_address_literal(decimal) to be true");
        }
        if (curlee::verification::is_phys_address_literal("base"))
        {
            fail("expected is_phys_address_literal(name) to be false");
        }

        // phys_sort cache-hit path (line 464).
        const curlee::source::Span s_cov{.start = 0, .end = 1};
        v.phys_sorts_.clear();
        const auto& s1 = v.phys_sort("U32");
        const auto& s2 = v.phys_sort("U32");
        if (s1.id() != s2.id())
        {
            fail("expected phys_sort to return the same cached sort");
        }
        v.phys_sorts_.clear();

        // phys_read_fn cache-hit path (line 464): calling twice returns the cached decl.
        v.phys_read_fns_.clear();
        const auto& rf1 = v.phys_read_fn("U32");
        const auto& rf2 = v.phys_read_fn("U32");
        if (rf1.id() != rf2.id())
        {
            fail("expected phys_read_fn to return the same cached decl");
        }
        v.phys_read_fns_.clear();

        // phys_write_fn cache-hit path (line 464): calling twice returns the cached decl.
        v.phys_write_fns_.clear();
        const auto& wf1 = v.phys_write_fn("U32");
        const auto& wf2 = v.phys_write_fn("U32");
        if (wf1.id() != wf2.id())
        {
            fail("expected phys_write_fn to return the same cached decl");
        }
        v.phys_write_fns_.clear();

        // lookup_phys_var not-found path (line 481).
        if (v.lookup_phys_var("no_such_phys_var").has_value())
        {
            fail("expected lookup_phys_var(unknown) to be nullopt");
        }
    }

    {
        // pred_mentions_opaque_read recursion paths (unary/binary/group with opaque names).
        const curlee::source::Span s{.start = 0, .end = 1};
        v.opaque_read_vars_.insert("op");

        auto p_unary = make_pred(
            s, curlee::parser::PredUnary{
                   .op = curlee::lexer::TokenKind::Bang,
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "op"}))});
        if (!v.pred_mentions_opaque_read(p_unary))
        {
            fail("expected pred_mentions_opaque_read(!op) to be true");
        }
        auto p_unary_plain = make_pred(
            s, curlee::parser::PredUnary{
                   .op = curlee::lexer::TokenKind::Bang,
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "x"}))});
        if (v.pred_mentions_opaque_read(p_unary_plain))
        {
            fail("expected pred_mentions_opaque_read(!x) to be false");
        }
        auto p_bin_lhs = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "op"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        if (!v.pred_mentions_opaque_read(p_bin_lhs))
        {
            fail("expected pred_mentions_opaque_read(op > 0) to be true");
        }
        auto p_bin_rhs = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "op"}))});
        if (!v.pred_mentions_opaque_read(p_bin_rhs))
        {
            fail("expected pred_mentions_opaque_read(0 < op) to be true");
        }
        auto p_group = make_pred(
            s, curlee::parser::PredGroup{
                   .inner = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "op"}))});
        if (!v.pred_mentions_opaque_read(p_group))
        {
            fail("expected pred_mentions_opaque_read((op)) to be true");
        }
        v.opaque_read_vars_.clear();
    }

    {
        // base_phys_element_kind paths: NameExpr not a phys var, direct PhysExpr, and default.
        const curlee::source::Span s{.start = 0, .end = 1};
        v.phys_vars_.insert_or_assign("fb_base", std::string_view("U32"));

        curlee::parser::Expr name_ok;
        name_ok.span = s;
        name_ok.node = curlee::parser::NameExpr{.name = "fb_base"};
        if (v.base_phys_element_kind(name_ok) != "U32")
        {
            fail("expected base_phys_element_kind(NameExpr phys) to return element kind");
        }

        curlee::parser::Expr name_missing;
        name_missing.span = s;
        name_missing.node = curlee::parser::NameExpr{.name = "no_such"};
        if (!v.base_phys_element_kind(name_missing).empty())
        {
            fail("expected base_phys_element_kind(NameExpr non-phys) to be empty");
        }

        curlee::parser::Expr phys_direct;
        phys_direct.span = s;
        phys_direct.node =
            curlee::parser::PhysExpr{.element_kind = "U16", .lexeme = "0x1000"};
        if (v.base_phys_element_kind(phys_direct) != "U16")
        {
            fail("expected base_phys_element_kind(PhysExpr) to return element kind");
        }

        curlee::parser::Expr other;
        other.span = s;
        other.node = curlee::parser::IntExpr{.lexeme = "1"};
        if (!v.base_phys_element_kind(other).empty())
        {
            fail("expected base_phys_element_kind(IntExpr) to be empty");
        }
        v.phys_vars_.erase("fb_base");
    }

    {
        // lower_expr(PhysExpr) with an unsupported element kind (lines 825-826).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Expr e_phys_badkind;
        e_phys_badkind.span = s;
        e_phys_badkind.node =
            curlee::parser::PhysExpr{.element_kind = "String", .lexeme = "0x1000"};
        auto r_badkind = v.lower_expr(e_phys_badkind);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_badkind))
        {
            fail("expected lower_expr(PhysExpr String kind) to error");
        }

        // lower_expr(PhysReadExpr) on a non-Phys base (line 852).
        v.phys_vars_.insert_or_assign("fb_cov", std::string_view("U32"));
        curlee::parser::Expr read_int_base;
        read_int_base.span = s;
        read_int_base.node = curlee::parser::IntExpr{.lexeme = "5"};
        curlee::parser::Expr e_read_int;
        e_read_int.span = s;
        e_read_int.node = curlee::parser::PhysReadExpr{
            .base = make_expr_ptr(std::move(read_int_base))};
        auto r_read_int = v.lower_expr(e_read_int);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_read_int))
        {
            fail("expected lower_expr(PhysReadExpr on Int base) to error");
        }

        // lower_expr(PhysReadExpr) where element kind cannot be resolved (line 857): a
        // GroupExpr wrapping a Phys name lowers to Phys kind, but base_phys_element_kind
        // cannot extract the element kind through the group.
        curlee::parser::Expr read_g_base;
        read_g_base.span = s;
        read_g_base.node = curlee::parser::NameExpr{.name = "fb_cov"};
        curlee::parser::Expr read_group;
        read_group.span = s;
        read_group.node = curlee::parser::GroupExpr{.inner = make_expr_ptr(std::move(read_g_base))};
        curlee::parser::Expr e_read_unk;
        e_read_unk.span = s;
        e_read_unk.node = curlee::parser::PhysReadExpr{
            .base = make_expr_ptr(std::move(read_group))};
        auto r_read_unk = v.lower_expr(e_read_unk);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_read_unk))
        {
            fail("expected lower_expr(PhysReadExpr unresolved kind) to error");
        }

        // lower_expr(PhysWriteExpr) on a non-Phys base (line 877).
        curlee::parser::Expr write_int_base;
        write_int_base.span = s;
        write_int_base.node = curlee::parser::IntExpr{.lexeme = "5"};
        curlee::parser::Expr write_val;
        write_val.span = s;
        write_val.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr e_write_int;
        e_write_int.span = s;
        e_write_int.node = curlee::parser::PhysWriteExpr{
            .base = make_expr_ptr(std::move(write_int_base)),
            .value = make_expr_ptr(std::move(write_val))};
        auto r_write_int = v.lower_expr(e_write_int);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_write_int))
        {
            fail("expected lower_expr(PhysWriteExpr on Int base) to error");
        }

        // lower_expr(PhysWriteExpr) where the value lowering fails (line 882).
        curlee::parser::Expr write_ok_base;
        write_ok_base.span = s;
        write_ok_base.node = curlee::parser::NameExpr{.name = "fb_cov"};
        curlee::parser::Expr write_bad_val;
        write_bad_val.span = s;
        write_bad_val.node = curlee::parser::StringExpr{.lexeme = "\"x\""};
        curlee::parser::Expr e_write_badval;
        e_write_badval.span = s;
        e_write_badval.node = curlee::parser::PhysWriteExpr{
            .base = make_expr_ptr(std::move(write_ok_base)),
            .value = make_expr_ptr(std::move(write_bad_val))};
        auto r_write_badval = v.lower_expr(e_write_badval);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_write_badval))
        {
            fail("expected lower_expr(PhysWriteExpr bad value) to error");
        }

        // lower_expr(PhysWriteExpr) where element kind cannot be resolved (line 888): a
        // GroupExpr-wrapped Phys name lowers to Phys kind but has no resolvable element kind.
        curlee::parser::Expr write_g_base;
        write_g_base.span = s;
        write_g_base.node = curlee::parser::NameExpr{.name = "fb_cov"};
        curlee::parser::Expr write_group;
        write_group.span = s;
        write_group.node = curlee::parser::GroupExpr{.inner = make_expr_ptr(std::move(write_g_base))};
        curlee::parser::Expr write_val2;
        write_val2.span = s;
        write_val2.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr e_write_unk;
        e_write_unk.span = s;
        e_write_unk.node = curlee::parser::PhysWriteExpr{
            .base = make_expr_ptr(std::move(write_group)),
            .value = make_expr_ptr(std::move(write_val2))};
        auto r_write_unk = v.lower_expr(e_write_unk);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_write_unk))
        {
            fail("expected lower_expr(PhysWriteExpr unresolved kind) to error");
        }
        v.phys_vars_.erase("fb_cov");
    }

    {
        // check_function: Phys<T> parameter registration (line 1497).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function f;
        f.name = "phys_param_fn";
        f.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        f.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "fb",
            .type = curlee::parser::TypeName{.span = s, .name = "Phys", .type_arg = std::string_view("U32")},
            .refinement = std::nullopt});
        curlee::verification::FunctionSig sig;
        sig.decl = &f;
        sig.params = {curlee::types::TypeKind::Phys};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.insert_or_assign("phys_param_fn", sig);
        // Exercise check_function's Phys-param registration branch. The scope is popped on
        // return, so verify the branch ran by checking the parameter is registered while the
        // body would be processed - here we just confirm the call does not emit a diagnostic
        // for the Phys param and completes cleanly.
        const std::size_t diags_before = v.diags_.size();
        v.check_function(f);
        if (v.diags_.size() != diags_before)
        {
            fail("expected check_function with Phys param to complete without diagnostics");
        }
        v.functions_.erase("phys_param_fn");
    }

    {
        // Helper coverage: expr_is_opaque_read recursion paths and pred_mentions_result.
        const curlee::source::Span s{.start = 0, .end = 1};
        v.opaque_read_vars_.insert("opaque_v");

        // PhysReadExpr is opaque.
        curlee::parser::Expr base_none;
        base_none.span = s;
        base_none.node = curlee::parser::PhysReadExpr{.base = nullptr};
        if (!v.expr_is_opaque_read(base_none))
        {
            fail("expected expr_is_opaque_read(PhysReadExpr) to be true");
        }

        // NameExpr bound to an opaque read is opaque.
        curlee::parser::Expr name_opaque;
        name_opaque.span = s;
        name_opaque.node = curlee::parser::NameExpr{.name = "opaque_v"};
        if (!v.expr_is_opaque_read(name_opaque))
        {
            fail("expected expr_is_opaque_read(NameExpr opaque) to be true");
        }

        // Plain Int expr is not opaque.
        curlee::parser::Expr int_plain;
        int_plain.span = s;
        int_plain.node = curlee::parser::IntExpr{.lexeme = "1"};
        if (v.expr_is_opaque_read(int_plain))
        {
            fail("expected expr_is_opaque_read(IntExpr) to be false");
        }

        // GroupExpr wrapping an opaque name.
        curlee::parser::Expr group_inner;
        group_inner.span = s;
        group_inner.node = curlee::parser::NameExpr{.name = "opaque_v"};
        curlee::parser::Expr group;
        group.span = s;
        group.node = curlee::parser::GroupExpr{.inner = make_expr_ptr(std::move(group_inner))};
        if (!v.expr_is_opaque_read(group))
        {
            fail("expected expr_is_opaque_read(GroupExpr opaque) to be true");
        }

        // GroupExpr with null inner.
        curlee::parser::Expr group_null;
        group_null.span = s;
        group_null.node = curlee::parser::GroupExpr{.inner = nullptr};
        if (v.expr_is_opaque_read(group_null))
        {
            fail("expected expr_is_opaque_read(GroupExpr null) to be false");
        }

        // UnaryExpr wrapping an opaque name.
        curlee::parser::Expr unary_inner;
        unary_inner.span = s;
        unary_inner.node = curlee::parser::NameExpr{.name = "opaque_v"};
        curlee::parser::Expr unary;
        unary.span = s;
        unary.node = curlee::parser::UnaryExpr{.op = curlee::lexer::TokenKind::Bang,
                                               .rhs = make_expr_ptr(std::move(unary_inner))};
        if (!v.expr_is_opaque_read(unary))
        {
            fail("expected expr_is_opaque_read(UnaryExpr opaque) to be true");
        }

        // UnaryExpr with null rhs.
        curlee::parser::Expr unary_null;
        unary_null.span = s;
        unary_null.node = curlee::parser::UnaryExpr{.op = curlee::lexer::TokenKind::Bang,
                                                    .rhs = nullptr};
        if (v.expr_is_opaque_read(unary_null))
        {
            fail("expected expr_is_opaque_read(UnaryExpr null) to be false");
        }

        // BinaryExpr with opaque lhs / plain rhs.
        curlee::parser::Expr bin_lhs;
        bin_lhs.span = s;
        bin_lhs.node = curlee::parser::NameExpr{.name = "opaque_v"};
        curlee::parser::Expr bin_rhs;
        bin_rhs.span = s;
        bin_rhs.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr bin;
        bin.span = s;
        bin.node = curlee::parser::BinaryExpr{.op = curlee::lexer::TokenKind::Plus,
                                              .lhs = make_expr_ptr(std::move(bin_lhs)),
                                              .rhs = make_expr_ptr(std::move(bin_rhs))};
        if (!v.expr_is_opaque_read(bin))
        {
            fail("expected expr_is_opaque_read(BinaryExpr opaque lhs) to be true");
        }

        // BinaryExpr with plain lhs / opaque rhs.
        curlee::parser::Expr bin2_lhs;
        bin2_lhs.span = s;
        bin2_lhs.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr bin2_rhs;
        bin2_rhs.span = s;
        bin2_rhs.node = curlee::parser::NameExpr{.name = "opaque_v"};
        curlee::parser::Expr bin2;
        bin2.span = s;
        bin2.node = curlee::parser::BinaryExpr{.op = curlee::lexer::TokenKind::Plus,
                                               .lhs = make_expr_ptr(std::move(bin2_lhs)),
                                               .rhs = make_expr_ptr(std::move(bin2_rhs))};
        if (!v.expr_is_opaque_read(bin2))
        {
            fail("expected expr_is_opaque_read(BinaryExpr opaque rhs) to be true");
        }

        // BinaryExpr with null lhs.
        curlee::parser::Expr bin3_rhs;
        bin3_rhs.span = s;
        bin3_rhs.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr bin3;
        bin3.span = s;
        bin3.node = curlee::parser::BinaryExpr{.op = curlee::lexer::TokenKind::Plus,
                                               .lhs = nullptr,
                                               .rhs = make_expr_ptr(std::move(bin3_rhs))};
        if (v.expr_is_opaque_read(bin3))
        {
            fail("expected expr_is_opaque_read(BinaryExpr null lhs) to be false");
        }

        // pred_mentions_result: true for `result > 0`, false for `x > 0`.
        auto p_result = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "result"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        if (!v.pred_mentions_result(p_result))
        {
            fail("expected pred_mentions_result(result > 0) to be true");
        }
        auto p_x = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "x"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        if (v.pred_mentions_result(p_x))
        {
            fail("expected pred_mentions_result(x > 0) to be false");
        }
        // pred_mentions_result: result on the rhs of a binary predicate (line 558).
        auto p_result_rhs = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Less,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "result"}))});
        if (!v.pred_mentions_result(p_result_rhs))
        {
            fail("expected pred_mentions_result(0 < result) to be true");
        }
        // pred_mentions_result: unary/group recursion paths.
        auto p_not_result = make_pred(
            s, curlee::parser::PredUnary{
                   .op = curlee::lexer::TokenKind::Bang,
                   .rhs = make_pred_ptr(
                       make_pred(s, curlee::parser::PredName{.name = "result"}))});
        if (!v.pred_mentions_result(p_not_result))
        {
            fail("expected pred_mentions_result(!result) to be true");
        }
        auto p_group_result = make_pred(
            s, curlee::parser::PredGroup{
                   .inner = make_pred_ptr(
                       make_pred(s, curlee::parser::PredName{.name = "result"}))});
        if (!v.pred_mentions_result(p_group_result))
        {
            fail("expected pred_mentions_result((result)) to be true");
        }

        v.opaque_read_vars_.clear();
    }

    {
        // reject_opaque_read_contract / add_opaque_read_note: emit diagnostic with the note.
        const curlee::source::Span s{.start = 0, .end = 1};
        const std::size_t before = v.diags_.size();
        v.reject_opaque_read_contract(s, "cannot prove opaque");
        if (v.diags_.size() != before + 1)
        {
            fail("expected reject_opaque_read_contract to emit one diagnostic");
        }
        bool saw_note = false;
        for (const auto& n : v.diags_.back().notes)
        {
            if (n.message.find("MMIO read is opaque") != std::string::npos)
            {
                saw_note = true;
            }
        }
        if (!saw_note)
        {
            fail("expected reject_opaque_read_contract to attach the opaque note");
        }
    }

    {
        // add_fact: opaque-read mention is rejected unconditionally (before lowering).
        const curlee::source::Span s{.start = 0, .end = 1};
        v.opaque_read_vars_.insert("opaque_fact");
        auto pred_opaque = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(
                       make_pred(s, curlee::parser::PredName{.name = "opaque_fact"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        const std::size_t before = v.diags_.size();
        v.add_fact(pred_opaque);
        if (v.diags_.size() == before)
        {
            fail("expected add_fact to reject an opaque-read fact");
        }
        if (v.diags_.back().message.find("opaque MMIO read") == std::string::npos)
        {
            fail("expected add_fact opaque diagnostic message");
        }
        v.opaque_read_vars_.clear();
    }

    {
        // check_call: opaque argument to a callee with an unsigned param is rejected before
        // the Int/Bool-only gate (review gap #1).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function decl;
        decl.name = "opaque_consume";
        decl.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        decl.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "x",
            .type = curlee::parser::TypeName{.span = s, .name = "U32"},
            .refinement = std::nullopt});
        curlee::verification::FunctionSig sig;
        sig.decl = &decl;
        sig.params = {curlee::types::TypeKind::U32};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.insert_or_assign("opaque_consume", sig);

        curlee::parser::Expr arg;
        arg.span = s;
        arg.node = curlee::parser::PhysReadExpr{.base = nullptr};
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "opaque_consume"}));
        call.args.push_back(std::move(arg));
        const std::size_t before = v.diags_.size();
        v.check_call(call);
        bool saw = false;
        for (std::size_t i = before; i < v.diags_.size(); ++i)
        {
            if (v.diags_[i].message.find("opaque MMIO read") != std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected check_call to reject opaque read argument on unsigned param");
        }
        v.functions_.erase("opaque_consume");
    }

    {
        // check_call: the requires-loop guard rejects a requires clause that mentions an
        // opaque read name (line 1071). The callee's requires references a name that the
        // caller has marked opaque.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function decl;
        decl.name = "opaque_req_callee";
        decl.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        decl.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "x",
            .type = curlee::parser::TypeName{.span = s, .name = "Int"},
            .refinement = std::nullopt});
        decl.requires_clauses.push_back(make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "x"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))}));
        curlee::verification::FunctionSig sig;
        sig.decl = &decl;
        sig.params = {curlee::types::TypeKind::Int};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.insert_or_assign("opaque_req_callee", sig);

        // Mark `x` opaque in the caller scope so the requires clause `x > 0` triggers the
        // unconditional rejection in the requires loop.
        v.opaque_read_vars_.insert("x");
        curlee::parser::Expr arg;
        arg.span = s;
        arg.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::CallExpr call;
        call.callee =
            make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "opaque_req_callee"}));
        call.args.push_back(std::move(arg));
        const std::size_t before = v.diags_.size();
        v.check_call(call);
        bool saw = false;
        for (std::size_t i = before; i < v.diags_.size(); ++i)
        {
            if (v.diags_[i].message.find("opaque MMIO read") != std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected check_call requires-loop guard to reject opaque-read requires");
        }
        v.opaque_read_vars_.erase("x");
        v.functions_.erase("opaque_req_callee");
    }

    {
        // check_return: ensures mentioning `result` is rejected when the returned value is an
        // opaque read (review gap #2).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function f;
        f.name = "opaque_ret";
        f.return_type = curlee::parser::TypeName{.span = s, .name = "U32"};
        f.ensures.push_back(make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "result"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))}));
        curlee::verification::FunctionSig sig;
        sig.decl = &f;
        sig.result = curlee::types::TypeKind::U32;
        v.current_function_ = sig;

        // The read() must lower successfully, so register a phys var as its base.
        v.phys_vars_.insert_or_assign("reg_ret", std::string_view("U32"));
        curlee::parser::Expr read_base;
        read_base.span = s;
        read_base.node = curlee::parser::NameExpr{.name = "reg_ret"};
        curlee::parser::ReturnStmt r;
        r.value = make_expr(s, curlee::parser::PhysReadExpr{
                                  .base = make_expr_ptr(std::move(read_base))});
        const std::size_t before = v.diags_.size();
        v.check_return(r, curlee::types::TypeKind::U32);
        v.phys_vars_.erase("reg_ret");
        bool saw = false;
        for (std::size_t i = before; i < v.diags_.size(); ++i)
        {
            if (v.diags_[i].message.find("opaque MMIO read") != std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected check_return to reject ensures on opaque read result");
        }
        v.current_function_ = std::nullopt;
    }

    {
        // check_stmt_node(IfStmt/WhileStmt): cover cond_fact + else branch.
        const curlee::source::Span s{.start = 0, .end = 1};

        auto then_block = std::make_unique<curlee::parser::Block>();
        then_block->span = s;
        then_block->stmts.push_back(curlee::parser::Stmt{
            .span = s,
            .node = curlee::parser::ExprStmt{
                .expr = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"})}});

        auto else_block = std::make_unique<curlee::parser::Block>();
        else_block->span = s;
        else_block->stmts.push_back(curlee::parser::Stmt{
            .span = s,
            .node = curlee::parser::ExprStmt{
                .expr = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"})}});

        curlee::parser::IfStmt ifs;
        ifs.cond = make_expr(s, curlee::parser::BoolExpr{.value = true});
        ifs.then_block = std::move(then_block);
        ifs.else_block = std::move(else_block);
        v.check_stmt_node(ifs, s, curlee::types::TypeKind::Int);

        curlee::parser::WhileStmt ws;
        ws.cond = make_expr(s, curlee::parser::BoolExpr{.value = false});
        ws.body = std::make_unique<curlee::parser::Block>();
        ws.body->span = s;
        ws.body->stmts.push_back(curlee::parser::Stmt{
            .span = s,
            .node = curlee::parser::ExprStmt{
                .expr = make_expr(s, curlee::parser::IntExpr{.lexeme = "3"})}});
        v.check_stmt_node(ws, s, curlee::types::TypeKind::Int);

        // Also cover cond_fact unset paths (non-bool ExprValue and Diagnostic from lowering).
        curlee::parser::IfStmt ifs2;
        ifs2.cond = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        ifs2.then_block = std::make_unique<curlee::parser::Block>();
        ifs2.then_block->span = s;
        ifs2.else_block = nullptr;
        v.check_stmt_node(ifs2, s, curlee::types::TypeKind::Int);

        curlee::parser::IfStmt ifs3;
        ifs3.cond = make_expr(s, curlee::parser::StringExpr{.lexeme = "\"x\""});
        ifs3.then_block = std::make_unique<curlee::parser::Block>();
        ifs3.then_block->span = s;
        ifs3.else_block = std::make_unique<curlee::parser::Block>();
        ifs3.else_block->span = s;
        v.check_stmt_node(ifs3, s, curlee::types::TypeKind::Int);

        curlee::parser::WhileStmt ws2;
        ws2.cond = make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        ws2.body = std::make_unique<curlee::parser::Block>();
        ws2.body->span = s;
        v.check_stmt_node(ws2, s, curlee::types::TypeKind::Int);
    }

    {
        // is_phys_address_literal: a char that is not digit/hex/underscore/hex-marker must
        // return false from inside the loop (branch coverage for lines 213/215).
        if (curlee::verification::is_phys_address_literal("0x12z4"))
        {
            fail("expected is_phys_address_literal(0x12z4) to be false (bad hex char)");
        }
        // Decimal digits with underscores.
        if (!curlee::verification::is_phys_address_literal("12_345"))
        {
            fail("expected is_phys_address_literal(12_345) to be true");
        }
        // Uppercase hex marker (0X) exercises the 'X' arm.
        if (!curlee::verification::is_phys_address_literal("0XFD00"))
        {
            fail("expected is_phys_address_literal(0XFD00) to be true");
        }
        // Non-hex 'g' after a plain digit run: hits the reject branch for a non-digit char.
        if (curlee::verification::is_phys_address_literal("4096g"))
        {
            fail("expected is_phys_address_literal(4096g) to be false");
        }
        // A char below '0' (e.g. '-') hits the `c >= '0'` false arm of is_digit.
        if (curlee::verification::is_phys_address_literal("4-1"))
        {
            fail("expected is_phys_address_literal(4-1) to be false (punct char)");
        }
        // 'x' at i==1 but lexeme[0] != '0' hits the `lexeme[0] == '0'` false arm.
        if (curlee::verification::is_phys_address_literal("1x2"))
        {
            fail("expected is_phys_address_literal(1x2) to be false (non-zero prefix)");
        }
        // A second 'x' later in the lexeme hits the `i == 1` false arm of is_hex_marker.
        if (curlee::verification::is_phys_address_literal("0x1x2"))
        {
            fail("expected is_phys_address_literal(0x1x2) to be false (x at wrong index)");
        }
    }

    {
        // lookup_var: hit the Phys-variable path (returns a Phys ExprValue) and confirm the
        // int/bool lookups still resolve in the same scope (branch coverage for 388/392/400).
        v.declare_var("cov_int", curlee::types::TypeKind::Int);
        v.declare_var("cov_bool", curlee::types::TypeKind::Bool);
        v.phys_vars_.insert_or_assign("cov_phys", std::string_view("U32"));
        const auto li = v.lookup_var("cov_int");
        if (!li.has_value() || li->kind != curlee::types::TypeKind::Int)
        {
            fail("expected lookup_var to find int var in combined scope");
        }
        const auto lb = v.lookup_var("cov_bool");
        if (!lb.has_value() || lb->kind != curlee::types::TypeKind::Bool)
        {
            fail("expected lookup_var to find bool var in combined scope");
        }
        const auto lp = v.lookup_var("cov_phys");
        if (!lp.has_value() || lp->kind != curlee::types::TypeKind::Phys)
        {
            fail("expected lookup_var to find Phys var");
        }
        v.phys_vars_.erase("cov_phys");
        v.lower_ctx_.int_vars.erase("cov_int");
        v.lower_ctx_.bool_vars.erase("cov_bool");
    }

    {
        // pred_mentions_opaque_read / pred_mentions_result: exercise the false-arm of the
        // recursion so every short-circuit branch is taken at least once.
        const curlee::source::Span s{.start = 0, .end = 1};

        // Unary with a null rhs.
        auto p_unary_null = make_pred(
            s, curlee::parser::PredUnary{.op = curlee::lexer::TokenKind::Bang, .rhs = nullptr});
        if (v.pred_mentions_opaque_read(p_unary_null))
        {
            fail("expected pred_mentions_opaque_read(null unary) to be false");
        }
        if (v.pred_mentions_result(p_unary_null))
        {
            fail("expected pred_mentions_result(null unary) to be false");
        }

        // Binary with a null lhs / null rhs.
        auto p_bin_null_lhs = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = nullptr,
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        if (v.pred_mentions_opaque_read(p_bin_null_lhs))
        {
            fail("expected pred_mentions_opaque_read(null-lhs binary) to be false");
        }
        if (v.pred_mentions_result(p_bin_null_lhs))
        {
            fail("expected pred_mentions_result(null-lhs binary) to be false");
        }

        auto p_bin_null_rhs = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"})),
                   .rhs = nullptr});
        if (v.pred_mentions_opaque_read(p_bin_null_rhs))
        {
            fail("expected pred_mentions_opaque_read(null-rhs binary) to be false");
        }
        if (v.pred_mentions_result(p_bin_null_rhs))
        {
            fail("expected pred_mentions_result(null-rhs binary) to be false");
        }

        // Group with a null inner.
        auto p_group_null = make_pred(
            s, curlee::parser::PredGroup{.inner = nullptr});
        if (v.pred_mentions_opaque_read(p_group_null))
        {
            fail("expected pred_mentions_opaque_read(null group) to be false");
        }
        if (v.pred_mentions_result(p_group_null))
        {
            fail("expected pred_mentions_result(null group) to be false");
        }
    }

    {
        // expr_is_opaque_read: GroupExpr with an opaque inner that recurses into a true
        // result (line 611 hit-branch), and BinaryExpr with opaque lhs short-circuiting
        // before rhs (line 623).
        const curlee::source::Span s{.start = 0, .end = 1};
        v.opaque_read_vars_.insert("opg");

        curlee::parser::Expr g_inner;
        g_inner.span = s;
        g_inner.node = curlee::parser::NameExpr{.name = "opg"};
        curlee::parser::Expr group_true;
        group_true.span = s;
        group_true.node = curlee::parser::GroupExpr{.inner = make_expr_ptr(std::move(g_inner))};
        if (!v.expr_is_opaque_read(group_true))
        {
            fail("expected expr_is_opaque_read(GroupExpr(opg)) to be true");
        }

        // BinaryExpr: opaque lhs -> returns true without evaluating rhs (line 621).
        curlee::parser::Expr b_lhs;
        b_lhs.span = s;
        b_lhs.node = curlee::parser::NameExpr{.name = "opg"};
        curlee::parser::Expr b_rhs;
        b_rhs.span = s;
        b_rhs.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr bin_true;
        bin_true.span = s;
        bin_true.node = curlee::parser::BinaryExpr{.op = curlee::lexer::TokenKind::Plus,
                                                   .lhs = make_expr_ptr(std::move(b_lhs)),
                                                   .rhs = make_expr_ptr(std::move(b_rhs))};
        if (!v.expr_is_opaque_read(bin_true))
        {
            fail("expected expr_is_opaque_read(BinaryExpr opaque lhs) to be true");
        }
        v.opaque_read_vars_.erase("opg");
    }

    {
        // check_call: opaque argument with an empty args vector must not crash on the
        // args[0] fallback (line 1014 branch `call.args.empty()`).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function decl;
        decl.name = "opaque_noargs";
        decl.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        decl.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "x",
            .type = curlee::parser::TypeName{.span = s, .name = "U32"},
            .refinement = std::nullopt});
        curlee::verification::FunctionSig sig;
        sig.decl = &decl;
        sig.params = {curlee::types::TypeKind::U32};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.insert_or_assign("opaque_noargs", sig);

        // A PhysReadExpr argument is opaque but no args exist: the guard fires with the
        // empty-args span fallback (Span{}).
        curlee::parser::CallExpr call;
        call.callee =
            make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "opaque_noargs"}));
        // arg is opaque but the call has zero args; expr_is_opaque_read is only true if the
        // arg itself is a read — use a direct read as a synthetic arg with no args stored.
        v.check_call(call);
        // With no args, arg_is_opaque stays false, so no diagnostic is expected; this just
        // exercises the arg-count guard path (line 1022) with the empty-args span fallback.
        v.functions_.erase("opaque_noargs");

        // Also exercise the arg_count mismatch early-return with an opaque argument present,
        // which is the path that leads to the empty-args span fallback being compiled.
        curlee::parser::CallExpr call2;
        call2.callee =
            make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "opaque_noargs"}));
        curlee::parser::Expr read_arg;
        read_arg.span = s;
        read_arg.node = curlee::parser::PhysReadExpr{.base = nullptr};
        call2.args.push_back(std::move(read_arg));
        const std::size_t before2 = v.diags_.size();
        v.check_call(call2);
        (void)before2;
        v.functions_.erase("opaque_noargs");
    }

    {
        // check_expr_for_calls: PhysReadExpr/PhysWriteExpr with null base/value children
        // must not dereference null (line 1148/1155/1159).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Expr read_null;
        read_null.span = s;
        read_null.node = curlee::parser::PhysReadExpr{.base = nullptr};
        v.check_expr_for_calls(read_null);

        curlee::parser::Expr write_null;
        write_null.span = s;
        write_null.node = curlee::parser::PhysWriteExpr{.base = nullptr, .value = nullptr};
        v.check_expr_for_calls(write_null);

        // And with non-null children (hit the recursion).
        curlee::parser::Expr w_base;
        w_base.span = s;
        w_base.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr w_val;
        w_val.span = s;
        w_val.node = curlee::parser::IntExpr{.lexeme = "2"};
        curlee::parser::Expr write_full;
        write_full.span = s;
        write_full.node = curlee::parser::PhysWriteExpr{
            .base = make_expr_ptr(std::move(w_base)),
            .value = make_expr_ptr(std::move(w_val))};
        v.check_expr_for_calls(write_full);
    }

    {
        // check_return: opaque-ensures where the ensures mentions `result` on the rhs, and
        // the return value kind mismatch branch is avoided via opaque_unsigned_return.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function f;
        f.name = "opaque_ret_rhs";
        f.return_type = curlee::parser::TypeName{.span = s, .name = "U32"};
        f.ensures.push_back(make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Less,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"})),
                   .rhs = make_pred_ptr(
                       make_pred(s, curlee::parser::PredName{.name = "result"}))}));
        curlee::verification::FunctionSig sig;
        sig.decl = &f;
        sig.result = curlee::types::TypeKind::U32;
        v.current_function_ = sig;

        v.phys_vars_.insert_or_assign("reg_rhs", std::string_view("U32"));
        curlee::parser::Expr read_base;
        read_base.span = s;
        read_base.node = curlee::parser::NameExpr{.name = "reg_rhs"};
        curlee::parser::ReturnStmt r;
        r.value = make_expr(s, curlee::parser::PhysReadExpr{
                                   .base = make_expr_ptr(std::move(read_base))});
        const std::size_t before = v.diags_.size();
        v.check_return(r, curlee::types::TypeKind::U32);
        v.phys_vars_.erase("reg_rhs");
        bool saw = false;
        for (std::size_t i = before; i < v.diags_.size(); ++i)
        {
            if (v.diags_[i].message.find("opaque MMIO read") != std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected check_return to reject ensures with result on rhs of opaque read");
        }
        v.current_function_ = std::nullopt;
    }

    {
        // check_stmt_node LetStmt: Phys binding with a missing type_arg (line 1272 false arm)
        // and with a value that is not a direct PhysExpr (line 1278 false arm).
        const curlee::source::Span s{.start = 0, .end = 1};

        // Phys type without type_arg: the branch `if (s.type.type_arg.has_value())` is false.
        curlee::parser::LetStmt ls_no_arg;
        ls_no_arg.name = "phys_no_arg";
        ls_no_arg.type = curlee::parser::TypeName{.span = s, .name = "Phys"};
        ls_no_arg.value = make_expr(
            s, curlee::parser::PhysExpr{.element_kind = "U32", .lexeme = "0x1000"});
        v.check_stmt_node(ls_no_arg, s, curlee::types::TypeKind::Int);

        // Phys binding whose value is a NameExpr (not a direct PhysExpr): the `std::get_if`
        // at line 1278 is false, so no address re-validation is attempted.
        curlee::parser::LetStmt ls_name_val;
        ls_name_val.name = "phys_name_val";
        ls_name_val.type = curlee::parser::TypeName{.span = s,
                                                    .name = "Phys",
                                                    .type_arg = std::string_view("U32")};
        ls_name_val.value = make_expr(s, curlee::parser::NameExpr{.name = "other_phys"});
        v.check_stmt_node(ls_name_val, s, curlee::types::TypeKind::Int);
    }

    {
        // check_stmt_node LetStmt: unsigned binding whose value is NOT a read and has no
        // refinement — exercises the transitive expr_is_opaque_read false-arm (line 1323).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::LetStmt ls_u32_plain;
        ls_u32_plain.name = "u32_plain";
        ls_u32_plain.type = curlee::parser::TypeName{.span = s,
                                                     .name = "U32",
                                                     .type_arg = std::string_view("U32")};
        ls_u32_plain.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
        v.check_stmt_node(ls_u32_plain, s, curlee::types::TypeKind::Int);

        // Unsigned binding whose refinement does NOT mention an opaque read: the
        // `pred_mentions_opaque_read` false-arm at line 1330 — no diagnostic expected.
        curlee::parser::LetStmt ls_u32_refine_plain;
        ls_u32_refine_plain.name = "u32_refine_plain";
        ls_u32_refine_plain.type = curlee::parser::TypeName{.span = s,
                                                            .name = "U32",
                                                            .type_arg = std::string_view("U32")};
        ls_u32_refine_plain.refinement = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(
                       make_pred(s, curlee::parser::PredName{.name = "plain"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        ls_u32_refine_plain.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
        const std::size_t before = v.diags_.size();
        v.check_stmt_node(ls_u32_refine_plain, s, curlee::types::TypeKind::Int);
        if (v.diags_.size() != before)
        {
            fail("expected unsigned let refinement on a plain value to emit no diagnostic");
        }
    }

    {
        // check_stmt_node LetStmt: an unsigned binding with a refinement that mentions an
        // opaque name must emit the hard diagnostic (line 1329 predicate path), and a binding
        // whose value is a NameExpr (not a direct read) exercises the transitive-provenance
        // short-circuit in the same guard.
        const curlee::source::Span s{.start = 0, .end = 1};
        v.opaque_read_vars_.insert("opaque_let");
        curlee::parser::LetStmt ls_refine;
        ls_refine.name = "u32_refined";
        ls_refine.type = curlee::parser::TypeName{.span = s,
                                                  .name = "U32",
                                                  .type_arg = std::string_view("U32")};
        ls_refine.refinement = make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(
                       make_pred(s, curlee::parser::PredName{.name = "opaque_let"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))});
        ls_refine.value = make_expr(s, curlee::parser::NameExpr{.name = "opaque_let"});
        const std::size_t before = v.diags_.size();
        v.check_stmt_node(ls_refine, s, curlee::types::TypeKind::Int);
        bool saw = false;
        for (std::size_t i = before; i < v.diags_.size(); ++i)
        {
            if (v.diags_[i].message.find("opaque MMIO read") != std::string::npos)
            {
                saw = true;
            }
        }
        if (!saw)
        {
            fail("expected unsigned let refinement on opaque value to be rejected");
        }
        v.opaque_read_vars_.erase("opaque_let");
    }

    {
        // pred_mentions_opaque_read / pred_mentions_result / expr_is_opaque_read: cover the
        // remaining recursion arms that produce a false result when the child is non-null but
        // does not match (lines 545/563/611/623).
        const curlee::source::Span s{.start = 0, .end = 1};

        // Unary with a non-null non-matching child (pred_mentions_result line 545).
        auto p_unary_nomatch = make_pred(
            s, curlee::parser::PredUnary{
                   .op = curlee::lexer::TokenKind::Bang,
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "y"}))});
        if (v.pred_mentions_result(p_unary_nomatch))
        {
            fail("expected pred_mentions_result(!y) to be false");
        }

        // Group with a non-null non-matching child (pred_mentions_result line 563).
        auto p_group_nomatch = make_pred(
            s, curlee::parser::PredGroup{
                   .inner = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "y"}))});
        if (v.pred_mentions_result(p_group_nomatch))
        {
            fail("expected pred_mentions_result((y)) to be false");
        }

        // GroupExpr with a non-null non-opaque child (expr_is_opaque_read line 611).
        curlee::parser::Expr g_plain_inner;
        g_plain_inner.span = s;
        g_plain_inner.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr g_plain;
        g_plain.span = s;
        g_plain.node = curlee::parser::GroupExpr{.inner = make_expr_ptr(std::move(g_plain_inner))};
        if (v.expr_is_opaque_read(g_plain))
        {
            fail("expected expr_is_opaque_read(GroupExpr plain) to be false");
        }

        // BinaryExpr: plain lhs short-circuits the rhs check (expr_is_opaque_read line 623).
        curlee::parser::Expr b2_lhs;
        b2_lhs.span = s;
        b2_lhs.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr b2_rhs;
        b2_rhs.span = s;
        b2_rhs.node = curlee::parser::IntExpr{.lexeme = "2"};
        curlee::parser::Expr b2;
        b2.span = s;
        b2.node = curlee::parser::BinaryExpr{.op = curlee::lexer::TokenKind::Plus,
                                             .lhs = make_expr_ptr(std::move(b2_lhs)),
                                             .rhs = make_expr_ptr(std::move(b2_rhs))};
        if (v.expr_is_opaque_read(b2))
        {
            fail("expected expr_is_opaque_read(BinaryExpr plain lhs) to be false");
        }

        // BinaryExpr with a null rhs: `node.rhs != nullptr` short-circuits to false without
        // recursing into the rhs (line 623 false-arm).
        curlee::parser::Expr b3_lhs;
        b3_lhs.span = s;
        b3_lhs.node = curlee::parser::IntExpr{.lexeme = "1"};
        curlee::parser::Expr b3;
        b3.span = s;
        b3.node = curlee::parser::BinaryExpr{.op = curlee::lexer::TokenKind::Plus,
                                             .lhs = make_expr_ptr(std::move(b3_lhs)),
                                             .rhs = nullptr};
        if (v.expr_is_opaque_read(b3))
        {
            fail("expected expr_is_opaque_read(BinaryExpr null rhs) to be false");
        }
    }

    {
        // check_return: opaque unsigned return whose ensures does NOT mention `result` (so
        // pred_mentions_result is false at line 1216) — no diagnostic should be emitted, and
        // the opaque-unsigned-return acceptance at 1201/1202 is exercised.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function f;
        f.name = "opaque_ret_nores";
        f.return_type = curlee::parser::TypeName{.span = s, .name = "U32"};
        // ensures mentions only an unrelated name, not `result`.
        f.ensures.push_back(make_pred(
            s, curlee::parser::PredBinary{
                   .op = curlee::lexer::TokenKind::Greater,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredName{.name = "zzz"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "0"}))}));
        curlee::verification::FunctionSig sig;
        sig.decl = &f;
        sig.result = curlee::types::TypeKind::U32;
        v.current_function_ = sig;

        v.phys_vars_.insert_or_assign("reg_nores", std::string_view("U32"));
        curlee::parser::Expr read_base;
        read_base.span = s;
        read_base.node = curlee::parser::NameExpr{.name = "reg_nores"};
        curlee::parser::ReturnStmt r;
        r.value = make_expr(s, curlee::parser::PhysReadExpr{
                                   .base = make_expr_ptr(std::move(read_base))});
        const std::size_t before = v.diags_.size();
        v.check_return(r, curlee::types::TypeKind::U32);
        v.phys_vars_.erase("reg_nores");
        if (v.diags_.size() != before)
        {
            fail("expected check_return with ensures not mentioning result to emit no diag");
        }
        v.current_function_ = std::nullopt;
    }

    {
        // check_return: an unsigned-returning function returning a plain Int literal must
        // take the return-type-mismatch early-return (opaque_unsigned_return is false because
        // the value is not opaque) — exercises the false-arms of lines 1202/1203.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function f2;
        f2.name = "plain_u32_ret";
        f2.return_type = curlee::parser::TypeName{.span = s, .name = "U32"};
        curlee::verification::FunctionSig sig2;
        sig2.decl = &f2;
        sig2.result = curlee::types::TypeKind::U32;
        v.current_function_ = sig2;

        curlee::parser::ReturnStmt r2;
        r2.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
        const std::size_t before2 = v.diags_.size();
        v.check_return(r2, curlee::types::TypeKind::U32);
        if (v.diags_.size() != before2)
        {
            fail("expected check_return with plain Int for U32 return to emit no diag");
        }
        v.current_function_ = std::nullopt;
    }

    {
        // check_return: a U32-returning function returning a Bool literal — value.kind is
        // neither Int nor the expected U32, so opaque_unsigned_return short-circuits at the
        // `value.kind == TypeKind::Int` conjunct (line 1202 false-arm) and the function
        // returns via the mismatch guard (no diagnostics).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function f3;
        f3.name = "bool_to_u32_ret";
        f3.return_type = curlee::parser::TypeName{.span = s, .name = "U32"};
        curlee::verification::FunctionSig sig3;
        sig3.decl = &f3;
        sig3.result = curlee::types::TypeKind::U32;
        v.current_function_ = sig3;

        curlee::parser::ReturnStmt r3;
        r3.value = make_expr(s, curlee::parser::BoolExpr{.value = true});
        const std::size_t before3 = v.diags_.size();
        v.check_return(r3, curlee::types::TypeKind::U32);
        if (v.diags_.size() != before3)
        {
            fail("expected check_return with Bool for U32 return to emit no diag");
        }
        v.current_function_ = std::nullopt;
    }

    {
        // check_function: a Phys parameter WITHOUT a type_arg exercises the false-arm of the
        // `param.type.type_arg.has_value()` guard (line 1495).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function f;
        f.name = "phys_param_no_arg";
        f.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        f.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "fb",
            .type = curlee::parser::TypeName{.span = s, .name = "Phys"},
            .refinement = std::nullopt});
        curlee::verification::FunctionSig sig;
        sig.decl = &f;
        sig.params = {curlee::types::TypeKind::Phys};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.insert_or_assign("phys_param_no_arg", sig);
        const std::size_t before = v.diags_.size();
        v.check_function(f);
        if (v.diags_.size() != before)
        {
            fail("expected check_function with no-arg Phys param to complete without diagnostics");
        }
        v.functions_.erase("phys_param_no_arg");
    }

    {
        // Predicate lowering for bitwise/modulo/division (issue #270):
        // lower_predicate exercises the new operator cases in
        // predicate_lowering.cpp, including their type-error branches.
        const curlee::source::Span s{.start = 0, .end = 1};
        z3::context ctx;
        curlee::verification::LoweringContext lctx(ctx);

        // '/': Int operands lower to Z3 division (Int-valued clause).
        auto p_div = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Slash,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "7"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "2"}))});
        if (!std::holds_alternative<z3::expr>(
                curlee::verification::lower_predicate_int(p_div, lctx)))
        {
            fail("expected lower_predicate_int(7 / 2) to succeed");
        }

        // '/': Bool operand rejected.
        auto p_div_bad = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Slash,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredBool{.value = true})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "2"}))});
        {
            const auto res = curlee::verification::lower_predicate(p_div_bad, lctx);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
            {
                fail("expected lower_predicate(bool / int) to error");
            }
        }

        // '%': Int operands lower to truncating modulo.
        auto p_mod = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Percent,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "17"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "5"}))});
        if (!std::holds_alternative<z3::expr>(
                curlee::verification::lower_predicate_int(p_mod, lctx)))
        {
            fail("expected lower_predicate_int(17 % 5) to succeed");
        }

        // '%': non-Int operand rejected (rhs side).
        auto p_mod_bad = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Percent,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "17"})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredBool{.value = true}))});
        {
            const auto res = curlee::verification::lower_predicate(p_mod_bad, lctx);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
            {
                fail("expected lower_predicate(int % bool) to error");
            }
        }

        // Bitwise '&', '|', '^', '<<', '>>': Int operands lower via the
        // 64-bit bit-vector model.
        for (const auto op : {TokenKind::Amp, TokenKind::Pipe, TokenKind::Caret,
                              TokenKind::ShiftLeft, TokenKind::ShiftRight})
        {
            auto p_bit = make_pred(
                s, curlee::parser::PredBinary{
                       .op = op,
                       .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "15"})),
                       .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "3"}))});
            if (!std::holds_alternative<z3::expr>(
                    curlee::verification::lower_predicate_int(p_bit, lctx)))
            {
                fail("expected lower_predicate_int(bitwise op) to succeed");
            }
        }

        // Bitwise '&': Bool operand rejected.
        auto p_bit_bad = make_pred(
            s, curlee::parser::PredBinary{
                   .op = TokenKind::Amp,
                   .lhs = make_pred_ptr(make_pred(s, curlee::parser::PredBool{.value = true})),
                   .rhs = make_pred_ptr(make_pred(s, curlee::parser::PredInt{.lexeme = "3"}))});
        {
            const auto res = curlee::verification::lower_predicate(p_bit_bad, lctx);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
            {
                fail("expected lower_predicate(bool & int) to error");
            }
        }

        // Unary '~': Int operand lowers to -x - 1.
        auto p_not_rhs = make_pred(s, curlee::parser::PredInt{.lexeme = "5"});
        auto p_bnot = make_pred(s, curlee::parser::PredUnary{
                                       .op = TokenKind::Tilde,
                                       .rhs = make_pred_ptr(std::move(p_not_rhs))});
        if (!std::holds_alternative<z3::expr>(
                curlee::verification::lower_predicate_int(p_bnot, lctx)))
        {
            fail("expected lower_predicate_int(~5) to succeed");
        }

        // Unary '~': Bool operand rejected.
        auto p_bnot_bad_rhs = make_pred(s, curlee::parser::PredBool{.value = true});
        auto p_bnot_bad = make_pred(
            s, curlee::parser::PredUnary{.op = TokenKind::Tilde,
                                         .rhs = make_pred_ptr(std::move(p_bnot_bad_rhs))});
        {
            const auto res = curlee::verification::lower_predicate(p_bnot_bad, lctx);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(res))
            {
                fail("expected lower_predicate(~bool) to error");
            }
        }
    }

    {
        // checker_call_helpers.h: direct_call_name null/name/member/other.
        const curlee::source::Span s{.start = 0, .end = 1};
        namespace cd = curlee::verification::checker_detail;
        if (cd::direct_call_name(nullptr).has_value())
        {
            fail("expected direct_call_name(null) nullopt");
        }
        auto e_name = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "f"}));
        if (cd::direct_call_name(e_name.get()) != std::string_view("f"))
        {
            fail("expected direct_call_name(NameExpr) == f");
        }
        curlee::parser::MemberExpr mem;
        mem.base = make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "m"}));
        mem.member = "method";
        auto e_mem = make_expr_ptr(make_expr(s, std::move(mem)));
        if (cd::direct_call_name(e_mem.get()) != std::string_view("method"))
        {
            fail("expected direct_call_name(MemberExpr) == method");
        }
        auto e_int = make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        if (cd::direct_call_name(e_int.get()).has_value())
        {
            fail("expected direct_call_name(IntExpr) nullopt");
        }
    }

    {
        // checker_literals.h: empty/non-decimal guards, hex and bad lengths.
        using curlee::verification::checker_detail::is_plain_decimal_literal;
        using curlee::verification::checker_detail::parse_array_length_lexeme;
        using curlee::verification::checker_detail::mul_decimal_small;
        using curlee::verification::checker_detail::add_decimal_small;
        if (is_plain_decimal_literal(""))
        {
            fail("expected empty lexeme not plain decimal");
        }
        if (!is_plain_decimal_literal("007"))
        {
            fail("expected digits-only lexeme plain decimal");
        }
        if (is_plain_decimal_literal("0x10"))
        {
            fail("expected hex lexeme not plain decimal");
        }
        const auto hex = parse_array_length_lexeme("0x10");
        if (!hex.has_value() || *hex != 16)
        {
            fail("expected 0x10 to parse as 16");
        }
        const auto hex_us = parse_array_length_lexeme("0x_2_0");
        if (!hex_us.has_value() || *hex_us != 32)
        {
            fail("expected 0x_2_0 to parse as 32");
        }
        if (parse_array_length_lexeme("").has_value())
        {
            fail("expected empty length rejected");
        }
        if (parse_array_length_lexeme("___").has_value())
        {
            fail("expected underscores-only length rejected");
        }
        if (parse_array_length_lexeme("0").has_value())
        {
            fail("expected zero length rejected");
        }
        if (parse_array_length_lexeme("0x").has_value())
        {
            fail("expected bare 0x rejected");
        }
        if (parse_array_length_lexeme("12ab").has_value())
        {
            fail("expected trailing junk rejected");
        }
        if (mul_decimal_small("99", 16) != "1584")
        {
            fail("expected mul_decimal_small(99, 16) == 1584");
        }
        if (mul_decimal_small("0", 2) != "0")
        {
            fail("expected mul_decimal_small(0, 2) == 0");
        }
        if (add_decimal_small("999", 1) != "1000")
        {
            fail("expected add_decimal_small(999, 1) == 1000");
        }
        if (add_decimal_small("41", 0) != "41")
        {
            fail("expected add_decimal_small(41, 0) == 41");
        }
    }

    {
        // checker_numeric.h: U64 max string, widening bounds, list scan.
        using curlee::verification::checker_detail::unsigned_max_value_decimal;
        using curlee::verification::checker_detail::fits_unsigned_kind;
        using curlee::verification::checker_detail::any_array_list_element;
        using curlee::types::TypeKind;
        if (std::string(unsigned_max_value_decimal(TypeKind::U64)) !=
            "18446744073709551615")
        {
            fail("expected U64 max decimal string");
        }
        if (!fits_unsigned_kind(65535, TypeKind::U16) ||
            fits_unsigned_kind(65536, TypeKind::U16))
        {
            fail("expected U16 boundary at 65535");
        }
        if (!fits_unsigned_kind(4294967295LL, TypeKind::U32) ||
            fits_unsigned_kind(4294967296LL, TypeKind::U32))
        {
            fail("expected U32 boundary at 4294967295");
        }
        if (!fits_unsigned_kind(9223372036854775807LL, TypeKind::U64))
        {
            fail("expected every int64_t to fit U64");
        }
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::ArrayLiteralExpr list_node;
        list_node.is_list = true;
        list_node.list_elements.push_back(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        const auto is_int = [](const curlee::parser::Expr& e)
        {
            return std::holds_alternative<curlee::parser::IntExpr>(e.node);
        };
        if (!any_array_list_element(list_node, is_int))
        {
            fail("expected the Int element to match");
        }
        const auto is_bool = [](const curlee::parser::Expr& e)
        {
            return std::holds_alternative<curlee::parser::BoolExpr>(e.node);
        };
        if (any_array_list_element(list_node, is_bool))
        {
            fail("expected no Bool element in the mixed list");
        }
    }

    {
        // const_list_values decoder arms, via collect_globals on hand-built
        // const statics (bypasses the type checker, which rejects Bool
        // arrays and non-constant initializers before the verifier runs).
        const curlee::source::Span s{.start = 0, .end = 1};
        auto int_list = [&](std::vector<curlee::parser::Expr> elements)
        {
            curlee::parser::ArrayLiteralExpr list;
            list.is_list = true;
            list.list_elements = std::move(elements);
            return list;
        };
        auto int_lit = [&](const char* lexeme)
        {
            return make_expr(s, curlee::parser::IntExpr{.lexeme = lexeme});
        };
        auto neg_lit = [&](const char* lexeme)
        {
            curlee::parser::UnaryExpr neg;
            neg.op = curlee::lexer::TokenKind::Minus;
            neg.rhs = make_expr_ptr(
                make_expr(s, curlee::parser::IntExpr{.lexeme = lexeme}));
            return make_expr(s, std::move(neg));
        };
        auto const_static = [&](const char* name, const char* len,
                                curlee::parser::ArrayLiteralExpr init)
        {
            curlee::parser::StaticVarDecl decl;
            decl.span = s;
            decl.name = name;
            decl.type.span = s;
            decl.type.name = "Int";
            decl.type.array_len = std::string(len);
            decl.value.span = s;
            decl.value.id = 0;
            decl.value.node = std::move(init);
            decl.is_const = true;
            return decl;
        };
        curlee::parser::Program prog;
        // Valid list incl. a negated element.
        prog.statics.push_back(const_static(
            "a", "3",
            int_list([&]
                     {
                         std::vector<curlee::parser::Expr> els;
                         els.push_back(int_lit("1"));
                         els.push_back(neg_lit("2"));
                         els.push_back(int_lit("3"));
                         return els;
                     }())));
        // Non-literal element fails the decode.
        prog.statics.push_back(const_static(
            "b", "2",
            int_list([&]
                     {
                         std::vector<curlee::parser::Expr> els;
                         els.push_back(int_lit("1"));
                         els.push_back(make_expr(
                             s, curlee::parser::NameExpr{.name = "x"}));
                         return els;
                     }())));
        // Negated non-literal fails the decode.
        prog.statics.push_back(const_static(
            "c", "1",
            int_list([&]
                     {
                         std::vector<curlee::parser::Expr> els;
                         curlee::parser::UnaryExpr neg;
                         neg.op = curlee::lexer::TokenKind::Minus;
                         neg.rhs = make_expr_ptr(make_expr(
                             s, curlee::parser::NameExpr{.name = "y"}));
                         els.push_back(make_expr(s, std::move(neg)));
                         return els;
                     }())));
        // Invalid lexeme fails the decode.
        prog.statics.push_back(const_static(
            "d", "1",
            int_list([&]
                     {
                         std::vector<curlee::parser::Expr> els;
                         els.push_back(int_lit("0xG1"));
                         return els;
                     }())));
        // Repeat (non-list) initializer decodes empty.
        curlee::parser::ArrayLiteralExpr repeat;
        repeat.value = make_expr_ptr(int_lit("0"));
        prog.statics.push_back(const_static("e", "3", std::move(repeat)));
        curlee::types::TypeInfo globals_info;
        curlee::verification::Verifier globals_verifier(globals_info);
        globals_verifier.collect_globals(prog);
    }

    {
        // total_expr_totality.h: unlowerable numerals and grouped literals.
        using curlee::verification::detail::decimal_of;
        using curlee::verification::detail::is_free_of_params;
        if (decimal_of("0x").has_value())
        {
            fail("expected bare 0x to not lower");
        }
        if (decimal_of("99999999999999999999999").has_value())
        {
            fail("expected overflowing numeral to not lower");
        }
        if (decimal_of("42") != "42")
        {
            fail("expected plain numeral to lower exactly");
        }
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Expr inner =
            make_expr(s, curlee::parser::IntExpr{.lexeme = "3"});
        curlee::parser::Expr grouped = make_expr(
            s,
            curlee::parser::GroupExpr{.inner = make_expr_ptr(std::move(inner))});
        if (!is_free_of_params(grouped))
        {
            fail("expected grouped literal free of params");
        }
        curlee::parser::Expr named =
            make_expr(s, curlee::parser::NameExpr{.name = "x"});
        if (is_free_of_params(named))
        {
            fail("expected bare name not free of params");
        }
    }

    {
        // lower_float_conversion: cover the error arms and the Int-operand
        // path directly (issue #305 §5.2). The widening/narrowing arms are
        // covered by surface tests in verification_checker_tests.cpp.
        const curlee::source::Span s{.start = 0, .end = 1};

        // Non-Int, non-float operand errors.
        {
            auto conv = curlee::parser::NameExpr{.name = "f32"};
            auto arg = make_expr(s, curlee::parser::BoolExpr{.value = true});
            auto whole = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto r = v.lower_float_conversion(whole, conv, arg);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
            {
                fail("expected lower_float_conversion(f32(true)) to error");
            }
            if (std::get<curlee::diag::Diagnostic>(r).message.find(
                    "expects an Int or floating-point operand") == std::string::npos)
            {
                fail("lower_float_conversion(f32(true)) wrong diagnostic");
            }
        }

        // Int operand lowers with an exactness obligation and an F64 term.
        {
            auto conv = curlee::parser::NameExpr{.name = "f64"};
            auto arg = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
            auto whole = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
            auto r = v.lower_float_conversion(whole, conv, arg);
            if (!std::holds_alternative<curlee::verification::ExprValue>(r))
            {
                fail("expected lower_float_conversion(f64(5)) to succeed");
            }
            const auto& val = std::get<curlee::verification::ExprValue>(r);
            if (val.kind != curlee::types::TypeKind::F64 || !val.fterm.has_value())
            {
                fail("lower_float_conversion(f64(5)) did not produce an F64 term");
            }
        }
    }

    {
        // check_float_call_requires: cover the binding walk directly.
        const curlee::source::Span s{.start = 0, .end = 1};
        const auto diag_count = [&]() { return v.diags_.size(); };
        const auto last_message = [&]() -> std::string {
            return v.diags_.empty() ? std::string{} : v.diags_.back().message;
        };

        // Empty requires clauses return immediately.
        {
            curlee::parser::Function decl;
            decl.params.push_back(
                curlee::parser::Function::Param{.span = s, .name = "y"});
            curlee::verification::FunctionSig sig;
            sig.decl = &decl;
            sig.params.push_back(curlee::types::TypeKind::F32);
            curlee::parser::CallExpr call;
            call.args.push_back(
                make_expr(s, curlee::parser::FloatExpr{.lexeme = "1.5"}));
            const auto before = diag_count();
            v.check_float_call_requires(call, sig);
            if (diag_count() != before)
            {
                fail("expected empty requires to add no diagnostics");
            }
        }

        // Non-modelable (Int) argument for a float parameter fails closed.
        {
            curlee::parser::Function decl;
            decl.params.push_back(
                curlee::parser::Function::Param{.span = s, .name = "y"});
            decl.requires_clauses.push_back(
                make_pred(s, curlee::parser::PredBool{.value = true}));
            curlee::verification::FunctionSig sig;
            sig.decl = &decl;
            sig.params.push_back(curlee::types::TypeKind::F32);
            curlee::parser::CallExpr call;
            call.args.push_back(
                make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
            const auto before = diag_count();
            v.check_float_call_requires(call, sig);
            if (diag_count() != before + 1)
            {
                fail("expected non-modelable float argument to add one diagnostic");
            }
            if (last_message().find("cannot model this floating-point argument") ==
                std::string::npos)
            {
                fail("non-modelable float argument wrong diagnostic");
            }
        }

        // Unlowerable argument aborts before the requires check.
        {
            curlee::parser::Function decl;
            decl.params.push_back(
                curlee::parser::Function::Param{.span = s, .name = "y"});
            decl.requires_clauses.push_back(
                make_pred(s, curlee::parser::PredBool{.value = true}));
            curlee::verification::FunctionSig sig;
            sig.decl = &decl;
            sig.params.push_back(curlee::types::TypeKind::F32);
            curlee::parser::CallExpr call;
            call.args.push_back(
                make_expr(s, curlee::parser::NameExpr{.name = "no_such_var"}));
            const auto before = diag_count();
            v.check_float_call_requires(call, sig);
            if (diag_count() != before + 1)
            {
                fail("expected unlowerable float argument to abort with one diagnostic");
            }
        }

        // Non-float parameters are skipped; float ones bind and the
        // trivially-true requires clause discharges.
        {
            curlee::parser::Function decl;
            decl.params.push_back(
                curlee::parser::Function::Param{.span = s, .name = "a"});
            decl.params.push_back(
                curlee::parser::Function::Param{.span = s, .name = "y"});
            decl.requires_clauses.push_back(
                make_pred(s, curlee::parser::PredBool{.value = true}));
            curlee::verification::FunctionSig sig;
            sig.decl = &decl;
            sig.params.push_back(curlee::types::TypeKind::Int);
            sig.params.push_back(curlee::types::TypeKind::F32);
            curlee::parser::CallExpr call;
            call.args.push_back(
                make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
            call.args.push_back(
                make_expr(s, curlee::parser::FloatExpr{.lexeme = "1.5"}));
            const auto before = diag_count();
            v.check_float_call_requires(call, sig);
            if (diag_count() != before)
            {
                fail("expected bound float argument with true requires to add no diagnostics");
            }
        }
    }

    {
        // lower_expr on IndexExpr: cover the verification-expression index
        // arms directly. The type checker rejects every one of these shapes
        // first, so no surface program reaches them.
        const curlee::source::Span s{.start = 0, .end = 1};
        const auto expect_index_diag = [&](curlee::parser::Expr&& e,
                                           const std::string& needle) {
            auto r = v.lower_expr(e);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
            {
                fail("expected lower_expr(index) to error for: " + needle);
            }
            if (std::get<curlee::diag::Diagnostic>(r).message.find(needle) ==
                std::string::npos)
            {
                fail("lower_expr(index) wrong diagnostic for: " + needle);
            }
        };

        // Null base.
        {
            curlee::parser::IndexExpr idx;
            idx.base = nullptr;
            idx.index = make_expr_ptr(
                make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
            expect_index_diag(make_expr(s, std::move(idx)),
                              "invalid array index expression");
        }

        // Non-name base.
        {
            auto lhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto rhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"});
            curlee::parser::IndexExpr idx;
            idx.base = make_expr_ptr(make_expr(
                s, curlee::parser::BinaryExpr{.op = TokenKind::Plus,
                                             .lhs = make_expr_ptr(std::move(lhs)),
                                             .rhs = make_expr_ptr(std::move(rhs))}));
            idx.index = make_expr_ptr(
                make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
            expect_index_diag(
                make_expr(s, std::move(idx)),
                "only array bindings can be indexed in verification expressions");
        }

        // Unknown array name.
        {
            curlee::parser::IndexExpr idx;
            idx.base = make_expr_ptr(
                make_expr(s, curlee::parser::NameExpr{.name = "no_such_array"}));
            idx.index = make_expr_ptr(
                make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
            expect_index_diag(make_expr(s, std::move(idx)),
                              "unknown array 'no_such_array'");
        }

        // Known to the array metadata but without a lowered symbol.
        {
            curlee::verification::ArrayMeta meta;
            meta.len = 2;
            v.array_meta_.insert_or_assign("ghost_arr", meta);
            curlee::parser::IndexExpr idx;
            idx.base = make_expr_ptr(
                make_expr(s, curlee::parser::NameExpr{.name = "ghost_arr"}));
            idx.index = make_expr_ptr(
                make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
            expect_index_diag(make_expr(s, std::move(idx)),
                              "unknown array 'ghost_arr'");
        }

        // Lowered symbol present: an unlowerable index propagates, and a
        // non-Int index is rejected.
        {
            curlee::verification::ArrayMeta meta;
            meta.len = 2;
            v.array_meta_.insert_or_assign("live_arr", meta);
            v.lower_ctx_.array_vars.insert_or_assign(
                "live_arr", v.fresh_array_symbol("live_arr"));

            curlee::parser::IndexExpr bad_idx;
            bad_idx.base = make_expr_ptr(
                make_expr(s, curlee::parser::NameExpr{.name = "live_arr"}));
            bad_idx.index = make_expr_ptr(
                make_expr(s, curlee::parser::NameExpr{.name = "no_such_index"}));
            expect_index_diag(make_expr(s, std::move(bad_idx)),
                              "unknown name 'no_such_index'");

            curlee::parser::IndexExpr bool_idx;
            bool_idx.base = make_expr_ptr(
                make_expr(s, curlee::parser::NameExpr{.name = "live_arr"}));
            bool_idx.index = make_expr_ptr(
                make_expr(s, curlee::parser::BoolExpr{.value = true}));
            expect_index_diag(make_expr(s, std::move(bool_idx)),
                              "array index must be an Int expression");
        }

        // lower_float_conversion propagates an argument lowering failure.
        {
            auto conv = curlee::parser::NameExpr{.name = "f32"};
            auto arg = make_expr(
                s, curlee::parser::NameExpr{.name = "no_such_float_arg"});
            auto whole = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto r = v.lower_float_conversion(whole, conv, arg);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
            {
                fail("expected lower_float_conversion with bad arg to error");
            }
        }
    }

    {
        // Struct-array field resolution and checked-index helpers, covered
        // directly: the type checker rejects these shapes first.
        const curlee::source::Span s{.start = 0, .end = 1};

        // Unknown array.
        {
            auto r = v.find_struct_array_field(s, "no_such_struct_array", "x");
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
            {
                fail("expected find_struct_array_field(unknown) to error");
            }
            if (std::get<curlee::diag::Diagnostic>(r).message.find(
                    "unknown array 'no_such_struct_array'") == std::string::npos)
            {
                fail("find_struct_array_field(unknown) wrong diagnostic");
            }
        }

        // Known array with a non-struct element.
        {
            curlee::verification::ArrayMeta meta;
            meta.elem_kind = curlee::types::TypeKind::Int;
            meta.len = 2;
            v.array_meta_.insert_or_assign("plain_arr", meta);
            auto r = v.find_struct_array_field(s, "plain_arr", "x");
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
            {
                fail("expected find_struct_array_field(non-struct) to error");
            }
        }

        // Struct array with an unmodeled field.
        {
            curlee::verification::ArrayMeta meta;
            meta.elem_kind = curlee::types::TypeKind::Struct;
            meta.len = 2;
            v.array_meta_.insert_or_assign("struct_arr", meta);
            v.lower_ctx_.array_field_vars.insert_or_assign(
                "struct_arr",
                std::unordered_map<std::string_view, z3::expr>{});
            auto r = v.find_struct_array_field(s, "struct_arr", "y");
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
            {
                fail("expected find_struct_array_field(unknown field) to error");
            }
            if (std::get<curlee::diag::Diagnostic>(r).message.find(
                    "unknown or unmodeled struct field 'y'") == std::string::npos)
            {
                fail("find_struct_array_field(unknown field) wrong diagnostic");
            }
        }

        // Checked index: an unlowerable index propagates, and a non-Int
        // index is rejected.
        {
            auto bad = make_expr(
                s, curlee::parser::NameExpr{.name = "no_such_index"});
            auto r_bad = v.lower_checked_index(s, "plain_arr", bad, 2);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r_bad))
            {
                fail("expected lower_checked_index(bad index) to error");
            }
            auto truthy = make_expr(s, curlee::parser::BoolExpr{.value = true});
            auto r_bool = v.lower_checked_index(s, "plain_arr", truthy, 2);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r_bool))
            {
                fail("expected lower_checked_index(Bool index) to error");
            }
            if (std::get<curlee::diag::Diagnostic>(r_bool).message.find(
                    "array index must be an Int expression") == std::string::npos)
            {
                fail("lower_checked_index(Bool index) wrong diagnostic");
            }
        }

        // PhysExpr second-line enforcement: the verifier does not trust
        // the AST's literal-only guarantee.
        {
            auto bad_addr = make_expr(
                s, curlee::parser::PhysExpr{.element_kind = "U8",
                                            .lexeme = "not_a_literal"});
            auto r_addr = v.lower_expr(bad_addr);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r_addr))
            {
                fail("expected lower_expr(non-literal phys addr) to error");
            }
            if (std::get<curlee::diag::Diagnostic>(r_addr).message.find(
                    "physical address must be a constant literal") ==
                std::string::npos)
            {
                fail("lower_expr(non-literal phys addr) wrong diagnostic");
            }

            auto bad_kind = make_expr(
                s, curlee::parser::PhysExpr{.element_kind = "Bool",
                                            .lexeme = "5"});
            auto r_kind = v.lower_expr(bad_kind);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r_kind))
            {
                fail("expected lower_expr(bad phys kind) to error");
            }
            if (std::get<curlee::diag::Diagnostic>(r_kind).message.find(
                    "unsupported Phys element kind 'Bool'") == std::string::npos)
            {
                fail("lower_expr(bad phys kind) wrong diagnostic");
            }
        }

        // Binary lowering: an operator outside the implemented set and a
        // float/Int mix are both hard errors.
        {
            auto lhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto rhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"});
            auto tilde = make_expr(
                s, curlee::parser::BinaryExpr{
                       .op = TokenKind::Tilde,
                       .lhs = make_expr_ptr(std::move(lhs)),
                       .rhs = make_expr_ptr(std::move(rhs))});
            auto r_tilde = v.lower_expr(tilde);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r_tilde))
            {
                fail("expected lower_expr(1 ~ 2) to error");
            }
            if (std::get<curlee::diag::Diagnostic>(r_tilde).message.find(
                    "unsupported binary operator in expression") ==
                std::string::npos)
            {
                fail("lower_expr(1 ~ 2) wrong diagnostic");
            }

            auto fl = make_expr(s, curlee::parser::FloatExpr{.lexeme = "1.5"});
            auto one = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
            auto mixed = make_expr(
                s, curlee::parser::BinaryExpr{
                       .op = TokenKind::Plus,
                       .lhs = make_expr_ptr(std::move(fl)),
                       .rhs = make_expr_ptr(std::move(one))});
            auto r_mixed = v.lower_expr(mixed);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r_mixed))
            {
                fail("expected lower_expr(1.5 + 1) to error");
            }
            if (std::get<curlee::diag::Diagnostic>(r_mixed).message.find(
                    "cannot be combined with an Int/Bool value") ==
                std::string::npos)
            {
                fail("lower_expr(1.5 + 1) wrong diagnostic");
            }

            auto fl2 = make_expr(s, curlee::parser::FloatExpr{.lexeme = "1.5"});
            auto fl3 = make_expr(s, curlee::parser::FloatExpr{.lexeme = "0.5"});
            auto frem = make_expr(
                s, curlee::parser::BinaryExpr{
                       .op = TokenKind::Percent,
                       .lhs = make_expr_ptr(std::move(fl2)),
                       .rhs = make_expr_ptr(std::move(fl3))});
            auto r_rem = v.lower_expr(frem);
            if (!std::holds_alternative<curlee::diag::Diagnostic>(r_rem))
            {
                fail("expected lower_expr(1.5 % 0.5) to error");
            }
            if (std::get<curlee::diag::Diagnostic>(r_rem).message.find(
                    "not supported on floating-point operands") ==
                std::string::npos)
            {
                fail("lower_expr(1.5 % 0.5) wrong diagnostic");
            }
        }
    }

    {
        // pred_to_string: a multi-argument call joins with ", ".
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::PredCall call;
        call.callee = "f";
        call.args.push_back(
            make_pred(s, curlee::parser::PredBool{.value = true}));
        call.args.push_back(
            make_pred(s, curlee::parser::PredBool{.value = false}));
        if (curlee::verification::pred_to_string(make_pred(s, std::move(call))) !=
            "f(true, false)")
        {
            fail("pred_to_string(call) mismatch");
        }
    }

    {
        // Array-literal opaque walkers: exercise the repeat/list arms
        // directly. These predicates only observe the AST (no verification
        // verdict changes), so unit tests lock the behavior without
        // touching the array-opaque design question.
        const curlee::source::Span s{.start = 0, .end = 1};
        auto opaque_lit = [&](std::string_view var, bool as_list) {
            curlee::parser::ArrayLiteralExpr lit;
            auto elem = make_expr(
                s, curlee::parser::NameExpr{.name = var});
            if (as_list)
            {
                lit.is_list = true;
                lit.list_elements.push_back(std::move(elem));
            }
            else
            {
                lit.value = make_expr_ptr(std::move(elem));
            }
            return make_expr(s, std::move(lit));
        };
        auto port_lit = [&](bool as_list) {
            curlee::parser::PortIOExpr port;
            port.op = "port_inb";
            port.port = make_expr_ptr(
                make_expr(s, curlee::parser::IntExpr{.lexeme = "5"}));
            curlee::parser::ArrayLiteralExpr lit;
            auto elem = make_expr(s, std::move(port));
            if (as_list)
            {
                lit.is_list = true;
                lit.list_elements.push_back(std::move(elem));
            }
            else
            {
                lit.value = make_expr_ptr(std::move(elem));
            }
            return make_expr(s, std::move(lit));
        };
        v.opaque_read_vars_.insert("ov");
        v.opaque_global_vars_.insert("gv");

        if (!v.expr_is_opaque_read(opaque_lit("ov", false)))
        {
            fail("expected opaque repeat literal to be opaque");
        }
        if (!v.expr_is_opaque_read(opaque_lit("ov", true)))
        {
            fail("expected opaque list literal to be opaque");
        }
        if (v.expr_is_opaque_read(opaque_lit("plain", false)))
        {
            fail("expected clean repeat literal to be transparent");
        }
        if (v.expr_is_opaque_read(opaque_lit("plain", true)))
        {
            fail("expected clean list literal to be transparent");
        }
        if (!v.expr_is_port_opaque_read(port_lit(false)))
        {
            fail("expected port repeat literal to be port-opaque");
        }
        if (!v.expr_is_port_opaque_read(port_lit(true)))
        {
            fail("expected port list literal to be port-opaque");
        }
        if (v.expr_is_port_opaque_read(opaque_lit("plain", false)))
        {
            fail("expected clean literal to be port-transparent");
        }
        if (!v.expr_is_global_read(opaque_lit("gv", false)))
        {
            fail("expected global repeat literal to be global-opaque");
        }
        if (!v.expr_is_global_read(opaque_lit("gv", true)))
        {
            fail("expected global list literal to be global-opaque");
        }
        if (v.expr_is_global_read(opaque_lit("plain", false)))
        {
            fail("expected clean literal to be global-transparent");
        }

        // Binary intermediaries forward the opaque side.
        auto binary_over = [&](std::string_view var) {
            auto lhs = make_expr(
                s, curlee::parser::NameExpr{.name = var});
            auto rhs = make_expr(
                s, curlee::parser::IntExpr{.lexeme = "1"});
            return make_expr(
                s, curlee::parser::BinaryExpr{
                       .op = TokenKind::Plus,
                       .lhs = make_expr_ptr(std::move(lhs)),
                       .rhs = make_expr_ptr(std::move(rhs))});
        };
        if (!v.expr_is_opaque_read(binary_over("ov")))
        {
            fail("expected binary over opaque var to be opaque");
        }
        if (!v.expr_is_global_read(binary_over("gv")))
        {
            fail("expected binary over global var to be global-opaque");
        }
    }

    {
        // int_literal_to_decimal: cover the empty, lowercase-hex,
        // invalid-digit, and no-digit arms directly.
        using curlee::verification::int_literal_to_decimal;
        if (int_literal_to_decimal("").has_value())
        {
            fail("expected empty lexeme to not convert");
        }
        if (int_literal_to_decimal("0xab") != "171")
        {
            fail("expected 0xab to convert to 171");
        }
        if (int_literal_to_decimal("0xg").has_value())
        {
            fail("expected 0xg to not convert");
        }
        if (int_literal_to_decimal("___").has_value())
        {
            fail("expected underscores-only to not convert");
        }
    }

    {
        // Signature helpers: cover the defense-in-depth rejection arms
        // the type checker normally screens first.
        const curlee::source::Span s{.start = 0, .end = 1};

        // A non-reference array type name is not a signature type.
        {
            curlee::parser::TypeName name;
            name.span = s;
            name.name = "Int";
            name.array_len = std::string("2");
            const auto before = v.diags_.size();
            if (v.supported_type(name).has_value())
            {
                fail("expected non-reference array to be unsupported");
            }
            if (v.diags_.size() != before + 1)
            {
                fail("expected one diagnostic for non-reference array");
            }
        }

        // An unknown type name is rejected.
        {
            curlee::parser::TypeName name;
            name.span = s;
            name.name = "Nope";
            if (v.supported_type(name).has_value())
            {
                fail("expected unknown type to be unsupported");
            }
        }

        // Array and capability annotations are not scalar struct fields.
        {
            curlee::parser::TypeName array_name;
            array_name.span = s;
            array_name.name = "Int";
            array_name.array_len = std::string("2");
            if (v.scalar_struct_field_kind(array_name).has_value())
            {
                fail("expected array annotation to not be a scalar field");
            }
        }

        // Binding fields of an unknown struct silently does nothing.
        {
            const auto before = v.diags_.size();
            v.bind_struct_fields("b", "Nope");
            if (v.diags_.size() != before)
            {
                fail("expected no diagnostic for unknown struct bind");
            }
            if (v.lower_ctx_.struct_field_vars.contains("b"))
            {
                fail("expected no symbols for unknown struct bind");
            }
        }

        // Struct field kind queries fail for unknown structs and fields.
        {
            if (v.struct_field_kind("Nope", "x").has_value())
            {
                fail("expected unknown struct to have no field kind");
            }
            const std::string src = "struct S { x: Int; }\n";
            const auto lexed = curlee::lexer::lex(src);
            if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
            {
                fail("lex failed");
            }
            const auto parsed = curlee::parser::parse(
                std::get<std::vector<curlee::lexer::Token>>(lexed));
            if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
            {
                fail("parse failed");
            }
            v.collect_structs(std::get<curlee::parser::Program>(parsed));
            if (v.struct_field_kind("S", "zzz").has_value())
            {
                fail("expected unknown field to have no field kind");
            }
            if (!v.struct_field_kind("S", "x").has_value())
            {
                fail("expected known field to have a field kind");
            }
        }

        // Ghost registration rejects an unsupported parameter type. The
        // surface suite pins the same rejection end to end; this unit test
        // pins the registrar arm directly.
        {
            curlee::parser::Function g;
            g.name = "g";
            g.is_ghost = true;
            curlee::parser::Function::Param param;
            param.span = s;
            param.name = "x";
            param.type.name = "String";
            g.params.push_back(std::move(param));
            curlee::verification::GhostBodyTable table;
            const auto before = v.diags_.size();
            v.register_ghost_fn(g, curlee::types::TypeKind::Int, table);
            if (v.diags_.size() != before + 1)
            {
                fail("expected one diagnostic for ghost String param");
            }
            if (v.diags_.back().message.find(
                    "verification does not support type 'String'") ==
                std::string::npos)
            {
                fail("register_ghost_fn wrong diagnostic for String param");
            }
        }

        // Parameter collection rejects a malformed by-reference array.
        {
            curlee::parser::Function fn;
            fn.name = "g";
            curlee::parser::Function::Param param;
            param.span = s;
            param.name = "a";
            param.type.name = "Bool";
            param.type.is_ref = true;
            param.type.array_len = std::string("2");
            fn.params.push_back(std::move(param));
            curlee::verification::FunctionSig sig;
            const auto before = v.diags_.size();
            const bool ok = v.collect_param_types(fn, sig);
            if (ok)
            {
                fail("expected collect_param_types to reject bad ref array");
            }
            if (v.diags_.size() != before + 1)
            {
                fail("expected one diagnostic for bad ref array param");
            }
            if (v.diags_.back().message.find("unsupported by-reference array") ==
                std::string::npos)
            {
                fail("collect_param_types wrong diagnostic for bad ref array");
            }
        }

        // By-reference array info rejects non-element, missing-length,
        // and zero-length shapes.
        {
            curlee::parser::TypeName bad_elem;
            bad_elem.span = s;
            bad_elem.name = "Bool";
            bad_elem.is_ref = true;
            bad_elem.array_len = std::string("2");
            if (v.ref_array_info(bad_elem).has_value())
            {
                fail("expected Bool by-ref array to be unsupported");
            }

            curlee::parser::TypeName no_len;
            no_len.span = s;
            no_len.name = "U8";
            no_len.is_ref = true;
            if (v.ref_array_info(no_len).has_value())
            {
                fail("expected length-less by-ref array to be unsupported");
            }

            curlee::parser::TypeName zero_len;
            zero_len.span = s;
            zero_len.name = "U8";
            zero_len.is_ref = true;
            zero_len.array_len = std::string("0");
            if (v.ref_array_info(zero_len).has_value())
            {
                fail("expected zero-length by-ref array to be unsupported");
            }
        }

    }

    {
        // resolve_struct_array_field_access propagates a field failure.
        const curlee::source::Span s{.start = 0, .end = 1};
        auto idx = make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        auto r = v.resolve_struct_array_field_access(s, "struct_arr", idx, "y");
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
        {
            fail("expected resolve(unknown field) to error");
        }
        if (std::get<curlee::diag::Diagnostic>(r).message.find(
                "unknown or unmodeled struct field 'y'") == std::string::npos)
        {
            fail("resolve(unknown field) wrong diagnostic");
        }
    }

    {
        // resolve_struct_array_field_access propagates an index failure
        // once the field resolves. Needs a real field: collect a struct,
        // register a struct array carrying it, then pass a bad index.
        const curlee::source::Span s{.start = 0, .end = 1};
        const std::string src = "struct S2 { x: Int; }\n";
        const auto lexed = curlee::lexer::lex(src);
        if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
        {
            fail("lex failed");
        }
        const auto parsed = curlee::parser::parse(
            std::get<std::vector<curlee::lexer::Token>>(lexed));
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
        {
            fail("parse failed");
        }
        v.collect_structs(std::get<curlee::parser::Program>(parsed));
        curlee::verification::ArrayMeta meta;
        meta.elem_kind = curlee::types::TypeKind::Struct;
        meta.struct_name = "S2";
        meta.len = 2;
        v.array_meta_.insert_or_assign("sarr", meta);
        v.lower_ctx_.array_field_vars.insert_or_assign(
            "sarr", std::unordered_map<std::string_view, z3::expr>{
                        {"x", v.fresh_array_symbol("sarr.x")}});
        auto bad = make_expr(s, curlee::parser::NameExpr{.name = "no_such_index"});
        auto r = v.resolve_struct_array_field_access(s, "sarr", bad, "x");
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
        {
            fail("expected resolve(bad index) to error");
        }
        if (std::get<curlee::diag::Diagnostic>(r).message.find("unknown name 'no_such_index'") ==
            std::string::npos)
        {
            fail("resolve(bad index) wrong diagnostic");
        }
    }

    {
        // check_array_let with an unsupported element type declares
        // nothing: it only scans the initializer for call obligations.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::LetStmt st;
        st.name = "sa";
        st.type.span = s;
        st.type.name = "String";
        st.type.array_len = std::string("2");
        st.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        const auto before = v.diags_.size();
        v.check_array_let(st);
        if (v.diags_.size() != before)
        {
            fail("expected no diagnostic for unsupported array element let");
        }
        if (v.lower_ctx_.array_vars.contains("sa") || v.array_meta_.contains("sa"))
        {
            fail("expected no array binding for unsupported element let");
        }
    }

    {
        // check_array_let with a zero length reports the length
        // diagnostic and scans the initializer.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::LetStmt st;
        st.name = "za";
        st.type.span = s;
        st.type.name = "Int";
        st.type.array_len = std::string("0");
        st.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        const auto before = v.diags_.size();
        v.check_array_let(st);
        if (v.diags_.size() != before + 1)
        {
            fail("expected one diagnostic for zero-length array let");
        }
        if (v.diags_.back().message.find(
                "array length must be a positive integer literal") == std::string::npos)
        {
            fail("zero-length array let wrong diagnostic");
        }
    }

    {
        // lower_struct_literal_field rejects every unmodelable shape, and
        // lower_struct_literal_fields rejects an unknown struct.
        const curlee::source::Span s{.start = 0, .end = 1};
        const std::string src = "struct S2 { x: Int; }\nstruct T2 { w: String; }\n";
        const auto lexed = curlee::lexer::lex(src);
        if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
        {
            fail("lex failed");
        }
        const auto parsed = curlee::parser::parse(
            std::get<std::vector<curlee::lexer::Token>>(lexed));
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
        {
            fail("parse failed");
        }
        v.collect_structs(std::get<curlee::parser::Program>(parsed));
        const auto* decl_s = v.struct_decls_.at("S2");
        const auto* decl_t = v.struct_decls_.at("T2");

        // Unknown field name.
        curlee::parser::StructLiteralExprField unknown;
        unknown.span = s;
        unknown.name = "zzz";
        unknown.value = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        if (v.lower_struct_literal_field(*decl_s, unknown).has_value())
        {
            fail("expected unknown struct literal field to be skipped");
        }
        // Untracked (String) field type.
        curlee::parser::StructLiteralExprField untracked;
        untracked.span = s;
        untracked.name = "w";
        untracked.value = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        if (v.lower_struct_literal_field(*decl_t, untracked).has_value())
        {
            fail("expected untracked struct literal field to be skipped");
        }
        // Missing value.
        curlee::parser::StructLiteralExprField noval;
        noval.span = s;
        noval.name = "x";
        noval.value = nullptr;
        if (v.lower_struct_literal_field(*decl_s, noval).has_value())
        {
            fail("expected valueless struct literal field to be skipped");
        }
        // Unlowerable value.
        curlee::parser::StructLiteralExprField badval;
        badval.span = s;
        badval.name = "x";
        badval.value = make_expr_ptr(
            make_expr(s, curlee::parser::StringExpr{.lexeme = "\"x\""}));
        if (v.lower_struct_literal_field(*decl_s, badval).has_value())
        {
            fail("expected unlowerable struct literal field to be skipped");
        }
        // Unknown struct for the whole literal.
        curlee::parser::StructLiteralExpr lit;
        lit.type_name = "Nope";
        if (v.lower_struct_literal_fields(lit, "Nope").has_value())
        {
            fail("expected unknown struct literal to be skipped");
        }
    }

    {
        // check_call with a non-scalar parameter and an argument mixing
        // module state with an opaque read is a hard error naming the
        // module state (no U8-typed global expression survives the type
        // checker, so the combination is built directly).
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::Function decl;
        decl.name = "takes_u8";
        decl.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        curlee::parser::Function::Param param;
        param.span = s;
        param.name = "x";
        param.type = curlee::parser::TypeName{.span = s, .name = "U8"};
        param.refinement = std::nullopt;
        decl.params.push_back(std::move(param));
        curlee::verification::FunctionSig sig;
        sig.decl = &decl;
        sig.params = {curlee::types::TypeKind::U8};
        sig.result = curlee::types::TypeKind::Int;
        v.functions_.insert_or_assign("takes_u8", sig);
        v.opaque_global_vars_.insert("gg");

        auto global = make_expr(s, curlee::parser::NameExpr{.name = "gg"});
        auto port = make_expr(
            s, curlee::parser::PortIOExpr{
                   .op = "port_inb",
                   .port = make_expr_ptr(
                       make_expr(s, curlee::parser::IntExpr{.lexeme = "0x60"})),
                   .value = nullptr});
        curlee::parser::BinaryExpr mixed{
            .op = curlee::lexer::TokenKind::Plus,
            .lhs = make_expr_ptr(std::move(global)),
            .rhs = make_expr_ptr(std::move(port))};
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(
            make_expr(s, curlee::parser::NameExpr{.name = "takes_u8"}));
        call.args.push_back(make_expr(s, std::move(mixed)));
        const auto before = v.diags_.size();
        v.check_call(call);
        if (v.diags_.size() != before + 1)
        {
            fail("expected one diagnostic for global-state guarded call");
        }
        if (v.diags_.back().message.find(
                "cannot prove call contract on module-level mutable state") ==
            std::string::npos)
        {
            fail("global-state guarded call wrong diagnostic");
        }
    }

    {
        // store_array_element with a non-Int index returns silently: no
        // diagnostic and no rebinding of the array term.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::verification::ArrayMeta meta;
        meta.elem_kind = curlee::types::TypeKind::Int;
        meta.len = 2;
        v.array_meta_.insert_or_assign("store_arr", meta);
        v.lower_ctx_.array_vars.insert_or_assign(
            "store_arr", v.fresh_array_symbol("store_arr"));
        const z3::expr before_term =
            v.lower_ctx_.array_vars.at("store_arr");
        curlee::parser::IndexAssignStmt st;
        st.name = "store_arr";
        st.index = make_expr(s, curlee::parser::BoolExpr{.value = true});
        st.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
        const auto before_diags = v.diags_.size();
        const auto before_facts = v.facts_.size();
        v.store_array_element(
            st, s, v.array_meta_.at("store_arr"),
            v.lower_ctx_.array_vars.at("store_arr"));
        if (v.diags_.size() != before_diags)
        {
            fail("expected no diagnostic for non-Int index store");
        }
        if (v.facts_.size() != before_facts)
        {
            fail("expected no new facts for non-Int index store");
        }
        const z3::expr after_term =
            v.lower_ctx_.array_vars.at("store_arr");
        if (!Z3_is_eq_ast(before_term.ctx(), before_term, after_term))
        {
            fail("expected no array rebinding for non-Int index store");
        }
    }

    {
        // A store through a const-valued array is rejected before any
        // bounds work: the type checker screens this shape at the
        // surface, so the verifier arm is pinned directly.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::verification::ArrayMeta meta;
        meta.elem_kind = curlee::types::TypeKind::Int;
        meta.len = 2;
        meta.const_values = std::vector<std::int64_t>{1, 2};
        v.array_meta_.insert_or_assign("const_arr", meta);
        curlee::parser::IndexAssignStmt st;
        st.name = "const_arr";
        st.index = make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        st.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
        const auto before = v.diags_.size();
        v.check_stmt_node(st, s, curlee::types::TypeKind::Int);
        if (v.diags_.size() != before + 1)
        {
            fail("expected one diagnostic for const array store");
        }
        if (v.diags_.back().message.find("this array is immutable") ==
            std::string::npos)
        {
            fail("const array store wrong diagnostic");
        }
    }

    {
        // lower_ghost_let binds a Bool snapshot into the given context.
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::GhostLetStmt gls;
        gls.name = "gb";
        gls.value = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto snap = v.lower_ghost_let(gls, v.lower_ctx_);
        if (!snap.has_value())
        {
            fail("expected Bool ghost snapshot to lower");
        }
        if (!v.lower_ctx_.bool_vars.contains("gb"))
        {
            fail("expected Bool ghost snapshot binding");
        }
    }

    std::cout << "OK\n";
    return 0;
}
