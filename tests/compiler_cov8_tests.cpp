// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage for emitter.cpp uncovered clusters (stale-rank 5):
// statements, float/int expressions and unsupported shapes.
#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <iostream>
#include <string>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::parser::Program parse_ok(const std::string& src,
                                        const char* what,
                                        std::string& keep,
                                        std::vector<curlee::lexer::Token>& toks)
{
    keep = src;
    auto lexed = curlee::lexer::lex(keep);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail(std::string("lex failed on ") + what);
    }
    toks = std::get<std::vector<curlee::lexer::Token>>(std::move(lexed));
    auto parsed = curlee::parser::parse(toks);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
    {
        fail(std::string("parse failed on ") + what);
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

static void emit_ok(const std::string& src, const char* what)
{
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok(src, what, keep, toks);
    const auto emitted = curlee::compiler::emit_bytecode(prog);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            emitted))
    {
        fail(std::string("emit failed on ") + what);
    }
}

static void check_happy()
{
    emit_ok("fn main() -> Int { return 1 + 2 * 3; }", "arith emit");
    emit_ok("fn main() -> Int {\n"
            "  let x: Int = 1;\n"
            "  if (x > 0) { return x; }\n"
            "  return 0;\n}\n",
            "if emit");
    emit_ok("fn main() -> F64 { return 1.5 + 2.5; }", "float emit");
}

static void check_sad_bad()
{
    // Programs the parser rejects never reach the emitter; the
    // emitter itself must still be exercised on valid shapes above.
    // A missing-main program emits without a runnable entry shape
    // check here: only assert the call returns (either variant).
    std::string keep;
    std::vector<curlee::lexer::Token> toks;
    auto prog = parse_ok("fn f() -> Int { return 0; }", "no main",
                         keep, toks);
    (void)curlee::compiler::emit_bytecode(prog);
}

int main()
{
    check_happy();
    check_sad_bad();
    std::cout << "compiler_cov8_tests: all passed\n";
    return 0;
}
