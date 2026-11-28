// SPDX-License-Identifier: Apache-2.0
// Struct scalar field projection in contracts (issue #349): `p.x` in
// `requires`/`ensures` for Int/Bool and widened unsigned (U8..U64) fields
// of struct-typed parameters, lets and `result`, lowered to one Z3 symbol
// per field like a scalar variable. Nested structs, enum payloads, arrays
// of structs, Float fields and struct-mutation framing stay outside the
// fragment and must fail closed with a diagnostic.
#include <cstdlib>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static std::variant<curlee::verification::Verified, std::vector<curlee::diag::Diagnostic>>
verify_program(std::string_view source, const std::string& what)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("expected lexing to succeed for " + what);
    }
    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(parsed))
    {
        fail("expected parsing to succeed for " + what);
    }
    auto program = std::get<curlee::parser::Program>(std::move(parsed));
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(typed);
        fail("expected type checking to succeed for " + what + ": " +
             (diags.empty() ? std::string("<none>") : diags.front().message));
    }
    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(program, type_info);
}

static void expect_verified(std::string_view source, const std::string& what)
{
    const auto result = verify_program(source, what);
    if (!std::holds_alternative<curlee::verification::Verified>(result))
    {
        const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(result);
        fail("expected verification to succeed for " + what + ": " +
             (diags.empty() ? std::string("<none>") : diags.front().message));
    }
}

