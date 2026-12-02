// SPDX-License-Identifier: Apache-2.0
//
// Trust-boundary module (issue #391): the verifier's trust surfaces
// moved out of the checker monolith into `trust_boundary`, keeping
// diagnostics and recording order byte-identical. These tests pin the
// module contract end to end through the public `verify()` API:
// happy (every boundary/opaque kind recorded), sad (a clean program
// records nothing), bad (a verification failure still surfaces the
// boundaries recorded before it failed).
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/trust_boundary.h>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace verification = curlee::verification;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static curlee::source::Span span(std::size_t start, std::size_t end)
{
    return curlee::source::Span{.start = start, .end = end};
}

static curlee::parser::Program parse_program_or_fail(std::string_view source,
                                                     const std::string& what)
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
    return std::get<curlee::parser::Program>(std::move(parsed));
}

struct VerifyCapture
{
    verification::VerificationResult result;
    std::vector<verification::ExternBoundary> externs;
    std::vector<verification::OpaqueValue> opaques;
};

static VerifyCapture verify_with_trust(std::string_view source,
                                       const std::string& what)
{
    auto program = parse_program_or_fail(source, what);
    const auto typed = curlee::types::type_check(program);
    if (std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(typed))
    {
        fail("expected type checking to succeed for " + what);
    }
    const auto& type_info = std::get<curlee::types::TypeInfo>(typed);
    VerifyCapture capture;
    capture.result = verification::verify(
        program, type_info, nullptr, nullptr, nullptr, true,
        verification::StrictOverflowMode::Off, nullptr, nullptr, nullptr,
        &capture.externs, &capture.opaques);
    return capture;
}

static void expect_verified(VerifyCapture& capture, const std::string& what)
{
    if (!std::holds_alternative<verification::Verified>(capture.result))
    {
        fail("expected verification to succeed for " + what);
    }
}

static void expect_failed(VerifyCapture& capture, const std::string& what)
{
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            capture.result))
    {
        fail("expected verification to fail for " + what);
    }
}

static const verification::ExternBoundary&
find_extern(const std::vector<verification::ExternBoundary>& externs,
            const std::string& name)
{
    for (const auto& entry : externs)
    {
        if (entry.function == name)
        {
            return entry;
        }
    }
    fail("expected an extern boundary for " + name);
    std::abort();
}

static const verification::OpaqueValue&
find_opaque(const std::vector<verification::OpaqueValue>& opaques,
            const std::string& name)
{
    for (const auto& entry : opaques)
    {
        if (entry.name == name)
        {
            return entry;
        }
    }
    fail("expected an opaque value for " + name);
    std::abort();
}

// Every recording method stores its entry verbatim, in order.
static void
check_recorder_externs(verification::TrustBoundaryRecorder& recorder)
{
    recorder.record_extern_fn("boot", span(1, 2), true);
    recorder.record_extern_static("ptr", span(3, 4), false);

    const auto& externs = recorder.extern_boundaries();
    if (externs.size() != 2)
    {
        fail("expected two extern entries in recording order");
    }
    if (externs[0].kind != "fn" || externs[0].function != "boot" ||
        externs[0].span.start != 1 || externs[0].span.end != 2)
    {
        fail("expected the extern-fn entry first, verbatim");
    }
    if (!externs[0].has_contracts)
    {
        fail("expected the extern-fn entry to keep its contracts flag");
    }
    if (externs[1].kind != "static" || externs[1].function != "ptr" ||
        externs[1].has_contracts)
    {
        fail("expected the extern-static entry second, verbatim");
    }
}

static void
check_recorder_opaques(verification::TrustBoundaryRecorder& recorder)
{
    recorder.record_phys_read("r", span(5, 6));
    recorder.record_port_read("p", span(7, 8));
    recorder.record_addr_of("a", span(9, 10));
    recorder.record_global("g", span(11, 12));
    recorder.record_opaque_param("q", span(13, 14));

    const auto& opaques = recorder.opaque_values();
    const std::vector<std::string> kinds = {"phys-read", "port-read",
                                            "addr-of", "global", "param"};
    const std::vector<std::string> names = {"r", "p", "a", "g", "q"};
    if (opaques.size() != kinds.size())
    {
        fail("expected five opaque entries in recording order");
    }
    for (std::size_t i = 0; i < kinds.size(); ++i)
    {
        if (opaques[i].kind != kinds[i])
        {
            fail("expected opaque entry " + kinds[i] + " verbatim");
        }
        if (opaques[i].name != names[i])
        {
            fail("expected opaque entry " + names[i] + " verbatim");
        }
        if (opaques[i].span.start != 5 + 2 * i)
        {
            fail("expected opaque entry spans in recording order");
        }
    }
}

static void check_recorder_unit()
{
    verification::TrustBoundaryRecorder recorder;
    if (!recorder.extern_boundaries().empty() ||
        !recorder.opaque_values().empty())
    {
        fail("expected a fresh recorder to be empty");
    }
    check_recorder_externs(recorder);
    check_recorder_opaques(recorder);
}

