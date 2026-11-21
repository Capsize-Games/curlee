// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Issue #327 step 1 tests: predicate-text family in checker_pred_text.h.
// Covers zero-arg calls, forall bound-variable exclusion, deep-nesting
// depth guard, hostile empty lexemes, and model-var int/result arms so
// the new header holds 100% line/function/branch coverage.

static void check_checker_internal_case_023()
{
    namespace cd = curlee::verification::checker_detail;
    const curlee::source::Span s{.start = 0, .end = 1};
    if (cd::pred_to_string(make_pred(s, curlee::parser::PredInt{
                                            .lexeme = "7"})) != "7")
    {
        fail("pred_to_string(int) mismatch");
    }
    if (cd::pred_to_string(make_pred(s, curlee::parser::PredFloat{
                                            .lexeme = "1.5"})) != "1.5")
    {
        fail("pred_to_string(float) mismatch");
    }
    if (cd::pred_to_string(make_pred(s, curlee::parser::PredName{
                                            .name = "x"})) != "x")
    {
        fail("pred_to_string(name) mismatch");
    }
    if (cd::pred_to_string(make_pred(s, curlee::parser::PredBool{
                                            .value = false})) != "false")
    {
        fail("pred_to_string(false) mismatch");
    }
    auto base = make_pred(s, curlee::parser::PredName{.name = "p"});
    if (cd::pred_to_string(make_pred(s, curlee::parser::PredMember{
                                            .base = make_pred_ptr(
                                                std::move(base)),
                                            .field = "f"})) != "p.f")
    {
        fail("pred_to_string(member) mismatch");
    }
    auto idx = make_pred(s, curlee::parser::PredName{.name = "i"});
    if (cd::pred_to_string(make_pred(s, curlee::parser::PredIndex{
                                            .array = "a",
                                            .index = make_pred_ptr(
                                                std::move(idx))})) != "a[i]")
    {
        fail("pred_to_string(index) mismatch");
    }
    auto inner = make_pred(s, curlee::parser::PredBool{.value = true});
    if (cd::pred_to_string(make_pred(s, curlee::parser::PredOld{
                                            .inner = make_pred_ptr(
                                                std::move(inner))})) !=
        "old(true)")
    {
        fail("pred_to_string(old) mismatch");
    }
}

static void check_checker_internal_case_024()
{
    namespace cd = curlee::verification::checker_detail;
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::PredCall zero;
    zero.callee = "g";
    if (cd::pred_to_string(make_pred(s, std::move(zero))) != "g()")
    {
        fail("pred_to_string(zero-arg) mismatch");
    }
    curlee::parser::PredCall one;
    one.callee = "h";
    one.args.push_back(
        make_pred(s, curlee::parser::PredBool{.value = true}));
    if (cd::pred_to_string(make_pred(s, std::move(one))) != "h(true)")
    {
        fail("pred_to_string(one-arg) mismatch");
    }
    auto grp = make_pred(s, curlee::parser::PredGroup{
                                .inner = make_pred_ptr(make_pred(
                                    s, curlee::parser::PredBool{
                                           .value = true}))});
    if (cd::pred_to_string(grp).find('(') == std::string::npos)
    {
        fail("pred_to_string(group) mismatch");
    }
    auto lo = make_pred(s, curlee::parser::PredName{.name = "a"});
    auto hi = make_pred(s, curlee::parser::PredName{.name = "b"});
    auto bd = make_pred(s, curlee::parser::PredName{.name = "x"});
    curlee::parser::PredForall fa;
    fa.var = "x";
    fa.lo = make_pred_ptr(std::move(lo));
    fa.hi = make_pred_ptr(std::move(hi));
    fa.body = make_pred_ptr(std::move(bd));
    const std::string rendered =
        cd::pred_to_string(make_pred(s, std::move(fa)));
    if (rendered.find("forall x in") == std::string::npos)
    {
        fail("pred_to_string(forall) mismatch");
    }
    if (rendered.find("a..b") == std::string::npos)
    {
        fail("pred_to_string(forall bounds) mismatch");
    }
    auto ulhs = make_pred(s, curlee::parser::PredName{.name = "y"});
    auto unr = make_pred(s, curlee::parser::PredUnary{
                                .op = curlee::lexer::TokenKind::Bang,
                                .rhs = make_pred_ptr(std::move(ulhs))});
    if (cd::pred_to_string(unr).find('!') == std::string::npos)
    {
        fail("pred_to_string(unary) mismatch");
    }
}

