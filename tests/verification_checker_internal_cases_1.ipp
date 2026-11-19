// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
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

static void check_checker_internal_case_007()
{
    // ingest_min_max decodes an ingested payload's exact min/max
    // (issue #312) through the private helper directly: a real payload
    // runs the loop (including two's-complement negatives), while every
    // non-ingest shape stays nullopt. Surface programs can never feed
    // the loop (a `const` ingest is rejected at resolve; a mutable
    // ingest decodes through ingest_exact_values first), so only a
    // hand-built literal reaches it.
    using curlee::verification::Verifier;
    const curlee::source::Span s{.start = 0, .end = 1};
    {
        curlee::parser::ArrayLiteralExpr lit;
        lit.is_ingest = true;
        lit.ingest_elements = {3u, 1u, 4u};
        const auto init = make_expr(s, std::move(lit));
        const auto bounds = Verifier::ingest_min_max(init);
        if (!bounds.has_value() || bounds->first != 1 || bounds->second != 4)
        {
            fail("expected ingest_min_max to decode {3, 1, 4} as [1, 4]");
        }
    }
    {
        // All-bits-set reinterprets as -1.
        curlee::parser::ArrayLiteralExpr lit;
        lit.is_ingest = true;
        lit.ingest_elements = {0xFFFFFFFFFFFFFFFFu};
        const auto init = make_expr(s, std::move(lit));
        const auto bounds = Verifier::ingest_min_max(init);
        if (!bounds.has_value() || bounds->first != -1 || bounds->second != -1)
        {
            fail("expected ingest_min_max to decode all-bits-set as -1");
        }
    }
    {
        // An empty payload stays nullopt.
        curlee::parser::ArrayLiteralExpr lit;
        lit.is_ingest = true;
        const auto init = make_expr(s, std::move(lit));
        if (Verifier::ingest_min_max(init).has_value())
        {
            fail("expected ingest_min_max(empty ingest) nullopt");
        }
    }
    {
        // A repeat fill is not ingested: nullopt without the loop.
        curlee::parser::ArrayLiteralExpr lit;
        lit.value = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        const auto init = make_expr(s, std::move(lit));
        if (Verifier::ingest_min_max(init).has_value())
        {
            fail("expected ingest_min_max(repeat) nullopt");
        }
    }
    {
        // A non-array initializer stays nullopt.
        const auto init =
            make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        if (Verifier::ingest_min_max(init).has_value())
        {
            fail("expected ingest_min_max(scalar) nullopt");
        }
    }
}

