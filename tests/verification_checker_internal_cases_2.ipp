// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
using curlee::lexer::TokenKind;

static std::size_t checker_diag_count(const curlee::verification::Verifier& v)
{
    return v.diags_.size();
}

static std::string
checker_last_message(const curlee::verification::Verifier& v)
{
    return v.diags_.empty() ? std::string{} : v.diags_.back().message;
}

static void
check_checker_internal_case_007_part_01(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
        const auto before = checker_diag_count(v);
        v.check_float_call_requires(call, sig);
        if (checker_diag_count(v) != before)
        {
            fail("expected empty requires to add no diagnostics");
        }
    }
}

static void
check_checker_internal_case_007_part_02(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
        const auto before = checker_diag_count(v);
        v.check_float_call_requires(call, sig);
        if (checker_diag_count(v) != before + 1)
        {
            fail(
                "expected non-modelable float argument to add one diagnostic");
        }
        if (checker_last_message(v).find(
                "cannot model this floating-point argument") ==
            std::string::npos)
        {
            fail("non-modelable float argument wrong diagnostic");
        }
    }
}

static void
check_checker_internal_case_007_part_03(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
        const auto before = checker_diag_count(v);
        v.check_float_call_requires(call, sig);
        if (checker_diag_count(v) != before + 1)
        {
            fail("expected unlowerable float argument to abort with one "
                 "diagnostic");
        }
    }
}

static void
check_checker_internal_case_007_part_04(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
        const auto before = checker_diag_count(v);
        v.check_float_call_requires(call, sig);
        if (checker_diag_count(v) != before)
        {
            fail("expected bound float argument with true requires to add no "
                 "diagnostics");
        }
    }
}
static void check_checker_internal_case_007(curlee::verification::Verifier& v)
{
    {
        // check_float_call_requires: cover the binding walk directly.
        const curlee::source::Span s{.start = 0, .end = 1};

        // Empty requires clauses return immediately.
        check_checker_internal_case_007_part_01(v, s);

        // Non-modelable (Int) argument for a float parameter fails closed.
        check_checker_internal_case_007_part_02(v, s);

        // Unlowerable argument aborts before the requires check.
        check_checker_internal_case_007_part_03(v, s);

        // Non-float parameters are skipped; float ones bind and the
        // trivially-true requires clause discharges.
        check_checker_internal_case_007_part_04(v, s);
    }
}

static void expect_index_diagnostic(curlee::verification::Verifier& v,
                                    curlee::parser::Expr&& expr,
                                    const std::string& needle)
{
    auto result = v.lower_expr(expr);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(result))
    {
        fail("expected lower_expr(index) to error for: " + needle);
    }
    if (std::get<curlee::diag::Diagnostic>(result).message.find(needle) ==
        std::string::npos)
    {
        fail("lower_expr(index) wrong diagnostic for: " + needle);
    }
}

static void
check_checker_internal_case_008_part_01(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
    {
        curlee::parser::IndexExpr idx;
        idx.base = nullptr;
        idx.index = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        expect_index_diagnostic(v, make_expr(s, std::move(idx)),
                                "invalid array index expression");
    }
}

static void
check_checker_internal_case_008_part_02(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
    {
        auto lhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        auto rhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"});
        curlee::parser::IndexExpr idx;
        idx.base = make_expr_ptr(make_expr(
            s,
            curlee::parser::BinaryExpr{.op = TokenKind::Plus,
                                       .lhs = make_expr_ptr(std::move(lhs)),
                                       .rhs = make_expr_ptr(std::move(rhs))}));
        idx.index = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        expect_index_diagnostic(
            v, make_expr(s, std::move(idx)),
            "only array bindings can be indexed in verification expressions");
    }
}

static void
check_checker_internal_case_008_part_03(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
    {
        curlee::parser::IndexExpr idx;
        idx.base = make_expr_ptr(
            make_expr(s, curlee::parser::NameExpr{.name = "no_such_array"}));
        idx.index = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        expect_index_diagnostic(v, make_expr(s, std::move(idx)),
                                "unknown array 'no_such_array'");
    }
}

static void
check_checker_internal_case_008_part_04(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
    {
        curlee::verification::ArrayMeta meta;
        meta.len = 2;
        v.array_meta_.insert_or_assign("ghost_arr", meta);
        curlee::parser::IndexExpr idx;
        idx.base = make_expr_ptr(
            make_expr(s, curlee::parser::NameExpr{.name = "ghost_arr"}));
        idx.index = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        expect_index_diagnostic(v, make_expr(s, std::move(idx)),
                                "unknown array 'ghost_arr'");
    }
}

static void
check_checker_internal_case_008_part_05(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
        expect_index_diagnostic(v, make_expr(s, std::move(bad_idx)),
                                "unknown name 'no_such_index'");

        curlee::parser::IndexExpr bool_idx;
        bool_idx.base = make_expr_ptr(
            make_expr(s, curlee::parser::NameExpr{.name = "live_arr"}));
        bool_idx.index = make_expr_ptr(
            make_expr(s, curlee::parser::BoolExpr{.value = true}));
        expect_index_diagnostic(v, make_expr(s, std::move(bool_idx)),
                                "array index must be an Int expression");
    }
}

static void
check_checker_internal_case_008_part_06(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
static void check_checker_internal_case_008(curlee::verification::Verifier& v)
{
    {
        // lower_expr on IndexExpr: cover the verification-expression index
        // arms directly. The type checker rejects every one of these shapes
        // first, so no surface program reaches them.
        const curlee::source::Span s{.start = 0, .end = 1};

        // Null base.
        check_checker_internal_case_008_part_01(v, s);

        // Non-name base.
        check_checker_internal_case_008_part_02(v, s);

        // Unknown array name.
        check_checker_internal_case_008_part_03(v, s);

        // Known to the array metadata but without a lowered symbol.
        check_checker_internal_case_008_part_04(v, s);

        // Lowered symbol present: an unlowerable index propagates, and a
        // non-Int index is rejected.
        check_checker_internal_case_008_part_05(v, s);

        // lower_float_conversion propagates an argument lowering failure.
        check_checker_internal_case_008_part_06(v, s);
    }
}

static void
run_checker_internal_case_group_2(curlee::verification::Verifier& v)
{
    check_checker_internal_case_007(v);
    check_checker_internal_case_008(v);
}
