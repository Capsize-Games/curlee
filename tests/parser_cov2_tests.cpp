// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <variant>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

using TokenVec = std::vector<curlee::lexer::Token>;

// Lex `src` (the tokens view into it) or fail the test naming `what`.
static TokenVec lex_ok(const std::string& src, const char* what)
{
    auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<TokenVec>(lexed))
    {
        fail(std::string("lex failed on ") + what);
    }
    return std::get<TokenVec>(std::move(lexed));
}

// Lex and parse `src` (the AST views into it) or fail naming `what`.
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

// True when parsing `src` fails with a diagnostic containing `needle`.
static bool parse_fails_with(const std::string& src,
                             const std::string& needle)
{
    const TokenVec toks = lex_ok(src, "the program under test");
    const auto parsed = curlee::parser::parse(toks);
    const auto* diags =
        std::get_if<std::vector<curlee::diag::Diagnostic>>(&parsed);
    if (diags == nullptr)
    {
        return false;
    }
    for (const auto& d : *diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

// Scalar const widths, chains, and rejections: U8/U16/U32 take the
// width-max arms, a Bool const chains through another Bool const, an
// Int const folds in both contracts and bodies, and out-of-range,
// unsupported-width, and duplicate declarations fail precisely.
static void check_const_scalar_ranges_p1()
{
    const std::string src = "const A: U8 = 7;\n"
                            "const B: U16 = 7;\n"
                            "const C: U32 = 7;\n"
                            "const D: Bool = true;\n"
                            "const E: Bool = D;\n"
                            "const N: Int = 3;\n"
                            "fn f(n: Int) -> Int [ requires N > 0; ] {\n"
                            "  return N;\n"
                            "}\n"
                            "fn g() -> Bool [ requires E; ] {\n"
                            "  return D;\n"
                            "}\n"
                            "fn main() -> Unit {\n"
                            "}\n";
    const auto prog = parse_ok(src, "scalar const ranges and chains");
    const auto& req = std::get<curlee::parser::PredBinary>(
        prog.functions[0].requires_clauses[0].node);
    const auto* folded = std::get_if<curlee::parser::PredInt>(
        &req.lhs->node);
    if (folded == nullptr || folded->lexeme != "3")
    {
        fail("expected the Int const to fold to PredInt \"3\"");
    }
    if (!parse_fails_with("const A: U8 = 256;\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "const value 256 does not fit U8 (max 255)"))
    {
        fail("expected an over-range U8 const to fail");
    }
    if (!parse_fails_with("const A: U64 = 1;\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "const scalars support Int, Bool, U8, "
                           "U16 and U32 only, not 'U64'"))
    {
        fail("expected a U64 const to fail");
    }
    if (!parse_fails_with("const F: Bool = NOPE;\n"
                           "fn main() -> Bool {\n"
                           "  return false;\n"
                           "}\n",
                           "const Bool value must be 'true', 'false'"))
    {
        fail("expected an unknown Bool const value to fail");
    }
}

static void check_const_scalar_ranges_p2()
{
    if (!parse_fails_with("const N: Int = 1;\n"
                           "const G: Bool = N;\n"
                           "fn main() -> Bool {\n"
                           "  return false;\n"
                           "}\n",
                           "const Bool value must be 'true', 'false'"))
    {
        fail("expected an Int-valued Bool const to fail");
    }
    if (!parse_fails_with("const A: Int = 1;\n"
                           "const A: Int = 2;\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "duplicate const 'A'"))
    {
        fail("expected a duplicate const to fail");
    }
}

// A `const` colliding with a `--define` name is rejected naming both,
// and a `--define` name folds inside a contract predicate.
static void check_define_const_interactions_p1()
{
    {
        const std::string src = "const N: Int = 1;\n"
                                "fn main() -> Unit {\n"
                                "}\n";
        const TokenVec toks = lex_ok(src, "const colliding with a define");
        const std::vector<curlee::parser::BuildDefine> defines = {
            curlee::parser::BuildDefine{.name = "N", .value = 4}};
        const auto parsed = curlee::parser::parse(toks, defines);
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&parsed);
        bool found = false;
        if (diags != nullptr)
        {
            for (const auto& d : *diags)
            {
                if (d.message.find("collides with a --define") !=
                    std::string::npos)
                {
                    found = true;
                }
            }
        }
        if (!found)
        {
            fail("expected a const/define collision to fail");
        }
    }
}

static void check_define_const_interactions_p2()
{
    {
        const std::string src = "fn f() -> Int [ requires W > 0; ] {\n"
                                "  return 1;\n"
                                "}\n"
                                "fn main() -> Unit {\n"
                                "}\n";
        const TokenVec toks = lex_ok(src, "define in a contract");
        const std::vector<curlee::parser::BuildDefine> defines = {
            curlee::parser::BuildDefine{.name = "W", .value = 4}};
        const auto parsed = curlee::parser::parse(toks, defines);
        const auto* prog =
            std::get_if<curlee::parser::Program>(&parsed);
        if (prog == nullptr)
        {
            fail("expected a contract define to parse");
        }
        const auto& req = std::get<curlee::parser::PredBinary>(
            prog->functions[0].requires_clauses[0].node);
        const auto* folded = std::get_if<curlee::parser::PredInt>(
            &req.lhs->node);
        if (folded == nullptr || folded->lexeme != "4")
        {
            fail("expected the define to fold to PredInt \"4\"");
        }
    }
}

// Imported constants seed folding (an Int used as an array length), and
// declared scalar consts are reported back through the exported
// out-parameter, including a heap-length name.
static void check_imported_exported_constants()
{
    const std::string src = "const N: Int = 3;\n"
                            "const ThisIsALongConstName: Int = 5;\n"
                            "static a: [U8; IMP] = [0; IMP];\n"
                            "static b: [U8; N] = [0; N];\n"
                            "fn main() -> Unit {\n"
                            "}\n";
    const TokenVec toks = lex_ok(src, "imported and exported constants");
    const std::vector<curlee::parser::ImportedConstant> imported = {
        curlee::parser::ImportedConstant{.name = "IMP", .value = 7}};
    std::vector<curlee::parser::ImportedConstant> exported;
    const auto parsed =
        curlee::parser::parse(toks, {}, imported, &exported);
    const auto* prog = std::get_if<curlee::parser::Program>(&parsed);
    if (prog == nullptr)
    {
        fail("expected imported constants to parse");
    }
    if (exported.size() != 2 || exported[0].name != "N" ||
        exported[1].name != "ThisIsALongConstName")
    {
        fail("expected both scalar consts to be exported");
    }
    if (curlee::parser::dump(*prog).find("[U8; 7]") == std::string::npos)
    {
        fail("expected the imported constant to fold the length to 7");
    }
}

// Ingest errors: a non-string path, ingest on an extern or scalar
// static, ingest in a `let` statement, an invariant on a scalar, and a
// bad invariant predicate. Names that merely mention `ingest` parse.
static void check_ingest_gaps_p1()
{
    if (!parse_fails_with("static a: [U8; 2] = ingest(123);\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "ingest path must be a string literal"))
    {
        fail("expected a non-string ingest path to fail");
    }
    if (!parse_fails_with("extern static a: [U8; 2] = ingest(\"a.bin\");\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "ingest is only allowed as a module-level static "
                           "array initializer"))
    {
        fail("expected ingest on an extern static to fail");
    }
    if (!parse_fails_with("static s: Int = ingest(\"a.bin\");\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "ingest is only allowed as a module-level static "
                           "array initializer"))
    {
        fail("expected ingest on a scalar static to fail");
    }
    if (!parse_fails_with("static x: Int = 1 invariant x > 0;\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "an invariant can only be declared on an array "
                           "static"))
    {
        fail("expected a scalar static invariant to fail");
    }
    if (!parse_fails_with("fn f() -> Unit {\n"
                           "  let x: Int = ingest(\"a.bin\");\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "ingest is only allowed as a module-level static "
                           "array initializer"))
    {
        fail("expected ingest in a let statement to fail");
    }
}

static void check_ingest_gaps_p2()
{
    if (!parse_fails_with("fn f() -> Unit {\n"
                           "  let x: Int = ingest(123);\n"
                           "}\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "ingest path must be a string literal"))
    {
        fail("expected a non-string let ingest path to fail");
    }
    if (!parse_fails_with("static a: [U8; 2] = [0; 2] invariant ;\n"
                           "fn main() -> Unit {\n"
                           "}\n",
                           "expected predicate"))
    {
        fail("expected an empty static invariant to fail");
    }
    (void)parse_ok("static x: Int = ingest;\n"
                   "static s: Int = x;\n"
                   "fn main() -> Unit {\n"
                   "}\n",
                   "ingest as a plain name");
    (void)parse_ok("fn main() -> Unit {\n"
                   "}\n"
                   "extern static s: Int = 1;\n",
                   "extern static after a function");
}

int main()
{
    check_const_scalar_ranges_p1();
    check_const_scalar_ranges_p2();
    check_define_const_interactions_p1();
    check_define_const_interactions_p2();
    check_imported_exported_constants();
    check_ingest_gaps_p1();
    check_ingest_gaps_p2();
    std::cout << "parser_cov2_tests: all passed\n";
    return 0;
}
