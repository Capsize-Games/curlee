// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/verification/predicate_lowering.h>
#include <curlee/verification/solver.h>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using curlee::lexer::TokenKind;
using curlee::parser::Pred;
using curlee::parser::PredBinary;
using curlee::parser::PredFloat;
using curlee::parser::PredInt;
using curlee::parser::PredName;
using curlee::source::Span;
using namespace curlee::verification;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static Pred make_int(std::string_view lexeme)
{
    return Pred{.span = Span{},
                .node = PredInt{.lexeme = std::string(lexeme)}};
}

static Pred make_name(std::string_view name)
{
    return Pred{.span = Span{}, .node = PredName{.name = name}};
}

static Pred make_binary(TokenKind op, Pred lhs, Pred rhs)
{
    PredBinary binary{.op = op,
                      .lhs = std::make_unique<Pred>(std::move(lhs)),
                      .rhs = std::make_unique<Pred>(std::move(rhs))};
    return Pred{.span = Span{}, .node = std::move(binary)};
}

static void check_mixed_float_operands()
{
    // Mixing Int and float operands in one arithmetic operation fails.
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    Pred float_lit{.span = Span{}, .node = PredFloat{.lexeme = "1.5"}};
    const auto mixed = lower_predicate(
        make_binary(TokenKind::Plus, make_int("1"), std::move(float_lit)),
        lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(mixed))
    {
        fail("expected Int + Float to be rejected as mixing");
    }
}

static void check_unsupported_float_operators()
{
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    // Float remainder and bitwise-and are not supported operators.
    Pred lhs{.span = Span{}, .node = PredFloat{.lexeme = "1.5"}};
    Pred rhs{.span = Span{}, .node = PredFloat{.lexeme = "0.5"}};
    const auto rem = lower_predicate(
        make_binary(TokenKind::Percent, std::move(lhs), std::move(rhs)),
        lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(rem))
    {
        fail("expected Float % to be rejected");
    }
    Pred and_lhs{.span = Span{}, .node = PredFloat{.lexeme = "1.5"}};
    Pred and_rhs{.span = Span{}, .node = PredFloat{.lexeme = "0.5"}};
    const auto bit_and = lower_predicate(
        make_binary(TokenKind::Amp, std::move(and_lhs), std::move(and_rhs)),
        lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(bit_and))
    {
        fail("expected Float & to be rejected");
    }
}

static void check_out_of_range_float_literal()
{
    Solver solver;
    LoweringContext lower_ctx(solver.context());
    Pred huge{.span = Span{}, .node = PredFloat{.lexeme = "1e999"}};
    const auto lowered = lower_predicate(std::move(huge), lower_ctx);
    if (!std::holds_alternative<curlee::diag::Diagnostic>(lowered))
    {
        fail("expected 1e999 to be rejected");
    }
}

static void check_malformed_float_lexemes()
{
    // This guard rejects lexemes the lexer cannot produce.
    Solver solver;
    auto& context = solver.context();
    for (const char* bad :
         {"", "e5", "1e", "1e+", "1eX", "1.2.3", "1x", ".", "-", "0x1p3"})
    {
        std::string error;
        const auto term = lower_float_literal(
            context, bad, curlee::types::TypeKind::F64, error);
        if (term.has_value())
        {
            fail(std::string("expected lower_float_literal('") + bad +
                 "') to fail");
        }
        if (error.find("invalid floating-point literal '") ==
            std::string::npos)
        {
            fail(std::string("wrong error for lower_float_literal('") + bad +
                 "')");
        }
    }
    // Well-formed lexemes lower, including underscores and exponents.
    for (const char* good : {"0.0", "1.5", "1__2.5", "1e3", "1E-3", "0.5"})
    {
        std::string error;
        const auto term = lower_float_literal(
            context, good, curlee::types::TypeKind::F64, error);
        if (!term.has_value())
        {
            fail(std::string("expected lower_float_literal('") + good +
                 "') to lower");
        }
    }
}

int check_added_predicate_lowering_cases()
{
    check_mixed_float_operands();
    check_unsupported_float_operators();
    check_out_of_range_float_literal();
    check_malformed_float_lexemes();
    std::cout << "OK\n";
    return 0;
}
