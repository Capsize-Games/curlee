// SPDX-License-Identifier: Apache-2.0
// Coverage for equiv bound-variable parsing (parser.cpp): every arm
// of the forall header, both outcomes each.
#include <cstdlib>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

using TokenVec = std::vector<curlee::lexer::Token>;

static TokenVec lex_ok(const std::string& src, const char* what)
{
    auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<TokenVec>(lexed))
    {
        fail(std::string("lex failed on ") + what);
    }
    return std::get<TokenVec>(std::move(lexed));
}

static curlee::parser::Program parse_ok(const std::string& src,
                                        const char* what)
{
    const TokenVec toks = lex_ok(src, what);
    auto parsed = curlee::parser::parse(toks);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed on ") + what);
    }
    return std::move(std::get<curlee::parser::Program>(parsed));
}

static bool parse_fails_with(const std::string& src, const char* needle)
{
    const TokenVec toks = lex_ok(src, "equiv negative");
    const auto parsed = curlee::parser::parse(toks);
    const auto* diags =
        std::get_if<std::vector<curlee::diag::Diagnostic>>(&parsed);
    if (diags == nullptr)
    {
        return false;
    }
    for (const auto& diag : *diags)
    {
        if (diag.message.find(needle) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

// A non-forall identifier where the header starts is rejected.
static void check_bare_name_rejected()
{
    if (!parse_fails_with("equiv a == b foo;\n", "expected 'forall'"))
    {
        fail("expected a bare name to demand 'forall'");
    }
}

// A colon must be followed by a type; garbage fails the annotation.
static void check_bad_type_rejected()
{
    if (!parse_fails_with("equiv a == b forall v: ;\n",
                          "expected type name"))
    {
        fail("expected a bad annotation to fail");
    }
}

// Several typed variables parse, each keeping its annotation.
static void check_typed_vars_parse()
{
    // The returned Program borrows its views from the source text, so the
    // source must outlive every use of the Program (issue #393).
    const std::string src = "equiv a == b forall v: Int, w: Bool;\n";
    const auto prog = parse_ok(src, "typed vars");
    if (prog.equivs.size() != 1)
    {
        fail("expected one equiv declaration");
    }
    const auto& bound = prog.equivs[0].bound_vars;
    if (bound.size() != 2 || bound[0].name != "v" ||
        bound[1].name != "w")
    {
        fail("expected bound variables v and w");
    }
    if (!bound[0].type.has_value() || !bound[1].type.has_value())
    {
        fail("expected both variables to carry a type");
    }
}

// One typed variable parses with its annotation attached.
static void check_single_typed_var()
{
    const std::string src = "equiv a == b forall v: Int;\n";
    const auto prog = parse_ok(src, "typed var");
    const auto& bound = prog.equivs[0].bound_vars;
    if (bound.size() != 1 || bound[0].name != "v")
    {
        fail("expected one bound variable v");
    }
    if (!bound[0].type.has_value() ||
        bound[0].type->name != "Int")
    {
        fail("expected v to be annotated with Int");
    }
}

// A forall-free declaration parses for nullary functions.
static void check_nullary_parse()
{
    const std::string src = "equiv a == b;\n";
    const auto prog = parse_ok(src, "nullary");
    if (prog.equivs.size() != 1)
    {
        fail("expected one equiv declaration");
    }
    if (!prog.equivs[0].bound_vars.empty())
    {
        fail("expected no bound variables");
    }
}

// Several bare variables parse without annotations.
static void check_bare_vars_parse()
{
    const std::string src = "equiv a == b forall v, w;\n";
    const auto prog = parse_ok(src, "bare vars");
    const auto& bound = prog.equivs[0].bound_vars;
    if (bound.size() != 2 || bound[0].name != "v" ||
        bound[1].name != "w")
    {
        fail("expected bare bound variables v and w");
    }
    if (bound[0].type.has_value() || bound[1].type.has_value())
    {
        fail("expected bare variables to carry no type");
    }
}

int main()
{
    check_bare_name_rejected();
    check_bad_type_rejected();
    check_typed_vars_parse();
    check_single_typed_var();
    check_nullary_parse();
    check_bare_vars_parse();
    std::cout << "parser_equiv_cov_tests: all passed\n";
    return 0;
}
