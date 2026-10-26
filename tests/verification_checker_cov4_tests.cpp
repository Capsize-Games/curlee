// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary

#include <cstdlib>
#include <curlee/compiler/emitter.h>
#include <curlee/diag/diagnostic.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/source/span.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::parser::Program parse_program_or_fail(
    std::string_view source, const std::string& what)
{
    const auto lexed = curlee::lexer::lex(source);
    if (std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        fail("expected lexing to succeed for " + what);
    }
    const auto& tokens =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            parsed))
    {
        fail("expected parsing to succeed for " + what);
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

static std::variant<curlee::verification::Verified,
                    std::vector<curlee::diag::Diagnostic>>
verify_program(std::string_view source, const std::string& what)
{
    auto program = parse_program_or_fail(source, what);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        fail("expected type checking to succeed for " + what);
    }
    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    return curlee::verification::verify(program, type_info);
}

static bool has_message_substr(
    const std::vector<curlee::diag::Diagnostic>& diags,
    std::string_view needle)
{
    for (const auto& d : diags)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

static bool any_note_has_prefix(
    const std::vector<curlee::diag::Diagnostic>& diags,
    std::string_view prefix)
{
    for (const auto& d : diags)
    {
        for (const auto& n : d.notes)
        {
            if (n.message.rfind(prefix, 0) == 0)
            {
                return true;
            }
        }
    }
    return false;
}

static void check_cov4_22()
{

{
    // A const array's exact element value is assumed for a
    // constant-index read, and a guarded symbolic read is
    // checked: both element_fact arms and the Check arm of
    // the read prover run without diagnostics.
    const std::string source = "const a: [Int; 3] = [1, 2, 3];\n"
                               "fn f() -> Int [\n"
                               "  requires a[1] > 0;\n"
                               "] {\n"
                               "  return 0;\n"
                               "}\n"
                               "fn g(b: &[Int; 4], i: Int) -> Int [\n"
                               "  requires 0 <= i && i < 4 && b[i] > 0;\n"
                               "] {\n"
                               "  return 0;\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  return 0;\n"
                               "}\n";

    const auto verified =
        verify_program(source, "const and guarded reads test");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected const and guarded reads to verify");
    }
}

{
    // Reading a static with an invariant assumes (Trusts) the
    // invariant at entry: the Trust arm of the read prover runs.
    const std::string source =
        "static a: [Int; 2] = [0; 2] invariant a[0] >= 0;\n"
        "fn f() -> Int {\n"
        "  return a[1];\n"
        "}\n"
        "fn main() -> Int {\n"
        "  return 0;\n"
        "}\n";

    const auto verified =
        verify_program(source, "invariant trust test");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected invariant trust read to verify");
    }
}
}

static void check_cov4_24()
{

{
    // A quantified out-of-bounds read in a contract reports
    // without a model note: the bound variables have no single
    // counterexample value to show.
    const std::string source = "fn f(a: &[Int; 4]) -> Int [\n"
                               "  requires forall i in 0..8: a[i] > 0;\n"
                               "] {\n"
                               "  return 0;\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  return 0;\n"
                               "}\n";

    const auto verified =
        verify_program(source, "quantified contract OOB test");
    if (!std::holds_alternative<
            std::vector<curlee::diag::Diagnostic>>(verified))
    {
        fail("expected verification to fail for quantified OOB");
    }
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(verified);
    if (!has_message_substr(
            diags, "array index out of bounds for 'a' in a "
                   "contract (array length 4)"))
    {
        fail("expected quantified OOB diagnostic");
    }
}
}

static void check_cov4_25()
{

{
    // A compound symbolic index that fails bounds reports
    // without a model note: only a constant index gets one.
    const std::string source = "fn f(a: &[Int; 4], i: Int) -> Int [\n"
                               "  requires a[i + 1] > 0;\n"
                               "] {\n"
                               "  return 0;\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  return 0;\n"
                               "}\n";

    const auto verified =
        verify_program(source, "compound index OOB test");
    if (!std::holds_alternative<
            std::vector<curlee::diag::Diagnostic>>(verified))
    {
        fail("expected verification to fail for compound OOB");
    }
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(verified);
    if (!has_message_substr(
            diags, "array index out of bounds for 'a' in a "
                   "contract (array length 4)"))
    {
        fail("expected compound OOB diagnostic");
    }
    if (any_note_has_prefix(diags, "model:"))
    {
        fail("expected no model note for compound index");
    }
}

{
    // A requires clause over a `&mut` array parameter binds the
    // caller's array at the call site: with the binding, the
    // clause discharges against the argument's known elements.
    const std::string source = "fn get0(buf: &mut [Int; 4]) -> Int [\n"
                               "  requires buf[0] == 0;\n"
                               "] {\n"
                               "  return buf[0];\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  let a: [Int; 4] = [0, 0, 0, 0];\n"
                               "  return get0(&mut a);\n"
                               "}\n";
    const auto verified =
        verify_program(source, "ref array requires bind test");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected ref array requires to verify");
    }
}
}

