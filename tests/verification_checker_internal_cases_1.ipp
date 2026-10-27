// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
using curlee::lexer::TokenKind;

static void check_checker_internal_case_001()
{
    {
        // checker_call_helpers.h: direct_call_name null/name/member/other.
        const curlee::source::Span s{.start = 0, .end = 1};
        namespace cd = curlee::verification::checker_detail;
        if (cd::direct_call_name(nullptr).has_value())
        {
            fail("expected direct_call_name(null) nullopt");
        }
        auto e_name =
            make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "f"}));
        if (cd::direct_call_name(e_name.get()) != std::string_view("f"))
        {
            fail("expected direct_call_name(NameExpr) == f");
        }
        curlee::parser::MemberExpr mem;
        mem.base =
            make_expr_ptr(make_expr(s, curlee::parser::NameExpr{.name = "m"}));
        mem.member = "method";
        auto e_mem = make_expr_ptr(make_expr(s, std::move(mem)));
        if (cd::direct_call_name(e_mem.get()) != std::string_view("method"))
        {
            fail("expected direct_call_name(MemberExpr) == method");
        }
        auto e_int = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "1"}));
        if (cd::direct_call_name(e_int.get()).has_value())
        {
            fail("expected direct_call_name(IntExpr) nullopt");
        }
    }
}

static void check_decimal_literal_shapes()
{
    using curlee::verification::checker_detail::is_plain_decimal_literal;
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
}

static void check_array_length_lexeme_shapes()
{
    using curlee::verification::checker_detail::parse_array_length_lexeme;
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
}

static void check_decimal_small_arithmetic()
{
    using curlee::verification::checker_detail::add_decimal_small;
    using curlee::verification::checker_detail::mul_decimal_small;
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

static void check_checker_internal_case_002()
{
    // checker_literals.h: empty/non-decimal guards, hex and bad lengths.
    check_decimal_literal_shapes();
    check_array_length_lexeme_shapes();
    check_decimal_small_arithmetic();
}

static void check_checker_internal_case_003()
{
    {
        // checker_numeric.h: U64 max string, widening bounds, list scan.
        using curlee::types::TypeKind;
        using curlee::verification::checker_detail::any_array_list_element;
        using curlee::verification::checker_detail::fits_unsigned_kind;
        using curlee::verification::checker_detail::unsigned_max_value_decimal;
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
        { return std::holds_alternative<curlee::parser::IntExpr>(e.node); };
        if (!any_array_list_element(list_node, is_int))
        {
            fail("expected the Int element to match");
        }
        const auto is_bool = [](const curlee::parser::Expr& e)
        { return std::holds_alternative<curlee::parser::BoolExpr>(e.node); };
        if (any_array_list_element(list_node, is_bool))
        {
            fail("expected no Bool element in the mixed list");
        }
    }
}

static curlee::parser::ArrayLiteralExpr
make_int_list(std::vector<curlee::parser::Expr> elements)
{
    curlee::parser::ArrayLiteralExpr list;
    list.is_list = true;
    list.list_elements = std::move(elements);
    return list;
}

static curlee::parser::Expr make_int_literal(curlee::source::Span span,
                                             const char* lexeme)
{
    return make_expr(span, curlee::parser::IntExpr{.lexeme = lexeme});
}

static curlee::parser::Expr make_negated_int_literal(curlee::source::Span span,
                                                     const char* lexeme)
{
    curlee::parser::UnaryExpr neg;
    neg.op = curlee::lexer::TokenKind::Minus;
    neg.rhs = make_expr_ptr(make_int_literal(span, lexeme));
    return make_expr(span, std::move(neg));
}

static curlee::parser::StaticVarDecl
make_const_array(curlee::source::Span span, const char* name, const char* len,
                 curlee::parser::ArrayLiteralExpr init)
{
    curlee::parser::StaticVarDecl decl;
    decl.span = span;
    decl.name = name;
    decl.type.span = span;
    decl.type.name = "Int";
    decl.type.array_len = std::string(len);
    decl.value.span = span;
    decl.value.id = 0;
    decl.value.node = std::move(init);
    decl.is_const = true;
    return decl;
}

static curlee::parser::StaticVarDecl
make_valid_const_array(curlee::source::Span span)
{
    std::vector<curlee::parser::Expr> elements;
    elements.push_back(make_int_literal(span, "1"));
    elements.push_back(make_negated_int_literal(span, "2"));
    elements.push_back(make_int_literal(span, "3"));
    return make_const_array(span, "a", "3",
                            make_int_list(std::move(elements)));
}

static curlee::parser::StaticVarDecl
make_nonliteral_const_array(curlee::source::Span span)
{
    std::vector<curlee::parser::Expr> elements;
    elements.push_back(make_int_literal(span, "1"));
    elements.push_back(make_expr(span, curlee::parser::NameExpr{.name = "x"}));
    return make_const_array(span, "b", "2",
                            make_int_list(std::move(elements)));
}

static curlee::parser::StaticVarDecl
make_negated_nonliteral_const_array(curlee::source::Span span)
{
    curlee::parser::UnaryExpr neg;
    neg.op = curlee::lexer::TokenKind::Minus;
    neg.rhs =
        make_expr_ptr(make_expr(span, curlee::parser::NameExpr{.name = "y"}));
    std::vector<curlee::parser::Expr> elements;
    elements.push_back(make_expr(span, std::move(neg)));
    return make_const_array(span, "c", "1",
                            make_int_list(std::move(elements)));
}

static curlee::parser::StaticVarDecl
make_invalid_lexeme_const_array(curlee::source::Span span)
{
    std::vector<curlee::parser::Expr> elements;
    elements.push_back(make_int_literal(span, "0xG1"));
    return make_const_array(span, "d", "1",
                            make_int_list(std::move(elements)));
}

static void check_checker_internal_case_004()
{
    // const_list_values decoder arms, via hand-built const statics that bypass
    // the type checker.
    const curlee::source::Span s{.start = 0, .end = 1};
    curlee::parser::Program prog;
    prog.statics.push_back(make_valid_const_array(s));
    prog.statics.push_back(make_nonliteral_const_array(s));
    prog.statics.push_back(make_negated_nonliteral_const_array(s));
    prog.statics.push_back(make_invalid_lexeme_const_array(s));

    curlee::parser::ArrayLiteralExpr repeat;
    repeat.value = make_expr_ptr(make_int_literal(s, "0"));
    prog.statics.push_back(make_const_array(s, "e", "3", std::move(repeat)));

    curlee::types::TypeInfo globals_info;
    curlee::verification::Verifier globals_verifier(globals_info);
    globals_verifier.collect_globals(prog);
}

static void check_checker_internal_case_005()
{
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
        curlee::parser::Expr grouped =
            make_expr(s, curlee::parser::GroupExpr{
                             .inner = make_expr_ptr(std::move(inner))});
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
}

static void check_checker_internal_case_006(curlee::verification::Verifier& v)
{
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
                    "expects an Int or floating-point operand") ==
                std::string::npos)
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
            if (val.kind != curlee::types::TypeKind::F64 ||
                !val.fterm.has_value())
            {
                fail("lower_float_conversion(f64(5)) did not produce an F64 "
                     "term");
            }
        }
    }
}

static void
run_checker_internal_case_group_1(curlee::verification::Verifier& v)
{
    check_checker_internal_case_001();
    check_checker_internal_case_002();
    check_checker_internal_case_003();
    check_checker_internal_case_004();
    check_checker_internal_case_005();
    check_checker_internal_case_006(v);
}