static void check_checker_internal_case_025()
{
    namespace cd = curlee::verification::checker_detail;
    const curlee::source::Span s{.start = 0, .end = 1};
    std::unordered_set<std::string_view> names;
    auto arg = make_pred(s, curlee::parser::PredName{.name = "q"});
    curlee::parser::PredCall call;
    call.callee = "f";
    call.args.push_back(std::move(arg));
    cd::collect_pred_names(make_pred(s, std::move(call)), names);
    if (!names.contains("q"))
    {
        fail("collect(call) missed arg");
    }
    names.clear();
    auto unr = make_pred(s, curlee::parser::PredName{.name = "u"});
    cd::collect_pred_names(
        make_pred(s, curlee::parser::PredUnary{
                         .op = curlee::lexer::TokenKind::Bang,
                         .rhs = make_pred_ptr(std::move(unr))}),
        names);
    if (!names.contains("u"))
    {
        fail("collect(unary) missed name");
    }
    names.clear();
    auto bl = make_pred(s, curlee::parser::PredName{.name = "l"});
    auto br = make_pred(s, curlee::parser::PredName{.name = "r"});
    cd::collect_pred_names(
        make_pred(s, curlee::parser::PredBinary{
                         .op = curlee::lexer::TokenKind::AndAnd,
                         .lhs = make_pred_ptr(std::move(bl)),
                         .rhs = make_pred_ptr(std::move(br))}),
        names);
    if (!names.contains("l") || !names.contains("r"))
    {
        fail("collect(binary) missed side");
    }
    names.clear();
    auto gi = make_pred(s, curlee::parser::PredName{.name = "gi"});
    cd::collect_pred_names(
        make_pred(s, curlee::parser::PredGroup{
                         .inner = make_pred_ptr(std::move(gi))}),
        names);
    if (!names.contains("gi"))
    {
        fail("collect(group) missed name");
    }
}

static void check_checker_internal_case_029()
{
    namespace cd = curlee::verification::checker_detail;
    const curlee::source::Span s{.start = 0, .end = 1};
    std::unordered_set<std::string_view> names;
    auto ii = make_pred(s, curlee::parser::PredName{.name = "ii"});
    cd::collect_pred_names(
        make_pred(s, curlee::parser::PredIndex{
                         .array = "arr",
                         .index = make_pred_ptr(std::move(ii))}),
        names);
    if (!names.contains("ii"))
    {
        fail("collect(index) missed name");
    }
    names.clear();
    auto oi = make_pred(s, curlee::parser::PredName{.name = "oi"});
    cd::collect_pred_names(
        make_pred(s, curlee::parser::PredOld{
                         .inner = make_pred_ptr(std::move(oi))}),
        names);
    if (!names.contains("oi"))
    {
        fail("collect(old) missed name");
    }
    names.clear();
    auto mb = make_pred(s, curlee::parser::PredName{.name = "mb"});
    cd::collect_pred_names(
        make_pred(s, curlee::parser::PredMember{
                         .base = make_pred_ptr(std::move(mb)),
                         .field = "f"}),
        names);
    if (!names.contains("mb"))
    {
        fail("collect(member) missed base");
    }
    names.clear();
    curlee::parser::PredCall empty;
    empty.callee = "e";
    cd::collect_pred_names(make_pred(s, std::move(empty)), names);
    if (!names.empty())
    {
        fail("collect(empty call) should be empty");
    }
}