static void check_cov4_27()
{

{
    // A `break` inside an unsafe block diverges the block: the
    // scoped block walker takes the diverged early return.
    const std::string source = "fn f() -> Int {\n"
                               "  let i: Int = 0;\n"
                               "  while (i < 10)\n"
                               "    [ invariant i >= 0 && i <= 10;\n"
                               "      decreases 10 - i; ]\n"
                               "  {\n"
                               "    i = i + 1;\n"
                               "    unsafe {\n"
                               "      break;\n"
                               "    }\n"
                               "  }\n"
                               "  return i;\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  return f();\n"
                               "}\n";
    const auto verified =
        verify_program(source, "diverged scoped block test");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected diverged scoped block to verify");
    }
}

{
    // An `addr_of` leaf inside a call argument is walked for
    // obligations: the structural and builtin walkers visit it.
    const std::string source = "fn id(x: Int) -> Int {\n"
                               "  return x;\n"
                               "}\n"
                               "fn main(pm: cap phys.mem) -> Int {\n"
                               "  let buf: [Int; 4] = [1, 2, 3, 4];\n"
                               "  unsafe {\n"
                               "    return id(addr_of(buf));\n"
                               "  }\n"
                               "}\n";
    const auto verified =
        verify_program(source, "addr_of call arg test");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected addr_of call arg to verify");
    }
}
}

static void check_cov4_29()
{

{
    // A `Phys` value inside a call argument is walked for
    // obligations: the structural and builtin walkers visit it.
    const std::string source = "fn take_phys(p: Phys<U32>) -> Int {\n"
                               "  return 0;\n"
                               "}\n"
                               "fn main(pm: cap phys.mem) -> Int {\n"
                               "  unsafe {\n"
            "    return take_phys(phys<U32>(0xFD00_0000));\n"
                               "  }\n"
                               "}\n";
    const auto verified =
        verify_program(source, "phys value call arg test");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected phys value call arg to verify");
    }
}

{
    // A method-form phys write inside a call argument is walked
    // for obligations: the walkers visit its base and value.
    const std::string source = "fn sink(u: Unit) -> Int {\n"
                               "  return 0;\n"
                               "}\n"
                               "fn main(pm: cap phys.mem) -> Int {\n"
                               "  unsafe {\n"
            "    let fb: Phys<U32> = phys<U32>(0xFD00_0000);\n"
                               "    return sink(fb.write(0xFF8800));\n"
                               "  }\n"
                               "}\n";
    const auto verified =
        verify_program(source, "phys method write call arg test");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected phys method write call arg to verify");
    }
}
}

static void check_cov4_31()
{

{
    // A runtime-address phys write inside a call argument is
    // walked for obligations: the walkers visit addr and value.
    const std::string source = "fn sink(u: Unit) -> Int {\n"
                               "  return 0;\n"
                               "}\n"
                               "fn poke(pm: cap phys.mem) -> Int {\n"
                               "  unsafe {\n"
            "    return sink(phys_write_u32(1048576, 255));\n"
                               "  }\n"
                               "}\n"
                               "fn main() -> Int {\n"
                               "  return 0;\n"
                               "}\n";
    const auto verified =
        verify_program(source, "runtime phys write call arg test");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected runtime phys write call arg to verify");
    }
}

{
    // An Int `<=` in a branch condition verifies and covers the
    // LessEqual comparison lowering arm.
    const std::string source = "fn m(a: Int, b: Int) -> Int\n"
                               "  [ requires a >= 0 && a <= 100;\n"
                               "    requires b >= 0 && b <= 100;\n"
                               "    ensures result >= 0 && result <= "
                               "100; ]\n"
                               "{\n"
                               "  if (a <= b) {\n"
                               "    return a;\n"
                               "  }\n"
                               "  return b;\n"
                               "}\n"
                               "fn main() -> Int { return 0; }\n";
    const auto verified = verify_program(source, "int lessequal branch");
    if (!std::holds_alternative<curlee::verification::Verified>(
            verified))
    {
        fail("expected int <= branch program to verify");
    }
}
}

int main()
{
    check_cov4_22();
    check_cov4_24();
    check_cov4_25();
    check_cov4_27();
    check_cov4_29();
    check_cov4_31();
    std::cout << "verification_checker_cov4_tests: all passed\n";
    return 0;
}
