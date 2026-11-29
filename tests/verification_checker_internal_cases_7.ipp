// SPDX-License-Identifier: Apache-2.0
// Capability confinement across units (issue #345 phase 3): the
// verifier re-validates that a caller holds every `cap` parameter
// the callee declares. The type checker enforces this structurally
// for well-typed programs, so these cases pin the verifier boundary
// directly: hand-built signatures bypass the front end the way a
// skipped check would, and the verifier must still fail closed. A
// full well-typed program closes the loop through run().
static curlee::parser::TypeName cap_typename(
    const curlee::source::Span& span, std::string_view cap)
{
    curlee::parser::TypeName t;
    t.span = span;
    t.is_capability = true;
    t.name = cap;
    return t;
}

static curlee::parser::Function::Param cap_fn_param(
    const curlee::source::Span& span, std::string_view name,
    std::string_view cap)
{
    curlee::parser::Function::Param p;
    p.span = span;
    p.name = name;
    p.type = cap_typename(span, cap);
    p.refinement = std::nullopt;
    return p;
}

static curlee::parser::Function::Param int_fn_param(
    const curlee::source::Span& span, std::string_view name)
{
    curlee::parser::Function::Param p;
    p.span = span;
    p.name = name;
    p.type = curlee::parser::TypeName{.span = span, .name = "Int"};
    p.refinement = std::nullopt;
    return p;
}

// Registers `name(n: Int, c: cap io.stdout) -> Unit` with the
// verifier's signature table, keeping capability identity in
// param_cap_names the way collect_param_types does. The declaration
// outlives the direct check_call below (same scope), so the stored
// decl pointer stays valid for the diagnostic under test.
static void register_mixed_cap_sink(
    curlee::verification::Verifier& v,
    curlee::parser::Function& decl, std::string_view name,
    const curlee::source::Span& span)
{
    decl.name = name;
    decl.return_type =
        curlee::parser::TypeName{.span = span, .name = "Unit"};
    decl.params.push_back(int_fn_param(span, "n"));
    decl.params.push_back(cap_fn_param(span, "c", "io.stdout"));
    curlee::verification::FunctionSig sig;
    sig.decl = &decl;
    sig.params = {curlee::types::TypeKind::Int,
                  curlee::types::TypeKind::Unit};
    sig.param_cap_names = {"", "io.stdout"};
    sig.result = curlee::types::TypeKind::Unit;
    v.functions_.insert_or_assign(std::string(name), sig);
}

static curlee::parser::CallExpr cap_sink_call(
    const curlee::source::Span& span, std::string_view callee)
{
    curlee::parser::CallExpr call;
    call.callee = make_expr_ptr(
        make_expr(span, curlee::parser::NameExpr{.name = callee}));
    call.args.push_back(
        make_expr(span, curlee::parser::IntExpr{.lexeme = "1"}));
    call.args.push_back(
        make_expr(span, curlee::parser::IntExpr{.lexeme = "2"}));
    return call;
}

static void expect_transfer_diag(
    const std::vector<curlee::diag::Diagnostic>& diags,
    std::size_t before, const char* what)
{
    if (diags.size() != before + 1)
    {
        fail(what);
    }
    if (diags.back().message.find(
            "transfers capability 'io.stdout'") == std::string::npos)
    {
        fail(what);
    }
}

static void check_checker_internal_case_030(
    curlee::verification::Verifier& v)
{
    // A caller holding `cap io.stdout` passes the callee's declared
    // authority through: no confinement diagnostic. The empty first
    // entry (the plain Int parameter) is skipped, not matched.
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::Function sink_decl;
    register_mixed_cap_sink(v, sink_decl, "sink30", s);
    curlee::parser::Function caller_decl;
    caller_decl.name = "main30";
    caller_decl.return_type =
        curlee::parser::TypeName{.span = s, .name = "Unit"};
    caller_decl.params.push_back(cap_fn_param(s, "p", "io.stdout"));
    curlee::verification::FunctionSig caller_sig;
    caller_sig.decl = &caller_decl;
    v.current_function_ = caller_sig;
    auto call = cap_sink_call(s, "sink30");
    const auto before = v.diags_.size();
    v.check_call(call);
    v.current_function_.reset();
    if (v.diags_.size() != before)
    {
        fail("expected no diagnostic for a held capability transfer");
    }
}

