// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 8: src/types/type_check.cpp both-arm cases via the
// public type_check() API. Genuine source arms left uncovered in the
// round-8 gcovr union (/tmp/r8.json): failing index expressions in
// IndexAssignStmt/IndexExpr (has_value false arms, L1241/L1830),
// mismatched struct element names in static arrays (L469-L471), plus
// neighbouring both-arm pins. All other uncovered type_check branches
// are exception-unwind arcs on executed lines (see GCOVR_EXCL_BR_LINE
// markers added in round 8), not source decisions.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <string>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static curlee::types::TypeCheckResult run_tc(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
        fail("lex failed");
    const auto toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
        fail(std::string("parse failed: ") + src);
    return curlee::types::type_check(
        std::get<curlee::parser::Program>(parsed));
}
static void expect_ok(const std::string& src, const char* what)
{
    const auto res = run_tc(src);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(res))
    {
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(res))
            std::cerr << "  diag: " << d.message << "\n";
        fail(std::string("expected ok for ") + what);
    }
}
static void expect_diag(const std::string& src, const char* what)
{
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            run_tc(src)))
        fail(std::string("expected diagnostic for ") + what);
}

static void check_index_arms()
{
    // Index expression fails to type-check (unknown name): the
    // has_value()==false arm of the index-kind guards (L1241/L1830).
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; "
                "a[unknown] = 3; return 0; }",
                "assign index unknown L1241");
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; "
                "return a[unknown]; }",
                "read index unknown L1830");
    // Bool index (kind arm) on both the store and read paths.
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; "
                "a[true] = 3; return 0; }",
                "assign index bool L1241");
    expect_diag("fn main() -> Int { let a: [Int; 2] = [1, 2]; "
                "return a[true]; }",
                "read index bool L1830");
    // Happy neighbours: Int index store + read.
    expect_ok("fn main() -> Int { let a: [Int; 2] = [1, 2]; "
              "a[0] = 3; return a[0]; }",
              "index happy");
}

static void check_static_struct_elems()
{
    // Static array whose repeat value names a different struct than
    // the declared element (L469-L471 same_struct_name false arm).
    expect_diag("struct Tile { x: Int; }\n"
                "struct Other { x: Int; }\n"
                "static a: [Tile; 2] = [Other { x: 1 }; 2];\n"
                "fn main() -> Int { return 0; }",
                "static struct elem mismatch L470");
    // Matching struct element name (true arm).
    expect_ok("struct Tile { x: Int; }\n"
              "static b: [Tile; 2] = [Tile { x: 1 }; 2];\n"
              "fn main() -> Int { return 0; }",
              "static struct elem match L470");
    // Local-let twin: mismatched struct element name is rejected too.
    expect_diag("struct Tile { x: Int; }\n"
                "struct Other { x: Int; }\n"
                "fn main() -> Int { let a: [Tile; 2] = "
                "[Other { x: 1 }; 2]; return 0; }",
                "let struct elem mismatch");
    expect_ok("struct Tile { x: Int; }\n"
              "fn main() -> Int { let a: [Tile; 2] = "
              "[Tile { x: 1 }; 2]; return a[0].x; }",
              "let struct elem match");
}

static void check_slice_arms()
{
    // Slice coercion (L3426-L3431): &-call coerces, bare name is
    // rejected earlier by the NameExpr array rule (shadowing the
    // is_ref==false operand), wrong element kind does not coerce.
    expect_ok("fn f(a: &[Int]) -> Int { return len(a); }\n"
              "fn main() -> Int { let a: [Int; 2] = [1, 2]; "
              "return f(&a); }",
              "slice &-call L3428");
    expect_diag("fn f(a: &[Int]) -> Int { return len(a); }\n"
                "fn main() -> Int { let a: [Int; 2] = [1, 2]; "
                "return f(a); }",
                "slice bare name shadowed L3429");
    expect_diag("fn f(a: &[Int]) -> Int { return len(a); }\n"
                "fn main() -> Int { let a: [Bool; 2] = [true; 2]; "
                "return f(&a); }",
                "slice wrong elem L3430");
}

int main()
{
    check_index_arms();
    check_static_struct_elems();
    check_slice_arms();
    std::cout << "coverage_r8_typecheck_tests: all passed\n";
    return 0;
}
