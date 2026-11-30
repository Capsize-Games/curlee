// SPDX-License-Identifier: Apache-2.0
// Capability confinement, issue #345 phases 1-2: the isolation unit is
// a source module and authority crosses a unit boundary only through
// an explicit `cap` parameter or return type. Stored capabilities
// (struct fields, enum payloads, statics) would smuggle authority
// through a value whose type does not declare it, so the type checker
// rejects them here, before the verifier. Wrapping a carrier in
// another nominal does not launder it. Phase 2 adds the trust-unit
// edge: capabilities cannot cross an extern or ghost boundary either,
// so unchecked code can neither mint authority through a return nor
// receive it through a parameter. Malformed `cap` names never reach
// this pass; the parser rejects them at the use site.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

using namespace curlee;

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void expect_diag(const types::TypeCheckResult& res,
                        const std::string& substr)
{
    if (!std::holds_alternative<std::vector<diag::Diagnostic>>(res))
    {
        fail("expected diagnostics containing: " + substr);
    }
    const auto& diags = std::get<std::vector<diag::Diagnostic>>(res);
    for (const auto& d : diags)
    {
        if (d.message.find(substr) != std::string::npos)
        {
            return;
        }
    }
    fail("did not find diagnostic containing: " + substr);
}

static void expect_ok(const types::TypeCheckResult& res)
{
    if (std::holds_alternative<std::vector<diag::Diagnostic>>(res))
    {
        fail("expected type checking to succeed");
    }
}

static types::TypeCheckResult run_confine(const std::string& src)
{
    const auto lexed = lexer::lex(src);
    if (std::holds_alternative<diag::Diagnostic>(lexed))
    {
        fail("lex failed");
    }
    const auto parsed =
        parser::parse(std::get<std::vector<lexer::Token>>(lexed));
    if (std::holds_alternative<std::vector<diag::Diagnostic>>(parsed))
    {
        fail("parse failed");
    }
    return types::type_check(std::get<parser::Program>(parsed));
}

static void run_parse(const std::string& src, const std::string& substr)
{
    const auto lexed = lexer::lex(src);
    if (std::holds_alternative<diag::Diagnostic>(lexed))
    {
        fail("lex failed");
    }
    const auto parsed =
        parser::parse(std::get<std::vector<lexer::Token>>(lexed));
    if (!std::holds_alternative<std::vector<diag::Diagnostic>>(parsed))
    {
        fail("expected parse diagnostics containing: " + substr);
    }
    const auto& diags = std::get<std::vector<diag::Diagnostic>>(parsed);
    for (const auto& d : diags)
    {
        if (d.message.find(substr) != std::string::npos)
        {
            return;
        }
    }
    fail("did not find parse diagnostic containing: " + substr);
}

// Declared transfers stay legal: same-unit threading through an
// explicit `cap` parameter, and a declared `cap` return. Clean
// nesting stores no authority and stays legal too.
static void check_declared_transfers()
{
    expect_ok(run_confine(
        "fn use2(c: cap io.stdout) -> Unit { print(1); return; }\n"
        "fn main(p: cap io.stdout) -> Unit { use2(p); return; }\n"));
    expect_ok(run_confine(
        "fn fwd(c: cap io.stdout) -> cap io.stdout { return c; }\n"
        "fn main(p: cap io.stdout) -> Unit { print(1); return; }\n"));
    expect_ok(run_confine(
        "struct B { x: Int; }\n"
        "struct A { b: B; }\n"
        "fn main(a: A) -> Unit { return; }\n"));
    expect_ok(run_confine(
        "struct H { x: Int; }\n"
        "enum F { W(H); V; }\n"
        "fn main() -> Unit { return; }\n"));
}

static void check_struct_fields()
{
    expect_diag(
        run_confine("struct Handle { out: cap io.stdout; }\n"
                    "fn main(p: cap io.stdout) -> Unit { return; }\n"),
        "capability types cannot appear as struct fields");
    expect_diag(
        run_confine("struct Both { x: Int; out: cap io.stdout; }\n"
                    "fn main() -> Unit { return; }\n"),
        "capability types cannot appear as struct fields");
}

