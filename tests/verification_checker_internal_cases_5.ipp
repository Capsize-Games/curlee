// SPDX-License-Identifier: Apache-2.0
using curlee::lexer::TokenKind;

static curlee::parser::StructLiteralExprField
make_struct_literal_field(const curlee::source::Span& span,
                          std::string_view name, curlee::parser::Expr value)
{
    curlee::parser::StructLiteralExprField field;
    field.span = span;
    field.name = name;
    field.value = make_expr_ptr(std::move(value));
    return field;
}

static void expect_struct_field_skipped(
    curlee::verification::Verifier& v, const curlee::parser::StructDecl& decl,
    const curlee::parser::StructLiteralExprField& field, const char* message)
{
    if (v.lower_struct_literal_field(decl, field).has_value())
    {
        fail(message);
    }
}

static void check_unknown_and_untracked_struct_fields(
    curlee::verification::Verifier& v,
    const curlee::parser::StructDecl& decl_s,
    const curlee::parser::StructDecl& decl_t, const curlee::source::Span& span)
{
    auto unknown = make_struct_literal_field(
        span, "zzz", make_expr(span, curlee::parser::IntExpr{.lexeme = "1"}));
    expect_struct_field_skipped(
        v, decl_s, unknown,
        "expected unknown struct literal field to be skipped");
    auto untracked = make_struct_literal_field(
        span, "w", make_expr(span, curlee::parser::IntExpr{.lexeme = "1"}));
    expect_struct_field_skipped(
        v, decl_t, untracked,
        "expected untracked struct literal field to be skipped");
}

static void check_missing_and_unlowerable_struct_fields(
    curlee::verification::Verifier& v,
    const curlee::parser::StructDecl& decl_s, const curlee::source::Span& span)
{
    auto missing = make_struct_literal_field(
        span, "x", make_expr(span, curlee::parser::IntExpr{.lexeme = "1"}));
    missing.value = nullptr;
    expect_struct_field_skipped(
        v, decl_s, missing,
        "expected valueless struct literal field to be skipped");
    auto unlowerable = make_struct_literal_field(
        span, "x",
        make_expr(span, curlee::parser::StringExpr{.lexeme = "\"x\""}));
    expect_struct_field_skipped(
        v, decl_s, unlowerable,
        "expected unlowerable struct literal field to be skipped");
}

static void
check_unknown_struct_literal_is_skipped(curlee::verification::Verifier& v)
{
    curlee::parser::StructLiteralExpr literal;
    literal.type_name = "Nope";
    if (v.lower_struct_literal_fields(literal, "Nope").has_value())
    {
        fail("expected unknown struct literal to be skipped");
    }
}

static void check_checker_internal_case_018(curlee::verification::Verifier& v)
{
    // The type checker rejects these shapes before verifier lowering.
    const curlee::source::Span span{.start = 0, .end = 1};
    const std::string src =
        "struct S2 { x: Int; }\nstruct T2 { w: String; }\n";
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
    check_unknown_and_untracked_struct_fields(v, *decl_s, *decl_t, span);
    check_missing_and_unlowerable_struct_fields(v, *decl_s, span);
    check_unknown_struct_literal_is_skipped(v);
}

static void check_checker_internal_case_019(curlee::verification::Verifier& v)
{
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
                   .port = make_expr_ptr(make_expr(
                       s, curlee::parser::IntExpr{.lexeme = "0x60"})),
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
}

static void check_checker_internal_case_020(curlee::verification::Verifier& v)
{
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
        const z3::expr before_term = v.lower_ctx_.array_vars.at("store_arr");
        curlee::parser::IndexAssignStmt st;
        st.name = "store_arr";
        st.index = make_expr(s, curlee::parser::BoolExpr{.value = true});
        st.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "5"});
        const auto before_diags = v.diags_.size();
        const auto before_facts = v.facts_.size();
        v.store_array_element(st, s, v.array_meta_.at("store_arr"),
                              v.lower_ctx_.array_vars.at("store_arr"));
        if (v.diags_.size() != before_diags)
        {
            fail("expected no diagnostic for non-Int index store");
        }
        if (v.facts_.size() != before_facts)
        {
            fail("expected no new facts for non-Int index store");
        }
        const z3::expr after_term = v.lower_ctx_.array_vars.at("store_arr");
        if (!Z3_is_eq_ast(before_term.ctx(), before_term, after_term))
        {
            fail("expected no array rebinding for non-Int index store");
        }
    }
}

static void check_checker_internal_case_021(curlee::verification::Verifier& v)
{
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
}

static void check_checker_internal_case_022(curlee::verification::Verifier& v)
{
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
}

static void check_checker_internal_case_036(curlee::verification::Verifier& v)
{
    // Regression (issue #393): collect_structs entries hold views into
    // the collected program, so collecting a second program after the
    // first one died must rebuild instead of comparing against stale
    // keys (heap-use-after-free on reuse).
    {
        const std::string src = "struct Stale { x: Int; }\n";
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
        v.collect_structs(std::get<curlee::parser::Program>(parsed));
        if (!v.struct_field_kind("Stale", "x").has_value())
        {
            fail("expected collected struct field to resolve");
        }
    }
    {
        const std::string src =
            "struct Stale { x: Int; }\nstruct Fresh { y: Bool; }\n";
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
        v.collect_structs(std::get<curlee::parser::Program>(parsed));
        if (!v.struct_field_kind("Fresh", "y").has_value())
        {
            fail("expected recollected struct field to resolve");
        }
        if (v.struct_field_kind("Fresh", "zzz").has_value())
        {
            fail("expected unknown field to stay unresolvable");
        }
    }
}

static void
run_checker_internal_case_group_5(curlee::verification::Verifier& v)
{
    check_checker_internal_case_018(v);
    check_checker_internal_case_019(v);
    check_checker_internal_case_020(v);
    check_checker_internal_case_021(v);
    check_checker_internal_case_022(v);
    check_checker_internal_case_036(v);
}

static void run_checker_internal_case_group_6(
    curlee::verification::Verifier& v);
static void run_checker_internal_case_group_7(
    curlee::verification::Verifier& v);

void run_checker_internal_added_cases(curlee::verification::Verifier& v)
{
    run_checker_internal_case_group_1(v);
    run_checker_internal_case_group_2(v);
    run_checker_internal_case_group_3(v);
    run_checker_internal_case_group_4(v);
    run_checker_internal_case_group_5(v);
    run_checker_internal_case_group_6(v);
    run_checker_internal_case_group_7(v);
}