static void check_checker_internal_case_026()
{
    namespace cd = curlee::verification::checker_detail;
    const curlee::source::Span s{.start = 0, .end = 1};
    auto lo = make_pred(s, curlee::parser::PredName{.name = "a"});
    auto hi = make_pred(s, curlee::parser::PredName{.name = "b"});
    auto bx = make_pred(s, curlee::parser::PredName{.name = "x"});
    auto by = make_pred(s, curlee::parser::PredName{.name = "y"});
    curlee::parser::PredBinary body_node;
    body_node.op = curlee::lexer::TokenKind::Plus;
    body_node.lhs = make_pred_ptr(std::move(bx));
    body_node.rhs = make_pred_ptr(std::move(by));
    auto body = make_pred(s, std::move(body_node));
    curlee::parser::PredForall fa;
    fa.var = "x";
    fa.lo = make_pred_ptr(std::move(lo));
    fa.hi = make_pred_ptr(std::move(hi));
    fa.body = make_pred_ptr(std::move(body));
    std::unordered_set<std::string_view> names;
    cd::collect_pred_names(make_pred(s, std::move(fa)), names);
    if (!names.contains("a") || !names.contains("b"))
    {
        fail("collect(forall) missed bound");
    }
    if (!names.contains("y"))
    {
        fail("collect(forall) missed free var");
    }
    if (names.contains("x"))
    {
        fail("collect(forall) leaked bound var");
    }
    std::unordered_set<std::string_view> empty_names;
    cd::collect_pred_names(
        make_pred(s, curlee::parser::PredInt{.lexeme = "1"}),
        empty_names);
    if (!empty_names.empty())
    {
        fail("collect(int) should be empty");
    }
    if (cd::pred_to_string(make_pred(s, curlee::parser::PredInt{
                                            .lexeme = ""})) != "")
    {
        fail("pred_to_string(empty) mismatch");
    }
    curlee::parser::PredCall hostile;
    hostile.callee = "";
    if (cd::pred_to_string(make_pred(s, std::move(hostile))) != "()")
    {
        fail("pred_to_string(hostile) mismatch");
    }
}

static void check_checker_internal_case_027(
    curlee::verification::Verifier& v)
{
    namespace cd = curlee::verification::checker_detail;
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::verification::LoweringContext ctx(v.solver_.context());
    ctx.int_vars.emplace("x", v.solver_.context().int_const("x"));
    ctx.result_int = v.solver_.context().int_const("result");
    auto px = make_pred(s, curlee::parser::PredName{.name = "x"});
    if (cd::model_vars_for_pred(px, ctx).size() != 1)
    {
        fail("model_vars(int) mismatch");
    }
    auto pr = make_pred(s, curlee::parser::PredName{.name = "result"});
    if (cd::model_vars_for_pred(pr, ctx).size() != 1)
    {
        fail("model_vars(result-int) mismatch");
    }
    curlee::verification::LoweringContext none(v.solver_.context());
    auto pi = make_pred(s, curlee::parser::PredInt{.lexeme = "1"});
    if (!cd::model_vars_for_pred(pi, none).empty())
    {
        fail("model_vars(empty) should be empty");
    }
    auto unk = make_pred(s, curlee::parser::PredName{.name = "zz"});
    if (!cd::model_vars_for_pred(unk, none).empty())
    {
        fail("model_vars(unknown) should be empty");
    }
}

static void check_checker_internal_case_028()
{
    namespace cd = curlee::verification::checker_detail;
    const curlee::source::Span s{.start = 0, .end = 1};
    auto cur = make_pred(s, curlee::parser::PredBool{.value = true});
    for (int i = 0; i < 64; ++i)
    {
        cur = make_pred(s, curlee::parser::PredGroup{
                                .inner = make_pred_ptr(std::move(cur))});
    }
    const std::string rendered = cd::pred_to_string(cur);
    if (rendered.size() != 64 * 2 + 4)
    {
        fail("pred_to_string(depth) size mismatch");
    }
    std::unordered_set<std::string_view> names;
    cd::collect_pred_names(cur, names);
    if (!names.empty())
    {
        fail("collect(depth) should be empty");
    }
}

static void run_checker_internal_case_group_6(
    curlee::verification::Verifier& v)
{
    check_checker_internal_case_023();
    check_checker_internal_case_024();
    check_checker_internal_case_025();
    check_checker_internal_case_029();
    check_checker_internal_case_026();
    check_checker_internal_case_027(v);
    check_checker_internal_case_028();
}