static void check_checker_internal_case_008()
{
    // Surface-unreachable retrack and state-table arms, driven directly
    // (issues #263, #312): the verifier only runs on programs that pass
    // type checking, so state-incompatible stores, unknown callees and
    // member callees never reach these paths from source.
    using curlee::verification::Verifier;
    const curlee::source::Span s{.start = 0, .end = 1};

    curlee::types::TypeInfo globals_info;
    Verifier v(globals_info);

    curlee::parser::StateDecl file_decl;
    file_decl.span = s;
    file_decl.name = "File";
    file_decl.states = {"Open", "Closed"};
    v.state_decls_.emplace("File", &file_decl);
    v.state_code_exprs_.emplace("Open", v.solver_.context().int_val(0));
    v.state_code_exprs_.emplace("Closed", v.solver_.context().int_val(1));

    auto file_type = [&](std::string_view st) {
        curlee::parser::TypeName t;
        t.span = s;
        t.name = "File";
        t.type_arg = st;
        t.state_args = {st};
        return t;
    };
    auto int_type = [&]() {
        curlee::parser::TypeName t;
        t.span = s;
        t.name = "Int";
        return t;
    };
    auto name_expr = [&](std::string_view name) {
        return make_expr(s, curlee::parser::NameExpr{.name = name});
    };
    auto name_pred = [&](std::string_view name) {
        return make_pred(s, curlee::parser::PredName{.name = name});
    };

    // state_of_typename: known, missing argument, unknown machine,
    // unknown state.
    {
        if (v.state_of_typename(file_type("Open")) != "Open")
        {
            fail("expected state_of_typename(File<Open>) == Open");
        }
        curlee::parser::TypeName bare;
        bare.span = s;
        bare.name = "File";
        if (!v.state_of_typename(bare).empty())
        {
            fail("expected state_of_typename(File) empty");
        }
        if (!v.state_of_typename(int_type()).empty())
        {
            fail("expected state_of_typename(Int) empty");
        }
        if (!v.state_of_typename(file_type("Bogus")).empty())
        {
            fail("expected state_of_typename(File<Bogus>) empty");
        }
    }

    // declared_state_of: arity, unknown machine, hit, miss.
    {
        curlee::parser::TypeName multi = file_type("Open");
        multi.state_args = {"Open", "Closed"};
        if (v.declared_state_of(multi).has_value())
        {
            fail("expected declared_state_of to reject two states");
        }
        curlee::parser::TypeName unknown;
        unknown.span = s;
        unknown.name = "Nope";
        unknown.state_args = {"Open"};
        if (v.declared_state_of(unknown).has_value())
        {
            fail("expected declared_state_of to reject unknown machines");
        }
        if (v.declared_state_of(file_type("Open")) != "Open")
        {
            fail("expected declared_state_of(File<Open>) == Open");
        }
        if (v.declared_state_of(file_type("Bogus")).has_value())
        {
            fail("expected declared_state_of(File<Bogus>) empty");
        }
    }

    // A stateful callee signature and a plain one for the call paths.
    curlee::parser::Function close_decl;
    close_decl.name = "close";
    close_decl.return_type = file_type("Closed");
    close_decl.params.push_back(curlee::parser::Function::Param{
        .span = s, .name = "f", .type = file_type("Open")});
    curlee::verification::FunctionSig close_sig;
    close_sig.decl = &close_decl;
    close_sig.params = {curlee::types::TypeKind::Struct};
    close_sig.result = curlee::types::TypeKind::Struct;
    v.functions_.emplace("close", close_sig);

    curlee::parser::Function plain_decl;
    plain_decl.name = "plain";
    plain_decl.return_type = int_type();
    plain_decl.params.push_back(curlee::parser::Function::Param{
        .span = s, .name = "x", .type = int_type()});
    curlee::verification::FunctionSig plain_sig;
    plain_sig.decl = &plain_decl;
    plain_sig.params = {curlee::types::TypeKind::Int};
    plain_sig.result = curlee::types::TypeKind::Int;
    v.functions_.emplace("plain", plain_sig);

    auto state_call = [&](std::string_view callee, std::string_view arg) {
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(name_expr(callee));
        call.args.push_back(name_expr(arg));
        return call;
    };

    // retrack_state_name_assignment: untracked target is left alone.
    {
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = name_expr("h");
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.contains("f"))
        {
            fail("expected untracked targets to stay untracked");
        }
    }
    // A name from an untracked source keeps the old state.
    {
        v.state_vars_.insert_or_assign("f", "Open");
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = name_expr("x");
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Open")
        {
            fail("expected an untracked source to keep the target state");
        }
    }
    // Self-assignment is a no-op.
    {
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = name_expr("f");
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Open")
        {
            fail("expected self-assignment to keep the state");
        }
    }
    // A tracked source transfers its state.
    {
        v.state_vars_.insert_or_assign("h", "Closed");
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = name_expr("h");
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Closed")
        {
            fail("expected a tracked source to transfer its state");
        }
        v.state_vars_.insert_or_assign("f", "Open");
        v.state_vars_.erase("h");
    }
    // A member callee is not a resolvable call: left alone.
    {
        curlee::parser::MemberExpr mem;
        mem.base = make_expr_ptr(name_expr("m"));
        mem.member = "close";
        curlee::parser::CallExpr call;
        call.callee = make_expr_ptr(make_expr(s, std::move(mem)));
        call.args.push_back(name_expr("f"));
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = make_expr(s, std::move(call));
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Open")
        {
            fail("expected a member callee to leave the target alone");
        }
    }
    // An unknown callee leaves the target alone.
    {
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = make_expr(s, state_call("nope", "f"));
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Open")
        {
            fail("expected an unknown callee to leave the target alone");
        }
    }
    // A seam entry without a declaration leaves the target alone.
    {
        curlee::verification::FunctionSig seam_sig;
        seam_sig.decl = nullptr;
        seam_sig.params = {curlee::types::TypeKind::Struct};
        seam_sig.result = curlee::types::TypeKind::Struct;
        v.functions_.emplace("seam", seam_sig);
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = make_expr(s, state_call("seam", "f"));
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Open")
        {
            fail("expected a declaration-less callee to leave the target alone");
        }
    }
    // A callee without a return type leaves the target alone.
    {
        curlee::parser::Function noreturn_decl;
        noreturn_decl.name = "noreturn";
        noreturn_decl.params.push_back(curlee::parser::Function::Param{
            .span = s, .name = "f", .type = file_type("Open")});
        curlee::verification::FunctionSig noreturn_sig;
        noreturn_sig.decl = &noreturn_decl;
        noreturn_sig.params = {curlee::types::TypeKind::Struct};
        noreturn_sig.result = curlee::types::TypeKind::Struct;
        v.functions_.emplace("noreturn", noreturn_sig);
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = make_expr(s, state_call("noreturn", "f"));
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Open")
        {
            fail("expected a return-less callee to leave the target alone");
        }
    }
    // A non-stateful result leaves the target alone.
    {
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = make_expr(s, state_call("plain", "f"));
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Open")
        {
            fail("expected a non-stateful result to leave the target alone");
        }
    }
    // A stateful result rebinds the target.
    {
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = make_expr(s, state_call("close", "f"));
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Closed")
        {
            fail("expected a stateful result to rebind the target");
        }
        v.state_vars_.insert_or_assign("f", "Open");
    }
    // A non-name, non-call right-hand side leaves the target alone.
    {
        curlee::parser::AssignStmt assign;
        assign.name = "f";
        assign.value = make_expr(s, curlee::parser::IntExpr{.lexeme = "0"});
        v.retrack_state_name_assignment(assign);
        if (v.state_vars_.at("f") != "Open")
        {
            fail("expected a literal to leave the tracked target alone");
        }
    }

    // call_result_state mirrors the assignment table.
    {
        if (v.call_result_state(state_call("close", "f")) != "Closed")
        {
            fail("expected call_result_state(close) == Closed");
        }
        if (!v.call_result_state(state_call("plain", "f")).empty())
        {
            fail("expected call_result_state(plain) empty");
        }
        if (!v.call_result_state(state_call("nope", "f")).empty())
        {
            fail("expected call_result_state(unknown) empty");
        }
        curlee::parser::CallExpr non_name;
        non_name.callee =
            make_expr_ptr(make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        if (!v.call_result_state(non_name).empty())
        {
            fail("expected call_result_state(non-name) empty");
        }
    }

    // state_call_target and match_state_predicate shapes.
    {
        if (v.state_call_target(name_pred("f")).has_value())
        {
            fail("expected state_call_target(non-call) empty");
        }
        curlee::parser::PredCall zero;
        zero.callee = "state";
        if (v.state_call_target(make_pred(s, std::move(zero))).has_value())
        {
            fail("expected state_call_target(state()) empty");
        }
        curlee::parser::PredCall one;
        one.callee = "state";
        one.args.push_back(name_pred("f"));
        if (v.state_call_target(make_pred(s, std::move(one))) != "f")
        {
            fail("expected state_call_target(state(f)) == f");
        }
        auto binary = [&](curlee::lexer::TokenKind op, curlee::parser::Pred lhs,
                           curlee::parser::Pred rhs) {
            curlee::parser::PredBinary bin;
            bin.op = op;
            bin.lhs = make_pred_ptr(std::move(lhs));
            bin.rhs = make_pred_ptr(std::move(rhs));
            return make_pred(s, std::move(bin));
        };
        using curlee::lexer::TokenKind;
        if (v.match_state_predicate(name_pred("x")).has_value())
        {
            fail("expected match_state_predicate(non-binary) empty");
        }
        curlee::parser::PredCall st;
        st.callee = "state";
        st.args.push_back(name_pred("f"));
        if (v.match_state_predicate(
                    binary(TokenKind::Less, make_pred(s, std::move(st)),
                           name_pred("Open")))
                .has_value())
        {
            fail("expected match_state_predicate(non-eq) empty");
        }
        // state(f) == Open discharges on the literal side.
        {
            curlee::parser::PredCall lhs;
            lhs.callee = "state";
            lhs.args.push_back(name_pred("f"));
            const auto sp = v.match_state_predicate(
                binary(TokenKind::EqualEqual, make_pred(s, std::move(lhs)),
                       name_pred("Open")));
            if (!sp.has_value() || sp->var != "f" || sp->state != "Open" ||
                sp->negated)
            {
                fail("expected state(f) == Open to discharge");
            }
        }
        // Open == state(f) discharges on the call side.
        {
            curlee::parser::PredCall rhs;
            rhs.callee = "state";
            rhs.args.push_back(name_pred("f"));
            const auto sp = v.match_state_predicate(
                binary(TokenKind::EqualEqual, name_pred("Open"),
                       make_pred(s, std::move(rhs))));
            if (!sp.has_value() || sp->var != "f" || sp->state != "Open" ||
                sp->negated)
            {
                fail("expected Open == state(f) to discharge");
            }
        }
        // state(f) != Open negates.
        {
            curlee::parser::PredCall lhs;
            lhs.callee = "state";
            lhs.args.push_back(name_pred("f"));
            const auto sp = v.match_state_predicate(
                binary(TokenKind::BangEqual, make_pred(s, std::move(lhs)),
                       name_pred("Open")));
            if (!sp.has_value() || !sp->negated)
            {
                fail("expected state(f) != Open to negate");
            }
        }
        // state(f) == state(g) is not a predicate: no literal side.
        {
            curlee::parser::PredCall lhs;
            lhs.callee = "state";
            lhs.args.push_back(name_pred("f"));
            curlee::parser::PredCall rhs;
            rhs.callee = "state";
            rhs.args.push_back(name_pred("g"));
            if (v.match_state_predicate(
                        binary(TokenKind::EqualEqual, make_pred(s, std::move(lhs)),
                               make_pred(s, std::move(rhs))))
                    .has_value())
            {
                fail("expected state(f) == state(g) to stay undischarged");
            }
        }
        // x == Open is not a predicate: no call side.
        {
            if (v.match_state_predicate(binary(TokenKind::EqualEqual,
                                               name_pred("x"), name_pred("Open")))
                    .has_value())
            {
                fail("expected x == Open to stay undischarged");
            }
        }
    }
}

