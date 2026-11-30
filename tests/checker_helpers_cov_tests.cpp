// SPDX-License-Identifier: Apache-2.0
// Unit coverage for checker_call_helpers.h and checker_literals.h:
// every arm of each helper, both outcomes each.
#include <cstdlib>
#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include "../src/verification/checker_call_helpers.h"
#include "../src/verification/checker_diag.h"
#include "../src/verification/checker_literals.h"
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace detail = curlee::verification::checker_detail;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::parser::Expr int_expr(const char* lexeme)
{
    curlee::parser::Expr out;
    out.node = curlee::parser::IntExpr{lexeme};
    return out;
}

static curlee::parser::Expr member_expr(std::string_view member)
{
    curlee::parser::Expr base;
    base.node = curlee::parser::NameExpr{"obj"};
    curlee::parser::Expr out;
    out.node = curlee::parser::MemberExpr{
        .base = std::make_unique<curlee::parser::Expr>(std::move(base)),
        .member = member};
    return out;
}

static curlee::parser::Pred bool_pred()
{
    return curlee::parser::Pred{
        .span = curlee::source::Span{},
        .node = curlee::parser::PredBool{.value = true}};
}

// Every callee shape resolves (or cleanly declines to resolve).
static void check_direct_call_name()
{
    if (detail::direct_call_name(nullptr).has_value())
    {
        fail("expected null callee to decline");
    }
    curlee::parser::Expr name;
    name.node = curlee::parser::NameExpr{"run"};
    const auto plain = detail::direct_call_name(&name);
    if (!plain.has_value() || *plain != "run")
    {
        fail("expected a plain name to resolve");
    }
    auto member = member_expr("tick");
    const auto via_member = detail::direct_call_name(&member);
    if (!via_member.has_value() || *via_member != "tick")
    {
        fail("expected a member callee to resolve");
    }
    auto other = int_expr("7");
    if (detail::direct_call_name(&other).has_value())
    {
        fail("expected a non-callable callee to decline");
    }
}

static curlee::parser::Function::Param plain_param(
    std::string_view name)
{
    curlee::parser::Function::Param param;
    param.name = name;
    param.type.name = "Int";
    return param;
}

// Each contract kind reports, and the empty signature does not.
static void check_has_contracts()
{
    curlee::parser::Function empty;
    empty.name = "f";
    if (detail::has_signature_contracts(empty))
    {
        fail("expected an empty signature to be clean");
    }
    {
        curlee::parser::Function fn;
        fn.name = "f";
        fn.requires_clauses.push_back(bool_pred());
        if (!detail::has_signature_contracts(fn))
        {
            fail("expected requires to report");
        }
    }
    {
        curlee::parser::Function fn;
        fn.name = "f";
        fn.ensures.push_back(bool_pred());
        if (!detail::has_signature_contracts(fn))
        {
            fail("expected ensures to report");
        }
    }
    {
        curlee::parser::Function fn;
        fn.name = "f";
        curlee::parser::GhostLetStmt snap;
        snap.name = "g";
        snap.value = int_expr("0");
        fn.ghost_lets.push_back(std::move(snap));
        if (!detail::has_signature_contracts(fn))
        {
            fail("expected ghost lets to report");
        }
    }
    {
        curlee::parser::Function fn;
        fn.name = "f";
        fn.fuel_bound = bool_pred();
        if (!detail::has_signature_contracts(fn))
        {
            fail("expected a fuel bound to report");
        }
    }
    {
        curlee::parser::Function fn;
        fn.name = "f";
        fn.modifies = std::vector<curlee::parser::ModifiesEntry>{
            curlee::parser::ModifiesName{{}, "s"}};
        if (!detail::has_signature_contracts(fn))
        {
            fail("expected modifies to report");
        }
    }
    {
        curlee::parser::Function fn;
        fn.name = "f";
        fn.strict_overflow = true;
        if (!detail::has_signature_contracts(fn))
        {
            fail("expected strict overflow to report");
        }
    }
    {
        curlee::parser::Function fn;
        fn.name = "f";
        auto param = plain_param("x");
        param.refinement = bool_pred();
        fn.params.push_back(std::move(param));
        if (!detail::has_signature_contracts(fn))
        {
            fail("expected a refinement to report");
        }
    }
    {
        curlee::parser::Function fn;
        fn.name = "f";
        fn.params.push_back(plain_param("x"));
        if (detail::has_signature_contracts(fn))
        {
            fail("expected a plain param to stay clean");
        }
    }
}

