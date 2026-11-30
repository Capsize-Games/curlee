// SPDX-License-Identifier: Apache-2.0
// Coverage round 6c: include/curlee/parser/ast_walk.h production-walker
// residuals. The gate counts one function per (walker, node-type)
// instantiation; the 32 missed instantiations are the BoxNewExpr,
// PtrOfExpr, PtrReadExpr, PtrAddrExpr and RuntimePhysWriteExpr arms of six
// production walkers that never saw those shapes in earlier suites:
//
//   type_check.cpp Checker::check_typestate_uses (collect + check lambdas)
//   type_check.cpp Checker::count_param_uses_in_expr (collect + count lambdas)
//   type_check.cpp Checker::flow_walk_expr (walk lambda)
//   type_check_capability_helpers.h type_check_detail::flow_collect_names
//   verification/checker.cpp Verifier::collect_mut_ref_arrays (BoxNew only)
//   verification/checker.cpp Verifier::equiv_body_issue (RuntimePhysWrite,
//     covered next to its forged twins in checker_cov3b_tests.cpp)
//
// None of these arms is intercepted: for_each_subexpr dispatches every
// visited node to its subexprs_of overload unconditionally (ast_walk.h),
// and the get_if guards inside the visit bodies run after dispatch. Each
// arm below is therefore driven with a program that routes its shape
// through the corresponding walker.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

#include "verification_checker_test_support.h"

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

using Diags = std::vector<curlee::diag::Diagnostic>;

static curlee::types::TypeCheckResult run_tc(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
        fail("lex failed");
    using Toks = std::vector<curlee::lexer::Token>;
    const auto toks = std::get<Toks>(lexed);
    const auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<Diags>(parsed))
        fail("parse failed");
    using Prog = curlee::parser::Program;
    return curlee::types::type_check(std::get<Prog>(parsed));
}

// One clean check routes all five residual shapes through all four
// type-checker production walkers:
//
// * check_typestate_uses (collect + check): the close(fl) transition leaves
//   env.moved non-empty, so every later statement expression is walked,
//   including the unsafe block (UnsafeStmt arm) and the loop body.
// * count_param_uses_in_expr (collect + count): the @linear parameter makes
//   check_function_linear walk the whole body, unsafe blocks included.
// * flow_walk_expr: the `state` declaration enables the flow pass over the
//   whole body.
// * flow_collect_names: the while loop walks its body statements, which is
//   the only caller of that walker, so the shapes also appear in the loop.
static void check_production_walkers_cover_all_shapes_cov6c()
{
    const std::string src =
        "state File { Open, Closed }\n"
        "\n"
        "extern fn open() -> File<Open>;\n"
        "extern fn close(f: File<Open>) -> File<Closed>;\n"
        "extern fn sink(t: @linear Int) -> Unit;\n"
        "extern fn use_int(v: Int) -> Unit;\n"
        "\n"
        "fn walker_shapes(pm: cap phys.mem, t: @linear Int, fb_addr: Int, c: Bool, n: Int) -> Int {\n"
        "  let fl: File<Open> = open();\n"
        "  let cl: File<Closed> = close(fl);\n"
        "  let b: Box<[Int]> = box_new::<Int>(2, 0);\n"
        "  box_free(b);\n"
        "  let q: [Int; 2] = [0; 2];\n"
        "  unsafe {\n"
        "    let p: Ptr<Int> = ptr_of(q);\n"
        "    let v: Int = ptr_read(p);\n"
        "    let a: Int = ptr_addr(p);\n"
        "    use_int(v);\n"
        "    use_int(a);\n"
        "    phys_write_u32(fb_addr + 1, 7);\n"
        "  }\n"
        "  while (c) {\n"
        "    let b2: Box<[Int]> = box_new::<Int>(1, 1);\n"
        "    box_free(b2);\n"
        "    unsafe {\n"
        "      let p2: Ptr<Int> = ptr_of(q);\n"
        "      let v2: Int = ptr_read(p2);\n"
        "      let a2: Int = ptr_addr(p2);\n"
        "      use_int(v2 + a2 + n);\n"
        "      phys_write_u32(fb_addr + 2, 8);\n"
        "    }\n"
        "  }\n"
        "  sink(t);\n"
        "  return 0;\n"
        "}\n"
        "\n"
        "fn main() -> Int { return 0; }\n";
    const auto res = run_tc(src);
    if (std::holds_alternative<Diags>(res))
    {
        for (const auto& d : std::get<Diags>(res))
            std::cerr << "  diag: " << d.message << "\n";
        fail("expected ok for production walker shapes");
    }
}

// A box allocation inside branch bodies routes BoxNewExpr through
// Verifier::collect_mut_ref_arrays: straight-line lets never reach that
// walker (it runs from the loop/branch assigned-name collection), so only
// a branch-nested box meets it. The per-branch frees keep ownership clean,
// so the program verifies.
static void check_branch_box_collect_cov6c()
{
    const std::string source =
        "fn branch_box(c: Bool) -> Int {\n"
        "  if (c) {\n"
        "    let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
        "    box_free(b);\n"
        "  } else {\n"
        "    let b2: Box<[Int]> = box_new::<Int>(2, 5);\n"
        "    box_free(b2);\n"
        "  }\n"
        "  return 0;\n"
        "}\n"
        "fn main() -> Int { return 0; }\n";
    const auto verified =
        checker_test_support::verify_program(source, "branch box collect");
    if (!std::holds_alternative<curlee::verification::Verified>(verified))
    {
        const auto& diags =
            std::get<std::vector<curlee::diag::Diagnostic>>(verified);
        for (const auto& d : diags)
            std::cerr << "  diag: " << d.message << "\n";
        fail("expected branch box program to verify");
    }
}

int main()
{
    check_production_walkers_cover_all_shapes_cov6c();
    check_branch_box_collect_cov6c();
    std::cout << "ast_walk_cov_tests: all passed\n";
    return 0;
}