static void check_checker_internal_case_009()
{
    // Milestone executor arms that surface programs cannot reach
    // (issues #264, #266): physical/port bodies need capabilities that
    // equivalence signatures reject, and several validator pre-checks
    // only trigger on hand-built programs that bypass type checking.
    using curlee::verification::Verifier;
    const curlee::source::Span s{.start = 0, .end = 1};

    curlee::types::TypeInfo globals_info;
    Verifier v(globals_info);

    auto int_fn = [&](std::string_view name, curlee::parser::Block body) {
        curlee::parser::Function f;
        f.name = name;
        f.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        f.body = std::move(body);
        return f;
    };
    auto ret = [&](curlee::parser::Expr value) {
        curlee::parser::Stmt stmt;
        stmt.span = s;
        stmt.node = curlee::parser::ReturnStmt{.value = std::move(value)};
        return stmt;
    };
    auto name_expr = [&](std::string_view name) {
        return make_expr(s, curlee::parser::NameExpr{.name = name});
    };

    // equiv_body_issue: a second violation in one body takes the
    // already-found early exit.
    {
        curlee::parser::CallExpr first;
        first.callee = make_expr_ptr(name_expr("g"));
        first.args.push_back(name_expr("x"));
        curlee::parser::CallExpr second;
        second.callee = make_expr_ptr(name_expr("h"));
        second.args.push_back(name_expr("x"));
        curlee::parser::Block body;
        body.span = s;
        curlee::parser::Stmt stmt;
        stmt.span = s;
        curlee::parser::BinaryExpr add;
        add.op = curlee::lexer::TokenKind::Plus;
        add.lhs = make_expr_ptr(make_expr(s, std::move(first)));
        add.rhs = make_expr_ptr(make_expr(s, std::move(second)));
        stmt.node = curlee::parser::ReturnStmt{
            .value = make_expr(s, std::move(add))};
        body.stmts.push_back(std::move(stmt));
        auto f = int_fn("twocalls", std::move(body));
        const auto issue = v.equiv_body_issue(f);
        if (!issue.has_value())
        {
            fail("expected two calls to fail the fragment");
        }
    }
    // equiv_body_issue: physical, port and runtime bodies are outside
    // the fragment even without any call.
    {
        auto body_with = [&](curlee::parser::Expr value) {
            curlee::parser::Block body;
            body.span = s;
            body.stmts.push_back(ret(std::move(value)));
            return body;
        };
        curlee::parser::PhysReadExpr phys;
        phys.base = make_expr_ptr(name_expr("p"));
        if (!v.equiv_body_issue(int_fn("phys", body_with(make_expr(
                                                   s, std::move(phys)))))
                 .has_value())
        {
            fail("expected a phys body to fail the fragment");
        }
        curlee::parser::PortIOExpr port;
        port.op = "port_inb";
        port.port = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "96"}));
        if (!v.equiv_body_issue(int_fn("port", body_with(make_expr(
                                                   s, std::move(port)))))
                 .has_value())
        {
            fail("expected a port body to fail the fragment");
        }
        curlee::parser::RuntimePhysReadExpr rpr;
        rpr.op = "phys_read_u8";
        rpr.addr = make_expr_ptr(
            make_expr(s, curlee::parser::IntExpr{.lexeme = "0"}));
        if (!v.equiv_body_issue(int_fn("rpr", body_with(make_expr(
                                                   s, std::move(rpr)))))
                 .has_value())
        {
            fail("expected a runtime-phys body to fail the fragment");
        }
        curlee::parser::AddrOfExpr addr;
        addr.target = make_expr_ptr(name_expr("q"));
        if (!v.equiv_body_issue(int_fn("addr", body_with(make_expr(
                                                   s, std::move(addr)))))
                 .has_value())
        {
            fail("expected an addr-of body to fail the fragment");
        }
    }
    // equiv_body_issue: reading module-level state is outside the
    // fragment (the global table drives the literal side).
    {
        v.globals_.emplace("c", curlee::verification::GlobalMeta{});
        curlee::parser::Block body;
        body.span = s;
        curlee::parser::BinaryExpr add;
        add.op = curlee::lexer::TokenKind::Plus;
        add.lhs = make_expr_ptr(name_expr("x"));
        add.rhs = make_expr_ptr(name_expr("c"));
        body.stmts.push_back(ret(make_expr(s, std::move(add))));
        auto f = int_fn("readsglobal", std::move(body));
        const auto issue = v.equiv_body_issue(f);
        if (!issue.has_value())
        {
            fail("expected a global read to fail the fragment");
        }
        v.globals_.clear();
    }
    // exec_equiv_side_block: a nested block fails closed without
    // diagnostics of its own.
    {
        curlee::verification::FunctionSig sig;
        sig.result = curlee::types::TypeKind::Int;
        curlee::parser::Block inner;
        inner.span = s;
        curlee::parser::BlockStmt block;
        block.block = std::make_unique<curlee::parser::Block>(std::move(inner));
        curlee::parser::Block body;
        body.span = s;
        curlee::parser::Stmt stmt;
        stmt.span = s;
        stmt.node = std::move(block);
        body.stmts.push_back(std::move(stmt));
        Verifier::EquivSide side;
        if (v.exec_equiv_side_block(body, sig, side))
        {
            fail("expected a nested block to fail execution");
        }
    }
    // exec_equiv_side_block: running off the end without a return
    // succeeds with no return value.
    {
        curlee::verification::FunctionSig sig;
        sig.result = curlee::types::TypeKind::Int;
        curlee::verification::FunctionSig saved;
        saved.result = curlee::types::TypeKind::Int;
        v.current_function_ = saved;
        curlee::parser::Block body;
        body.span = s;
        curlee::parser::Stmt stmt;
        stmt.span = s;
        stmt.node = curlee::parser::ExprStmt{
            .expr = make_expr(s, curlee::parser::IntExpr{.lexeme = "1"})};
        body.stmts.push_back(std::move(stmt));
        Verifier::EquivSide side;
        if (!v.exec_equiv_side_block(body, sig, side) || side.returned)
        {
            fail("expected fall-off-the-end to succeed without a return");
        }
        v.current_function_.reset();
    }
    // lower_equiv_guard: a bound-count mismatch fails before lowering.
    {
        curlee::parser::Function f;
        f.name = "g";
        f.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "x",
            .type = curlee::parser::TypeName{.span = s, .name = "Int"}});
        curlee::parser::EquivDecl e;
        e.lhs = "g";
        e.rhs = "g";
        e.guard = make_pred(s, curlee::parser::PredBool{.value = true});
        curlee::verification::FunctionSig sig;
        sig.result = curlee::types::TypeKind::Int;
        const auto issue = v.lower_equiv_guard(e, f, sig);
        if (!issue.has_value())
        {
            fail("expected a bound-count mismatch to fail the guard");
        }
    }
    // equiv_array_info_equal: every field participates.
    {
        using curlee::verification::ArrayRefInfo;
        using curlee::types::TypeKind;
        const ArrayRefInfo base{.elem_kind = TypeKind::Int,
                                .len = 4,
                                .is_slice = false,
                                .is_mut = false};
        if (!v.equiv_array_info_equal(base, base))
        {
            fail("expected identical array info to match");
        }
        if (!v.equiv_array_info_equal(std::nullopt, std::nullopt))
        {
            fail("expected empty array info to match");
        }
        if (v.equiv_array_info_equal(base, std::nullopt) ||
            v.equiv_array_info_equal(std::nullopt, base))
        {
            fail("expected half-empty array info to mismatch");
        }
        ArrayRefInfo other = base;
        other.elem_kind = TypeKind::Bool;
        if (v.equiv_array_info_equal(base, other))
        {
            fail("expected elem-kind mismatch to fail");
        }
        other = base;
        other.len = 8;
        if (v.equiv_array_info_equal(base, other))
        {
            fail("expected length mismatch to fail");
        }
        other = base;
        other.is_slice = true;
        if (v.equiv_array_info_equal(base, other))
        {
            fail("expected slice mismatch to fail");
        }
        other = base;
        other.is_mut = true;
        if (v.equiv_array_info_equal(base, other))
        {
            fail("expected mutability mismatch to fail");
        }
    }
    // check_equiv_decl: unknown sides and missing signatures fail
    // before any solving.
    {
        curlee::parser::Program prog;
        curlee::parser::EquivDecl e;
        e.lhs = "nope";
        e.rhs = "alsono";
        const auto before = v.diags_.size();
        v.check_equiv_decl(e, prog);
        if (v.diags_.size() != before + 1)
        {
            fail("expected an unknown-side equiv diagnostic");
        }
        v.diags_.clear();
        curlee::parser::Function Mast;
        Mast.name = "a";
        curlee::parser::Function Mb;
        Mb.name = "b";
        prog.functions.push_back(std::move(Mast));
        prog.functions.push_back(std::move(Mb));
        e.lhs = "a";
        e.rhs = "b";
        v.check_equiv_decl(e, prog);
        if (v.diags_.empty())
        {
            fail("expected a missing-signature equiv diagnostic");
        }
        v.diags_.clear();
    }
}