// Rejection runs only when contracts are present.
static void check_reject_contracts()
{
    curlee::parser::Function empty;
    empty.name = "f";
    std::vector<curlee::diag::Diagnostic> none;
    detail::reject_unsupported_signature_contract(empty, none);
    if (!none.empty())
    {
        fail("expected no diagnostic for a clean signature");
    }
    curlee::parser::Function fn;
    fn.name = "f";
    fn.requires_clauses.push_back(bool_pred());
    std::vector<curlee::diag::Diagnostic> diags;
    detail::reject_unsupported_signature_contract(fn, diags);
    if (diags.size() != 1)
    {
        fail("expected one diagnostic for a contract");
    }
    if (diags[0].message.find("does not support contracts") ==
        std::string::npos)
    {
        fail("expected the contracts diagnostic text");
    }
}

// Phys-address classifier: empty, decimal, hex, markers, junk.
static void check_phys_literal()
{
    if (detail::is_phys_address_literal(""))
    {
        fail("expected empty to be rejected");
    }
    if (!detail::is_phys_address_literal("42"))
    {
        fail("expected a decimal literal");
    }
    if (!detail::is_phys_address_literal("0x1F"))
    {
        fail("expected a hex literal");
    }
    if (!detail::is_phys_address_literal("1_000"))
    {
        fail("expected underscores to be accepted");
    }
    if (!detail::is_phys_address_literal("0XAB"))
    {
        fail("expected an uppercase hex marker");
    }
    if (detail::is_phys_address_literal("12g"))
    {
        fail("expected junk to be rejected");
    }
}

// Decimal classifier and array-length parsing, valid and not.
static void check_decimal_and_length()
{
    if (detail::is_plain_decimal_literal(""))
    {
        fail("expected empty to be non-decimal");
    }
    if (!detail::is_plain_decimal_literal("123"))
    {
        fail("expected digits to be decimal");
    }
    if (detail::is_plain_decimal_literal("12a"))
    {
        fail("expected letters to be non-decimal");
    }
    if (detail::parse_array_length_lexeme("8") !=
        std::optional<std::uint64_t>{8})
    {
        fail("expected 8 to parse as 8");
    }
    if (detail::parse_array_length_lexeme("0x10") !=
        std::optional<std::uint64_t>{16})
    {
        fail("expected 0x10 to parse as 16");
    }
    if (detail::parse_array_length_lexeme("1_000") !=
        std::optional<std::uint64_t>{1000})
    {
        fail("expected 1_000 to parse as 1000");
    }
    for (const char* bad : {"", "_", "0", "abc", "0x", "12x"})
    {
        if (detail::parse_array_length_lexeme(bad).has_value())
        {
            fail(std::string("expected no length from '") + bad +
                 "'");
        }
    }
}

// Arbitrary-precision decimal helpers, with and without carry.
static void check_decimal_helpers()
{
    if (detail::mul_decimal_small("99", 16) != "1584")
    {
        fail("expected 99 * 16 to be 1584");
    }
    if (detail::mul_decimal_small("0", 2) != "0")
    {
        fail("expected 0 * 2 to be 0");
    }
    if (!detail::mul_decimal_small("", 2).empty())
    {
        fail("expected empty input to stay empty");
    }
    if (detail::add_decimal_small("99", 1) != "100")
    {
        fail("expected 99 + 1 to be 100");
    }
    if (detail::add_decimal_small("5", 3) != "8")
    {
        fail("expected 5 + 3 to be 8");
    }
    if (!detail::add_decimal_small("", 0).empty())
    {
        fail("expected empty input to stay empty");
    }
}