static void check_enum_payloads()
{
    expect_diag(
        run_confine("enum E { V(cap io.stdout); }\n"
                    "fn main() -> Unit { return; }\n"),
        "capability types cannot appear as enum variant payloads");
    expect_diag(
        run_confine("enum E { V(Nope); }\n"
                    "fn main() -> Unit { return; }\n"),
        "unknown type");
}

static void check_statics()
{
    expect_diag(
        run_confine("static log: cap io.stdout = 0;\n"
                    "fn main() -> Unit { return; }\n"),
        "capability types cannot appear as static variables");
}

static void check_wrappers()
{
    expect_diag(
        run_confine("struct Outer { h: Inner; }\n"
                    "struct Inner { out: cap io.stdout; }\n"
                    "fn main(p: cap io.stdout) -> Unit { return; }\n"),
        "capability types cannot appear as struct fields");
    expect_diag(
        run_confine("enum E { V(cap io.stdout); }\n"
                    "struct S { e: E; }\n"
                    "fn main() -> Unit { return; }\n"),
        "'E' carries a capability");
    expect_diag(
        run_confine("struct H { out: cap io.stdout; }\n"
                    "enum F { W(H); }\n"
                    "fn main() -> Unit { return; }\n"),
        "'H' carries a capability");
    expect_diag(
        run_confine("enum A { V(cap io.stdout); }\n"
                    "enum B { W(A); }\n"
                    "fn main() -> Unit { return; }\n"),
        "'A' carries a capability");
    expect_diag(
        run_confine("struct C { out: cap io.stdout; }\n"
                    "struct B { c: C; }\n"
                    "struct A { b: B; }\n"
                    "fn main() -> Unit { return; }\n"),
        "'B' carries a capability");
}

// Phase 2 (issue #345): an extern (native code) or ghost
// (verification-only) boundary is a different trust unit from the
// checked functions, so a `cap` on either side is rejected. Without
// this, `native_mint` below would let `main` exercise `io.stdout` it
// was never granted, and `native_sink` would hand held authority to
// unchecked code. Box owners keep their issue #351 diagnostic.
static void check_extern_ghost_boundary()
{
    expect_diag(
        run_confine("extern fn native_mint() -> cap io.stdout;\n"
                    "fn main() -> Unit { return; }\n"),
        "capability types cannot cross an extern or ghost function "
        "boundary");
    expect_diag(
        run_confine(
            "extern fn native_sink(c: cap io.stdout) -> Unit;\n"
            "fn main(p: cap io.stdout) -> Unit {\n"
            "  native_sink(p);\n"
            "  return;\n"
            "}\n"),
        "capability types cannot cross an extern or ghost function "
        "boundary");
    expect_diag(
        run_confine("ghost fn g(c: cap io.stdout) -> Int {\n"
                    "  return 1;\n"
                    "}\n"
                    "fn main(p: cap io.stdout) -> Int {\n"
                    "  return 1;\n"
                    "}\n"),
        "capability types cannot cross an extern or ghost function "
        "boundary");
    expect_diag(
        run_confine("ghost fn g(c: cap io.stdout) -> cap io.stdout {\n"
                    "  return c;\n"
                    "}\n"
                    "fn main(p: cap io.stdout) -> Int {\n"
                    "  return 1;\n"
                    "}\n"),
        "capability types cannot cross an extern or ghost function "
        "boundary");
    expect_diag(
        run_confine("extern fn ext(b: Box<[Int]>) -> Int;\n"
                    "fn main() -> Int { return 0; }\n"),
        "Box<[T]> cannot cross an extern or ghost function boundary");
    // A Box return mints an owner across the boundary too.
    expect_diag(
        run_confine("extern fn mint_box() -> Box<[Int]>;\n"
                    "fn main() -> Int { return 0; }\n"),
        "Box<[T]> cannot cross an extern or ghost function boundary");
    expect_diag(
        run_confine("ghost fn g() -> Box<[Int]> {\n"
                    "  return box_new::<Int>(2, 5);\n"
                    "}\n"
                    "fn main() -> Int { return 0; }\n"),
        "Box<[T]> cannot cross an extern or ghost function boundary");
    // Multi-parameter externs evaluate every argument for crossings.
    expect_diag(
        run_confine("extern fn ext2(x: Int, b: Box<[Int]>) -> Int;\n"
                    "fn main() -> Int { return 0; }\n"),
        "Box<[T]> cannot cross an extern or ghost function boundary");
    expect_diag(
        run_confine("extern fn cap2(x: Int, c: cap io.stdout) -> Unit;\n"
                    "fn main() -> Unit { return; }\n"),
        "capability types cannot cross an extern or ghost function "
        "boundary");
}

