// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
using curlee::lexer::TokenKind;

static void
check_checker_internal_case_013_part_01(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
}

static void
check_checker_internal_case_013_part_02(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
    {
        curlee::parser::TypeName name;
        name.span = s;
        name.name = "Nope";
        if (v.supported_type(name).has_value())
        {
            fail("expected unknown type to be unsupported");
        }
    }
}

static void
check_checker_internal_case_013_part_03(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
}

static void
check_checker_internal_case_013_part_04(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
}

static void
check_checker_internal_case_013_part_05(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                parsed))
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
}

static void
check_checker_internal_case_013_part_06(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
}

static void
check_checker_internal_case_013_part_07(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
}

static void
check_checker_internal_case_013_part_08(curlee::verification::Verifier& v,
                                        const curlee::source::Span& s)
{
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
static void check_checker_internal_case_013(curlee::verification::Verifier& v)
{
    {
        // Signature helpers: cover the defense-in-depth rejection arms
        // the type checker normally screens first.
        const curlee::source::Span s{.start = 0, .end = 1};

        // A non-reference array type name is not a signature type.
        check_checker_internal_case_013_part_01(v, s);

        // An unknown type name is rejected.
        check_checker_internal_case_013_part_02(v, s);

        // Array and capability annotations are not scalar struct fields.
        check_checker_internal_case_013_part_03(v, s);

        // Binding fields of an unknown struct silently does nothing.
        check_checker_internal_case_013_part_04(v, s);

        // Struct field kind queries fail for unknown structs and fields.
        check_checker_internal_case_013_part_05(v, s);

        // Ghost registration rejects an unsupported parameter type. The
        // surface suite pins the same rejection end to end; this unit test
        // pins the registrar arm directly.
        check_checker_internal_case_013_part_06(v, s);

        // Parameter collection rejects a malformed by-reference array.
        check_checker_internal_case_013_part_07(v, s);

        // By-reference array info rejects non-element, missing-length,
        // and zero-length shapes.
        check_checker_internal_case_013_part_08(v, s);
    }
}

static void check_checker_internal_case_014(curlee::verification::Verifier& v)
{
    {
        // resolve_struct_array_field_access propagates a field failure.
        const curlee::source::Span s{.start = 0, .end = 1};
        auto idx = make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        auto r =
            v.resolve_struct_array_field_access(s, "struct_arr", idx, "y");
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
}

static void check_checker_internal_case_015(curlee::verification::Verifier& v)
{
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
        if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                parsed))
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
        auto bad =
            make_expr(s, curlee::parser::NameExpr{.name = "no_such_index"});
        auto r = v.resolve_struct_array_field_access(s, "sarr", bad, "x");
        if (!std::holds_alternative<curlee::diag::Diagnostic>(r))
        {
            fail("expected resolve(bad index) to error");
        }
        if (std::get<curlee::diag::Diagnostic>(r).message.find(
                "unknown name 'no_such_index'") == std::string::npos)
        {
            fail("resolve(bad index) wrong diagnostic");
        }
    }
}

static void check_checker_internal_case_016(curlee::verification::Verifier& v)
{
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
        if (v.lower_ctx_.array_vars.contains("sa") ||
            v.array_meta_.contains("sa"))
        {
            fail("expected no array binding for unsupported element let");
        }
    }
}

static void check_checker_internal_case_017(curlee::verification::Verifier& v)
{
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
                "array length must be a positive integer literal") ==
            std::string::npos)
        {
            fail("zero-length array let wrong diagnostic");
        }
    }
}

static void
run_checker_internal_case_group_4(curlee::verification::Verifier& v)
{
    check_checker_internal_case_013(v);
    check_checker_internal_case_014(v);
    check_checker_internal_case_015(v);
    check_checker_internal_case_016(v);
    check_checker_internal_case_017(v);
}
