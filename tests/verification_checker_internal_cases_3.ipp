// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
using curlee::lexer::TokenKind;

static void
check_checker_internal_case_009_part_01(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
}

static void
check_checker_internal_case_009_part_02(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
}

static void
check_checker_internal_case_009_part_03(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
    {
        curlee::verification::ArrayMeta meta;
        meta.elem_kind = curlee::types::TypeKind::Struct;
        meta.len = 2;
        v.array_meta_.insert_or_assign("struct_arr", meta);
        v.lower_ctx_.array_field_vars.insert_or_assign(
            "struct_arr", std::unordered_map<std::string_view, z3::expr>{});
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
}

static void
check_checker_internal_case_009_part_04(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
    {
        curlee::verification::ArrayMeta meta;
        meta.elem_kind = curlee::types::TypeKind::Int;
        meta.len = 2;
        auto bad =
            make_expr(s, curlee::parser::NameExpr{.name = "no_such_index"});
        auto r_bad = v.lower_checked_index(s, "plain_arr", bad, meta);
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r_bad))
        {
            fail("expected lower_checked_index(bad index) to error");
        }
        auto truthy = make_expr(s, curlee::parser::BoolExpr{.value = true});
        auto r_bool = v.lower_checked_index(s, "plain_arr", truthy, meta);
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
}