static void check_checker_internal_case_031(
    curlee::verification::Verifier& v)
{
    // A caller with only a plain Int parameter holds no authority:
    // the transfer fails closed with the confinement diagnostic.
    // The non-capability parameter also covers the mismatch arm of
    // the held check.
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::Function sink_decl;
    register_mixed_cap_sink(v, sink_decl, "sink31", s);
    curlee::parser::Function caller_decl;
    caller_decl.name = "main31";
    caller_decl.return_type =
        curlee::parser::TypeName{.span = s, .name = "Unit"};
    caller_decl.params.push_back(int_fn_param(s, "x"));
    curlee::verification::FunctionSig caller_sig;
    caller_sig.decl = &caller_decl;
    v.current_function_ = caller_sig;
    auto call = cap_sink_call(s, "sink31");
    const auto before = v.diags_.size();
    v.check_call(call);
    v.current_function_.reset();
    expect_transfer_diag(v.diags_, before,
                         "expected one diagnostic for unheld transfer");
    if (v.diags_.back().message.find("'main31'") == std::string::npos)
    {
        fail("unheld transfer diagnostic names the wrong caller");
    }
}

static void check_checker_internal_case_032(
    curlee::verification::Verifier& v)
{
    // Holding a different capability is still not holding the one
    // the callee declares: the name comparison fails closed too.
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::Function sink_decl;
    register_mixed_cap_sink(v, sink_decl, "sink32", s);
    curlee::parser::Function caller_decl;
    caller_decl.name = "main32";
    caller_decl.return_type =
        curlee::parser::TypeName{.span = s, .name = "Unit"};
    caller_decl.params.push_back(cap_fn_param(s, "t", "io.tty"));
    curlee::verification::FunctionSig caller_sig;
    caller_sig.decl = &caller_decl;
    v.current_function_ = caller_sig;
    auto call = cap_sink_call(s, "sink32");
    const auto before = v.diags_.size();
    v.check_call(call);
    v.current_function_.reset();
    expect_transfer_diag(v.diags_, before,
                         "expected one diagnostic for mismatched cap");
}

static void check_checker_internal_case_033(
    curlee::verification::Verifier& v)
{
    // With no enclosing function the verifier has no caller context
    // to check against, so the transfer check stays silent instead
    // of guessing.
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::Function sink_decl;
    register_mixed_cap_sink(v, sink_decl, "sink33", s);
    v.current_function_.reset();
    auto call = cap_sink_call(s, "sink33");
    const auto before = v.diags_.size();
    v.check_call(call);
    if (v.diags_.size() != before)
    {
        fail("expected no diagnostic without caller context");
    }
}

static void check_checker_internal_case_034(
    curlee::verification::Verifier& v)
{
    // A caller entry without a declaration likewise carries no
    // parameters to check, so the transfer check stays silent.
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::Function sink_decl;
    register_mixed_cap_sink(v, sink_decl, "sink34", s);
    curlee::verification::FunctionSig caller_sig;
    caller_sig.decl = nullptr;
    v.current_function_ = caller_sig;
    auto call = cap_sink_call(s, "sink34");
    const auto before = v.diags_.size();
    v.check_call(call);
    v.current_function_.reset();
    if (v.diags_.size() != before)
    {
        fail("expected no diagnostic without caller declaration");
    }
}

static void check_checker_internal_case_035()
{
    // End to end: a well-typed program whose caller holds the
    // declared capability verifies cleanly, so the new boundary
    // check admits the legal shape it is meant to protect.
    const std::string src =
        "fn sink35(n: Int, c: cap io.stdout) -> Unit { return; }\n"
        "fn main(p: cap io.stdout) -> Unit { sink35(1, p); return; }\n";
    const auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("lex failed");
    }
    const auto parsed = curlee::parser::parse(
        std::get<std::vector<curlee::lexer::Token>>(lexed));
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
    {
        fail("parse failed");
    }
    const auto& program = std::get<curlee::parser::Program>(parsed);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            typed))
    {
        fail("expected type checking to succeed for held transfer");
    }
    const auto& type_info =
        std::get<curlee::types::TypeInfo>(typed);
    curlee::verification::Verifier fresh(type_info);
    const auto result = fresh.run(program, true);
    if (!std::holds_alternative<curlee::verification::Verified>(result))
    {
        fail("expected held capability transfer to verify");
    }
}

static void run_checker_internal_case_group_7(
    curlee::verification::Verifier& v)
{
    check_checker_internal_case_030(v);
    check_checker_internal_case_031(v);
    check_checker_internal_case_032(v);
    check_checker_internal_case_033(v);
    check_checker_internal_case_034(v);
    check_checker_internal_case_035();
}