// Happy: every trusted boundary kind is recorded through verify().
static void check_happy_externs()
{
    static const char* source = "extern fn boot_setup() -> Unit\n"
                                "  [ requires true; ensures true; ];\n"
                                "extern fn putc(c: Int) -> Unit;\n"
                                "\n"
                                "fn main() -> Unit {\n"
                                "  boot_setup();\n"
                                "  putc(65);\n"
                                "  return;\n"
                                "}\n";
    auto capture = verify_with_trust(source, "extern fns");
    expect_verified(capture, "extern fns");
    if (capture.externs.size() != 2)
    {
        fail("expected two extern-fn boundaries");
    }
    const auto& boot = find_extern(capture.externs, "boot_setup");
    if (boot.kind != "fn" || !boot.has_contracts)
    {
        fail("expected boot_setup recorded with contracts");
    }
    const auto& putc = find_extern(capture.externs, "putc");
    if (putc.kind != "fn" || putc.has_contracts)
    {
        fail("expected putc recorded without contracts");
    }
    if (capture.externs[0].function != "boot_setup")
    {
        fail("expected extern boundaries in declaration order");
    }
}

// Happy: `extern static` is a boundary; a plain scalar `static` is an
// opaque value, never both.
static void check_happy_statics()
{
    static const char* source = "extern static boot_ptr: Int = 0;\n"
                                "static counter: Int = 0;\n"
                                "fn main() -> Int {\n"
                                "  counter = counter + 1;\n"
                                "  return boot_ptr + counter;\n"
                                "}\n";
    auto capture = verify_with_trust(source, "statics");
    expect_verified(capture, "statics");
    if (capture.externs.size() != 1)
    {
        fail("expected one extern-static boundary");
    }
    const auto& boundary = capture.externs[0];
    if (boundary.kind != "static" || boundary.function != "boot_ptr" ||
        boundary.has_contracts)
    {
        fail("expected boot_ptr recorded as a contract-less static");
    }
    const auto& counter = find_opaque(capture.opaques, "counter");
    if (counter.kind != "global")
    {
        fail("expected counter recorded as an opaque global");
    }
    for (const auto& entry : capture.opaques)
    {
        if (entry.name == "boot_ptr")
        {
            fail("expected boot_ptr recorded once, as a boundary");
        }
    }
}

// Happy: opaque introductions inside function bodies are recorded.
static void check_happy_opaques()
{
    static const char* source = "fn helper(x: U8) -> U8 {\n"
                                "  return x;\n"
                                "}\n"
                                "fn main(pm: cap phys.mem) -> Int {\n"
                                "  unsafe {\n"
                                "    let q: [U8; 16] = [0; 16];\n"
                                "    let addr: Int = addr_of(q);\n"
                                "    q[0] = 7;\n"
                                "    let w: U8 = helper(q[0]);\n"
                                "    let v: U8 = port_inb(0x3F8);\n"
                                "    return 0;\n"
                                "  }\n"
                                "}\n";
    auto capture = verify_with_trust(source, "opaques");
    expect_verified(capture, "opaques");
    const auto& addr = find_opaque(capture.opaques, "addr");
    if (addr.kind != "addr-of")
    {
        fail("expected addr recorded as addr-of");
    }
    const auto& port = find_opaque(capture.opaques, "v");
    if (port.kind != "port-read")
    {
        fail("expected v recorded as port-read");
    }
    const auto& param = find_opaque(capture.opaques, "x");
    if (param.kind != "param")
    {
        fail("expected x recorded as an opaque param");
    }
}

// Sad: a clean program records nothing and still verifies.
static void check_sad_clean()
{
    static const char* source = "fn main() -> Int { return 7; }\n";
    auto capture = verify_with_trust(source, "clean main");
    expect_verified(capture, "clean main");
    if (!capture.externs.empty() || !capture.opaques.empty())
    {
        fail("expected no trust entries for a clean program");
    }
}

// Bad: a verification failure still surfaces the boundaries recorded
// before it failed (fail-closed: an error cannot hide trust).
static void check_bad_failure_still_reports()
{
    static const char* source = "extern fn putc(c: Int) -> Unit;\n"
                                "fn callee(x: Int) -> Int\n"
                                "  [ requires x > 0; ensures result > 0; ]\n"
                                "{\n"
                                "  return x;\n"
                                "}\n"
                                "fn main() -> Int {\n"
                                "  putc(65);\n"
                                "  return callee(0);\n"
                                "}\n";
    auto capture = verify_with_trust(source, "failing call");
    expect_failed(capture, "failing call");
    const auto& putc = find_extern(capture.externs, "putc");
    if (putc.kind != "fn")
    {
        fail("expected putc still reported after failure");
    }
}

int main()
{
    check_recorder_unit();
    check_happy_externs();
    check_happy_statics();
    check_happy_opaques();
    check_sad_clean();
    check_bad_failure_still_reports();
    return 0;
}