// Checked functions without capabilities still cross extern and ghost
// boundaries freely: the rule only stops authority, not calls.
static void check_plain_extern_ghost_ok()
{
    expect_ok(run_confine(
        "extern fn curlee_halt() -> Unit;\n"
        "fn main() -> Int { return 0; }\n"));
    expect_ok(run_confine(
        "ghost fn ok(i: Int) -> Bool { return i >= 0; }\n"
        "fn main() -> Int { return 0; }\n"));
}

static void check_malformed_names()
{
    run_parse("fn main(p: cap) -> Unit { return; }\n",
              "expected capability name after 'cap'");
    run_parse("fn main(p: cap io.) -> Unit { return; }\n",
              "expected identifier after '.' in capability name");
    run_parse("fn main(p: cap io .stdout) -> Unit { return; }\n",
              "whitespace is not allowed in qualified capability names");
}

// Loop-body statement coverage for the carrier collector: every
// statement shape that can appear directly in a loop body must be
// visited when the linearity check scans the loop. The state
// declaration turns the typestate/linearity walk on (it is skipped
// entirely otherwise), so the collector actually runs here.
static void check_loop_statement_coverage()
{
    expect_ok(run_confine(
        "state File { Open, Closed }\n"
        "fn f(n: Int) -> Int {\n"
        "  let i: Int = 0;\n"
        "  while (i < n) {\n"
        "    let x: Int = i;\n"
        "    {\n"
        "      i = x + 1;\n"
        "    }\n"
        "    if (i > 100) {\n"
        "      return i;\n"
        "    }\n"
        "    while (i > 1000) {\n"
        "      i = i - 1;\n"
        "    }\n"
        "    unsafe {\n"
        "      i = i + 0;\n"
        "    }\n"
        "    ghost let s = i;\n"
        "  }\n"
        "  return i;\n"
        "}\n"
        "fn main() -> Int {\n"
        "  return f(10);\n"
        "}\n"));
}

// The wrapper pass tolerates skipped declarations: a cross-kind name
// clash is rejected during declaration and left out of the checker
// maps, and the later wrapper walk skips the missing entry instead
// of assuming it is present.
static void check_skipped_declaration_tolerance()
{
    expect_diag(
        run_confine("state File { Open }\n"
                    "struct File { x: Int; }\n"
                    "fn main() -> Int {\n"
                    "  return 0;\n"
                    "}\n"),
        "duplicate type name 'File'");
    expect_diag(
        run_confine("struct E { x: Int; }\n"
                    "enum E { V; }\n"
                    "fn main() -> Int {\n"
                    "  return 0;\n"
                    "}\n"),
        "duplicate type name 'E'");
}

// A mismatch between a stateful and a plain type renders both sides
// in the detail message.
static void check_stateful_mismatch_detail()
{
    expect_diag(
        run_confine("state File { Open, Closed }\n"
                    "struct Plain { x: Int; }\n"
                    "fn main() -> Int {\n"
                    "  let p: Plain = Plain { x: 1 };\n"
                    "  let f: File<Open> = p;\n"
                    "  return 0;\n"
                    "}\n"),
        "expected File, got Plain");
    expect_diag(
        run_confine("state File { Open, Closed }\n"
                    "struct Plain { x: Int; }\n"
                    "extern fn open_raw() -> File<Closed>;\n"
                    "fn main() -> Int {\n"
                    "  let x: Plain = open_raw();\n"
                    "  return 0;\n"
                    "}\n"),
        "expected Plain, got File");
}

int main()
{
    check_declared_transfers();
    check_struct_fields();
    check_enum_payloads();
    check_statics();
    check_wrappers();
    check_extern_ghost_boundary();
    check_plain_extern_ghost_ok();
    check_malformed_names();
    check_loop_statement_coverage();
    check_skipped_declaration_tolerance();
    check_stateful_mismatch_detail();
    std::cout << "OK\n";
}