static curlee::parser::Program parse_internal_or_fail(const std::string& src,
                                                       const char* what)
{
    // The program borrows the source text: the caller must keep `src`
    // alive as long as the program is used (function-static storage
    // below).
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail(std::string("lex failed for ") + what);
    }
    // Tokens borrow the source too: keep them alive through parsing.
    const auto tokens =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed for ") + what);
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

static void check_checker_internal_case_011()
{
    // check_equiv_decl arms that need programs type checking cannot
    // produce (issues #264, #266): signature mismatches, a body error
    // the executor re-reports (deduplicated), and an unlowerable return.
    using curlee::verification::Verifier;
    const curlee::source::Span s{.start = 0, .end = 1};

    // An out-of-bounds store is re-reported by the executor, so the
    // declaration bails out after discarding the duplicate.
    {
        curlee::types::TypeInfo info;
        Verifier v(info);
        static const std::string oob_src =
            "fn a(x: &[Int; 4]) -> Int {\n"
            "  let q: [Int; 4] = [0; 4];\n"
            "  q[9] = 1;\n"
            "  return x[0];\n"
            "}\n"
            "fn b(x: &[Int; 4]) -> Int {\n"
            "  return x[0];\n"
            "}\n"
            "equiv a == b forall v;\n";
        auto prog = parse_internal_or_fail(oob_src, "oob equiv");
        const auto ghosts =
            curlee::verification::unfoldable_ghost_bodies(prog);
        for (const auto& f : prog.functions)
        {
            v.register_signature(f, ghosts);
        }
        v.contract_table_ = curlee::verification::build_milestone_contract_table(prog);
        // The store is genuinely diagnosable: the per-function check
        // flags it.
        v.check_function(prog.functions[0]);
        bool saw_oob = false;
        for (const auto& d : v.diags_)
        {
            if (d.message.find("array index out of bounds") != std::string::npos)
            {
                saw_oob = true;
            }
        }
        if (!saw_oob)
        {
            fail("expected check_function to flag the oob store");
        }
        v.diags_.clear();
        // The declaration run re-reports the same store through the
        // executor, recognizes the duplicate, and discards it: a clean
        // declaration despite the failing body.
        v.check_equiv_decl(prog.equivs[0], prog);
        if (!v.diags_.empty())
        {
            fail("expected dedup to discard the re-reported oob store");
        }
    }
    // Signature mismatches the parser accepts but the milestone
    // rejects: array length and mutability.
    {
        curlee::types::TypeInfo info;
        Verifier v(info);
        static const std::string mismatch_src =
            "fn a(x: &[Int; 4]) -> Int {\n"
            "  return x[0];\n"
            "}\n"
            "fn b(x: &[Int; 8]) -> Int {\n"
            "  return x[0];\n"
            "}\n"
            "equiv a == b forall v;\n";
        auto prog = parse_internal_or_fail(mismatch_src, "len-mismatched equiv");
        const auto ghosts =
            curlee::verification::unfoldable_ghost_bodies(prog);
        for (const auto& f : prog.functions)
        {
            v.register_signature(f, ghosts);
        }
        v.contract_table_ = curlee::verification::build_milestone_contract_table(prog);
        v.check_equiv_decl(prog.equivs[0], prog);
        if (v.diags_.empty())
        {
            fail("expected a length-mismatched equiv diagnostic");
        }
        v.diags_.clear();
    }
    // An unlowerable return fails the executor without diagnostics of
    // its own elsewhere.
    {
        curlee::types::TypeInfo info;
        Verifier v(info);
        curlee::parser::Function f;
        f.name = "u";
        f.return_type = curlee::parser::TypeName{.span = s, .name = "Int"};
        f.params.push_back(curlee::parser::Function::Param{
            .span = s,
            .name = "x",
            .type = curlee::parser::TypeName{.span = s, .name = "Int"}});
        curlee::parser::Block body;
        body.span = s;
        curlee::parser::Stmt stmt;
        stmt.span = s;
        stmt.node = curlee::parser::ReturnStmt{
            .value = make_expr(s, curlee::parser::NameExpr{.name = "nope"})};
        body.stmts.push_back(std::move(stmt));
        curlee::verification::FunctionSig sig;
        sig.decl = &f;
        sig.params = {curlee::types::TypeKind::Int};
        sig.result = curlee::types::TypeKind::Int;
        curlee::verification::Verifier::EquivSide side;
        if (v.exec_equiv_side_block(body, sig, side))
        {
            fail("expected an unlowerable return to fail execution");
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
    check_checker_internal_case_007();
    check_checker_internal_case_008();
    check_checker_internal_case_009();
    check_checker_internal_case_011();
}