// Diag constructors: error severity, note severity, span passthrough.
static void check_diag_error_at()
{
    // Happy: span and message survive.
    curlee::source::Span span{3, 5};
    auto d = detail::error_at(span, "boom");
    if (d.severity != curlee::diag::Severity::Error)
    {
        fail("expected error_at to be Error severity");
    }
    if (d.message != "boom")
    {
        fail("expected error_at to keep the message");
    }
    if (!d.span.has_value() || d.span->start != 3 || d.span->end != 5)
    {
        fail("expected error_at to keep the span");
    }
    // Sad (empty message): still an Error, never dropped.
    auto empty = detail::error_at(span, "");
    if (empty.severity != curlee::diag::Severity::Error ||
        !empty.message.empty())
    {
        fail("expected an empty error message to stay an empty Error");
    }
    // Bad (default span + control characters): constructs without crash.
    curlee::source::Span nowhere{};
    auto bad = detail::error_at(nowhere, "a\nb\tc");
    if (bad.severity != curlee::diag::Severity::Error ||
        !bad.span.has_value())
    {
        fail("expected a hostile span/message to stay an Error");
    }
}

static void check_diag_note_at()
{
    // Happy: note severity with span and message.
    curlee::source::Span span{7, 9};
    auto d = detail::note_at(span, "assumed");
    if (d.severity != curlee::diag::Severity::Note)
    {
        fail("expected note_at to be Note severity");
    }
    if (d.message != "assumed")
    {
        fail("expected note_at to keep the message");
    }
    if (!d.span.has_value() || d.span->start != 7 || d.span->end != 9)
    {
        fail("expected note_at to keep the span");
    }
    // Sad (empty message): still a Note, never dropped.
    auto empty = detail::note_at(span, "");
    if (empty.severity != curlee::diag::Severity::Note ||
        !empty.message.empty())
    {
        fail("expected an empty note message to stay an empty Note");
    }
    // Bad (default span): constructs without crash.
    curlee::source::Span nowhere{};
    auto bad = detail::note_at(nowhere, "x");
    if (bad.severity != curlee::diag::Severity::Note ||
        !bad.span.has_value())
    {
        fail("expected a default span note to stay a Note");
    }
}

static void check_scope_exit()
{
    // Happy: runs exactly once on normal scope exit.
    int calls = 0;
    {
        detail::ScopeExit guard([&] { ++calls; });
        if (calls != 0)
        {
            fail("expected ScopeExit not to run before scope end");
        }
    }
    if (calls != 1)
    {
        fail("expected ScopeExit to run once on scope exit");
    }
    // Sad (exception unwind): still runs on the way out.
    int unwound = 0;
    try
    {
        detail::ScopeExit guard([&] { ++unwound; });
        throw std::runtime_error("boom");
    }
    catch (const std::runtime_error&)
    {
    }
    if (unwound != 1)
    {
        fail("expected ScopeExit to run during exception unwind");
    }
    // Bad (nested guards): inner runs before outer (LIFO destruction).
    std::vector<int> order;
    {
        detail::ScopeExit outer([&] { order.push_back(1); });
        detail::ScopeExit inner([&] { order.push_back(2); });
    }
    if (order.size() != 2 || order[0] != 2 || order[1] != 1)
    {
        fail("expected nested ScopeExit guards to run innermost first");
    }
}

int main()
{
    check_direct_call_name();
    check_has_contracts();
    check_reject_contracts();
    check_phys_literal();
    check_decimal_and_length();
    check_decimal_helpers();
    check_diag_error_at();
    check_diag_note_at();
    check_scope_exit();
    std::cout << "checker_helpers_cov_tests: all passed\n";
    return 0;
}