static void
check_checker_internal_case_009_part_05(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
    {
        auto bad_addr =
            make_expr(s, curlee::parser::PhysExpr{.element_kind = "U8",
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

        auto bad_kind =
            make_expr(s, curlee::parser::PhysExpr{.element_kind = "Bool",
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
}

static void
check_checker_internal_case_009_part_06(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
    {
        auto lhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"});
        auto rhs = make_expr(s, curlee::parser::IntExpr{.lexeme = "2"});
        auto tilde = make_expr(s, curlee::parser::BinaryExpr{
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
        auto mixed = make_expr(s, curlee::parser::BinaryExpr{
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
        auto frem = make_expr(s, curlee::parser::BinaryExpr{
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
static void check_checker_internal_case_009(curlee::verification::Verifier& v)
{
    {
        // Struct-array field resolution and checked-index helpers, covered
        // directly: the type checker rejects these shapes first.
        const curlee::source::Span s{.start = 0, .end = 1};

        // Unknown array.
        check_checker_internal_case_009_part_01(v, s);

        // Known array with a non-struct element.
        check_checker_internal_case_009_part_02(v, s);

        // Struct array with an unmodeled field.
        check_checker_internal_case_009_part_03(v, s);

        // Checked index: an unlowerable index propagates, and a non-Int
        // index is rejected.
        check_checker_internal_case_009_part_04(v, s);

        // PhysExpr second-line enforcement: the verifier does not trust
        // the AST's literal-only guarantee.
        check_checker_internal_case_009_part_05(v, s);

        // Binary lowering: an operator outside the implemented set and a
        // float/Int mix are both hard errors.
        check_checker_internal_case_009_part_06(v, s);
    }
}

static void check_checker_internal_case_010()
{
    {
        // pred_to_string: a multi-argument call joins with ", ".
        const curlee::source::Span s{.start = 0, .end = 1};
        curlee::parser::PredCall call;
        call.callee = "f";
        call.args.push_back(
            make_pred(s, curlee::parser::PredBool{.value = true}));
        call.args.push_back(
            make_pred(s, curlee::parser::PredBool{.value = false}));
        if (curlee::verification::pred_to_string(
                make_pred(s, std::move(call))) != "f(true, false)")
        {
            fail("pred_to_string(call) mismatch");
        }
    }
}

static curlee::parser::Expr
make_opaque_array_literal(const curlee::source::Span& span,
                          std::string_view var, bool as_list)
{
    curlee::parser::ArrayLiteralExpr literal;
    auto element = make_expr(span, curlee::parser::NameExpr{.name = var});
    if (as_list)
    {
        literal.is_list = true;
        literal.list_elements.push_back(std::move(element));
    }
    else
    {
        literal.value = make_expr_ptr(std::move(element));
    }
    return make_expr(span, std::move(literal));
}

static curlee::parser::Expr
make_port_array_literal(const curlee::source::Span& span, bool as_list)
{
    curlee::parser::PortIOExpr port;
    port.op = "port_inb";
    port.port =
        make_expr_ptr(make_expr(span, curlee::parser::IntExpr{.lexeme = "5"}));
    curlee::parser::ArrayLiteralExpr literal;
    auto element = make_expr(span, std::move(port));
    if (as_list)
    {
        literal.is_list = true;
        literal.list_elements.push_back(std::move(element));
    }
    else
    {
        literal.value = make_expr_ptr(std::move(element));
    }
    return make_expr(span, std::move(literal));
}

static curlee::parser::Expr
make_binary_over_name(const curlee::source::Span& span, std::string_view var)
{
    auto lhs = make_expr(span, curlee::parser::NameExpr{.name = var});
    auto rhs = make_expr(span, curlee::parser::IntExpr{.lexeme = "1"});
    return make_expr(span, curlee::parser::BinaryExpr{
                               .op = TokenKind::Plus,
                               .lhs = make_expr_ptr(std::move(lhs)),
                               .rhs = make_expr_ptr(std::move(rhs))});
}

static void
check_opaque_array_literal_walkers(curlee::verification::Verifier& v,
                                   const curlee::source::Span& span)
{
    if (!v.expr_is_opaque_read(make_opaque_array_literal(span, "ov", false)))
    {
        fail("expected opaque repeat literal to be opaque");
    }
    if (!v.expr_is_opaque_read(make_opaque_array_literal(span, "ov", true)))
    {
        fail("expected opaque list literal to be opaque");
    }
    if (v.expr_is_opaque_read(make_opaque_array_literal(span, "plain", false)))
    {
        fail("expected clean repeat literal to be transparent");
    }
    if (v.expr_is_opaque_read(make_opaque_array_literal(span, "plain", true)))
    {
        fail("expected clean list literal to be transparent");
    }
}

static void
check_port_and_global_array_literal_walkers(curlee::verification::Verifier& v,
                                            const curlee::source::Span& span)
{
    if (!v.expr_is_port_opaque_read(make_port_array_literal(span, false)))
    {
        fail("expected port repeat literal to be port-opaque");
    }
    if (!v.expr_is_port_opaque_read(make_port_array_literal(span, true)))
    {
        fail("expected port list literal to be port-opaque");
    }
    if (v.expr_is_port_opaque_read(
            make_opaque_array_literal(span, "plain", false)))
    {
        fail("expected clean literal to be port-transparent");
    }
    if (!v.expr_is_global_read(make_opaque_array_literal(span, "gv", false)))
    {
        fail("expected global repeat literal to be global-opaque");
    }
    if (!v.expr_is_global_read(make_opaque_array_literal(span, "gv", true)))
    {
        fail("expected global list literal to be global-opaque");
    }
    if (v.expr_is_global_read(make_opaque_array_literal(span, "plain", false)))
    {
        fail("expected clean literal to be global-transparent");
    }
}

static void check_binary_opaque_walkers(curlee::verification::Verifier& v,
                                        const curlee::source::Span& span)
{
    if (!v.expr_is_opaque_read(make_binary_over_name(span, "ov")))
    {
        fail("expected binary over opaque var to be opaque");
    }
    if (!v.expr_is_global_read(make_binary_over_name(span, "gv")))
    {
        fail("expected binary over global var to be global-opaque");
    }
}

static void check_checker_internal_case_011(curlee::verification::Verifier& v)
{
    // Array-literal opaque walkers exercise repeat/list arms directly.
    const curlee::source::Span span{.start = 0, .end = 1};
    v.opaque_read_vars_.insert("ov");
    v.opaque_global_vars_.insert("gv");
    check_opaque_array_literal_walkers(v, span);
    check_port_and_global_array_literal_walkers(v, span);
    check_binary_opaque_walkers(v, span);
}

static void check_checker_internal_case_012()
{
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
}

static void
run_checker_internal_case_group_3(curlee::verification::Verifier& v)
{
    check_checker_internal_case_009(v);
    check_checker_internal_case_010();
    check_checker_internal_case_011(v);
    check_checker_internal_case_012();
}