static void expect_rejected(std::string_view source, const std::string& what,
                            std::string_view needle)
{
    const auto result = verify_program(source, what);
    if (std::holds_alternative<curlee::verification::Verified>(result))
    {
        fail("expected verification to fail for " + what);
    }
    const auto& diags = std::get<std::vector<curlee::diag::Diagnostic>>(result);
    for (const auto& d : diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail("expected diagnostic containing '" + std::string(needle) + "' for " + what +
         ", got: " + (diags.empty() ? std::string("<none>") : diags.front().message));
}

int main()
{
    // Happy: Int field contract proves in the body and discharges at call
    // sites (struct-typed let and struct literal arguments).
    expect_verified("struct P { x: Int; }\n"
                    "fn f(p: P) -> Int\n"
                    "  [ requires p.x > 0;\n"
                    "    ensures result == p.x + 1; ]\n"
                    "{ return p.x + 1; }\n"
                    "fn main() -> Int\n"
                    "  [ ensures result == 8; ]\n"
                    "{ let q: P = P{ x: 5 }; let a: Int = f(q);\n"
                    "  let b: Int = f(P{ x: 1 }); return a + b; }\n",
                    "Int field requires/ensures with let and literal call sites");

    // Happy: Bool field in requires/ensures.
    expect_verified("struct P { flag: Bool; n: Int; }\n"
                    "fn f(p: P) -> Int\n"
                    "  [ requires p.flag;\n"
                    "    ensures result == p.n; ]\n"
                    "{ return p.n; }\n"
                    "fn main() -> Int\n"
                    "  [ ensures result == 3; ]\n"
                    "{ let r: Int = f(P{ flag: true, n: 3 }); return r; }\n",
                    "Bool field requires/ensures");

    // Happy: a `where` refinement over scalar fields is assumed in the
    // body, exactly like a scalar parameter's refinement.
    expect_verified("struct P { x: Int; }\n"
                    "fn f(p: P where p.x > 0) -> Int\n"
                    "  [ ensures result > 0; ]\n"
                    "{ return p.x; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "field refinement assumed in body");

    // Happy: `result.x` for a struct return built from a literal.
    expect_verified("struct P { x: Int; }\n"
                    "fn make(v: Int) -> P\n"
                    "  [ ensures result.x == v + 1; ]\n"
                    "{ return P{ x: v + 1 }; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "result field ensures");

    // Happy: `old(p.x)` is the parameter's entry field value.
    expect_verified("struct P { x: Int; }\n"
                    "fn f(p: P) -> Int\n"
                    "  [ ensures result == old(p.x); ]\n"
                    "{ return p.x; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "old(field) of a parameter");

    // Happy: a callee's field ensures is inherited by the caller.
    expect_verified("struct P { x: Int; }\n"
                    "fn f(p: P) -> Int\n"
                    "  [ ensures result == p.x + 1; ]\n"
                    "{ return p.x + 1; }\n"
                    "fn main() -> Int\n"
                    "  [ ensures result == 6; ]\n"
                    "{ let q: P = P{ x: 5 }; let r: Int = f(q); return r; }\n",
                    "inherited field ensures at call site");

    // Sad: an ensures the body does not establish is a proof failure, not
    // a pass.
    expect_rejected("struct P { x: Int; }\n"
                    "fn f(p: P) -> Int\n"
                    "  [ ensures result == p.x + 1; ]\n"
                    "{ return p.x + 2; }\n"
                    "fn main() -> Int { return f(P{ x: 1 }); }\n",
                    "unproven field ensures", "ensures clause not satisfied");

    // Sad: a call site that violates the field requires is rejected.
    expect_rejected("struct P { x: Int; }\n"
                    "fn f(p: P) -> Int\n"
                    "  [ requires p.x > 0; ]\n"
                    "{ return p.x; }\n"
                    "fn main() -> Int { return f(P{ x: 0 }); }\n",
                    "call-site field requires unmet", "requires clause not satisfied");

    // Sad: an unproven `result.x` ensures is a proof failure.
    expect_rejected("struct P { x: Int; }\n"
                    "fn make(v: Int) -> P\n"
                    "  [ ensures result.x == v + 1; ]\n"
                    "{ return P{ x: v + 2 }; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "unproven result field ensures", "ensures clause not satisfied");

    // Bad: nested struct projection stays outside the fragment.
    expect_rejected("struct Inner { x: Int; }\n"
                    "struct Outer { inner: Inner; }\n"
                    "fn f(o: Outer) -> Int\n"
                    "  [ requires o.inner.x > 0; ]\n"
                    "{ return 1; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "nested struct field read in contract",
                    "struct field access in a predicate requires a plain name base");

    // Bad: a struct-typed field itself has no scalar solver term.
    expect_rejected("struct Inner { x: Int; }\n"
                    "struct Outer { inner: Inner; n: Int; }\n"
                    "fn f(o: Outer) -> Int\n"
                    "  [ requires o.inner == o.inner;\n"
                    "    ensures result == o.n; ]\n"
                    "{ return o.n; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "struct-typed field read in contract",
                    "unknown or unmodeled struct field 'inner'");

    // Bad: an array-of-structs element field cannot be read in a contract.
    expect_rejected("struct P { x: Int; }\n"
                    "static ps: [P; 2] = [P { x: 0 }; 2];\n"
                    "fn f() -> Int\n"
                    "  [ requires ps[0].x > 0; ]\n"
                    "{ return 0; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "array-of-structs field read in contract",
                    "struct field access in a predicate requires a plain name base");

    // Bad: an unsigned field has no contract term either: scalar unsigned
    // parameters are opaque in contracts (is_phys_element_kind), and a
    // struct field is lowered like a scalar variable, so it fails closed
    // the same way.
    expect_rejected("struct P { count: U8; }\n"
                    "fn f(p: P) -> Int\n"
                    "  [ requires p.count > 0; ]\n"
                    "{ return 1; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "unsigned field read in contract",
                    "unknown or unmodeled struct field 'count'");

    // Bad: a Float field has no scalar field term (the float carrier does
    // not extend to struct fields in this fragment).
    expect_rejected("struct P { v: F64; }\n"
                    "fn f(p: P) -> F64\n"
                    "  [ ensures result == p.v; ]\n"
                    "{ return p.v; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "Float field read in contract",
                    "unknown or unmodeled struct field 'v'");

    // Bad: an enum value is not a struct value; payloads stay unmodeled.
    expect_rejected("enum E { Some(Int); None; }\n"
                    "fn f(e: E) -> Int\n"
                    "  [ requires e.value > 0; ]\n"
                    "{ return 0; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "enum payload field read in contract", "is not a struct value here");

    // Bad: a `where` refinement that mentions the whole struct value has
    // no single solver term to refine.
    expect_rejected("struct P { x: Int; }\n"
                    "fn f(p: P where p == p) -> Int\n"
                    "{ return p.x; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "whole-struct refinement", "unknown predicate name 'p'");

    // Bad: `old(...)` of a local struct has no entry value to refer to;
    // it must not silently read the local's current fields.
    expect_rejected("struct P { x: Int; }\n"
                    "fn f() -> Int\n"
                    "  [ ensures result == old(q.x); ]\n"
                    "{ let q: P = P{ x: 1 }; q = P{ x: 2 }; return q.x; }\n"
                    "fn main() -> Int { return f(); }\n",
                    "old(field) of a reassigned local", "is not a struct value here");

    // Bad: a struct value the verifier cannot trace (a call result) keeps
    // its fields untracked, so a body field read fails closed.
    expect_rejected("struct P { x: Int; }\n"
                    "fn g() -> P { return P{ x: 1 }; }\n"
                    "fn f(p: P) -> Int\n"
                    "  [ ensures result == p.x; ]\n"
                    "{ let q: P = g(); return q.x; }\n"
                    "fn main() -> Int { return 0; }\n",
                    "untraced call-result struct field read", "is not a struct value here");

    std::cout << "struct field contract tests passed\n";
    return 0;
}
