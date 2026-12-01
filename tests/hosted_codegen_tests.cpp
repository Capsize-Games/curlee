// SPDX-License-Identifier: Apache-2.0
//
// Track D (hosted-exe IO phase-2): direct `codegen_hosted_c` tests.
//
// These parse without type-checking or verification, exercising the
// defense-in-depth arms the front-end would reject before CLI
// emission, plus the bake helpers and the builtin allowlist
// predicate directly.
#include <curlee/cli/cli.h>
#include <curlee/codegen/codegen.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>

#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "../src/codegen/codegen_internal.h"
#include "cli_harness.h"

static curlee::parser::Program parse_hosted(const std::string& src,
                                            const char* what)
{
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail(std::string("lex failed for ") + what);
    }
    const auto& tokens = std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail(std::string("parse failed for ") + what);
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

static void expect_hosted_diag(const std::string& src,
                               const std::set<std::string>& caps,
                               const std::optional<std::uint64_t>& seed,
                               const curlee::types::TypeInfo* info,
                               const std::string& needle, const char* what)
{
    auto program = parse_hosted(src, what);
    const auto result =
        curlee::codegen::codegen_hosted_c(program, info, caps, seed);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
    {
        fail(std::string("expected hosted codegen to fail for ") + what);
    }
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(result))
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail(std::string("expected hosted diagnostic '") + needle + "' for " +
         what);
}

static void expect_hosted_ok(const std::string& src,
                             const std::set<std::string>& caps,
                             const std::optional<std::uint64_t>& seed,
                             const curlee::types::TypeInfo* info,
                             const std::vector<std::string>& needles,
                             const char* what)
{
    auto program = parse_hosted(src, what);
    const auto result =
        curlee::codegen::codegen_hosted_c(program, info, caps, seed);
    if (!std::holds_alternative<std::string>(result))
    {
        fail(std::string("expected hosted codegen to succeed for ") + what);
    }
    const auto& out = std::get<std::string>(result);
    for (const auto& needle : needles)
    {
        if (out.find(needle) == std::string::npos)
        {
            fail(std::string("expected hosted C to contain '") + needle +
                 "' for " + what + ":\n" + out);
        }
    }
}

static std::string main_of(const std::string& body)
{
    // Capability parameters are unnecessary here: direct codegen
    // takes the baked set as an argument, and parse-only programs
    // never resolve names.
    return "fn main() -> Unit {\n" + body + "  return;\n}\n";
}

static void check_arity()
{
    const std::set<std::string> caps = {
        "io.stdout", "io.stdin", "fs.read", "fs.write",
        "io.tty",    "rng.seeded", "phys.mem"};
    const std::optional<std::uint64_t> seed = 1;
    const std::pair<const char*, const char*> cases[] = {
        {"  print(1, 2);\n", "print expects exactly 1 argument(s)"},
        {"  __read_line();\n", "__read_line expects exactly 1 argument(s)"},
        {"  __fs_read_text(\"a\");\n",
         "__fs_read_text expects exactly 2 argument(s)"},
        {"  __fs_write_text(\"a\", \"b\");\n",
         "__fs_write_text expects exactly 3 argument(s)"},
        {"  __tty_clear();\n", "__tty_clear expects exactly 1 argument(s)"},
        {"  __tty_write_at(1, 2, \"x\");\n",
         "__tty_write_at expects exactly 4 argument(s)"},
        {"  __tty_flush(t, t);\n",
         "__tty_flush expects exactly 1 argument(s)"},
        {"  __rng_next_int(5);\n",
         "__rng_next_int expects exactly 2 argument(s)"},
    };
    for (const auto& [body, needle] : cases)
    {
        expect_hosted_diag(main_of(body), caps, seed, nullptr, needle,
                           "arity");
    }
}

static void check_missing_baked_cap()
{
    const std::optional<std::uint64_t> seed = 1;
    const std::pair<const char*, const char*> cases[] = {
        {"  print(1);\n", "capability not granted: io.stdout"},
        {"  __read_line(x);\n", "capability not granted: io.stdin"},
        {"  __fs_read_text(\"a\", r);\n", "capability not granted: fs.read"},
        {"  __fs_write_text(\"a\", \"b\", w);\n",
         "capability not granted: fs.write"},
        {"  __tty_clear(t);\n", "capability not granted: io.tty"},
        {"  __tty_write_at(1, 2, \"x\", t);\n",
         "capability not granted: io.tty"},
        {"  __tty_flush(t);\n", "capability not granted: io.tty"},
        {"  __rng_next_int(5, g);\n", "capability not granted: rng.seeded"},
    };
    for (const auto& [body, needle] : cases)
    {
        expect_hosted_diag(main_of(body), {}, seed, nullptr, needle,
                           "baked cap");
    }
}

static void check_nested_operand(const std::string& body,
                                 const std::set<std::string>& caps,
                                 const char* needle)
{
    const std::string src = main_of(body);
    auto program = parse_hosted(src, "nested operand");
    const auto result = curlee::codegen::codegen_hosted_c(
        program, nullptr, caps, /*seed=*/std::optional<std::uint64_t>(1));
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
    {
        fail("expected a nested operand failure");
    }
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(result))
    {
        if (d.message.find(needle) != std::string::npos)
        {
            return;
        }
    }
    fail("expected nested diagnostic");
}

static void check_nested_operand_failures()
{
    // Each nested builtin needs a capability its outer call does not
    // bake, so the inner emission fails and the outer call must stop.
    check_nested_operand("  print(__tty_clear(t));\n", {"io.stdout"},
                         "capability not granted: io.tty");
    check_nested_operand("  __fs_read_text(__tty_clear(t), r);\n",
                         {"fs.read"}, "capability not granted: io.tty");
    check_nested_operand("  __fs_write_text(__tty_clear(t), \"b\", w);\n",
                         {"fs.write"}, "capability not granted: io.tty");
    check_nested_operand("  __fs_write_text(\"a\", __tty_clear(t), w);\n",
                         {"fs.write"}, "capability not granted: io.tty");
    check_nested_operand("  __tty_write_at(__fs_read_text(\"f\", r), 2, "
                         "\"x\", u);\n",
                         {"io.tty"}, "capability not granted: fs.read");
    check_nested_operand("  __tty_write_at(1, __fs_read_text(\"f\", r), "
                         "\"x\", u);\n",
                         {"io.tty"}, "capability not granted: fs.read");
    check_nested_operand("  __tty_write_at(1, 2, __fs_read_text(\"f\", r), "
                         "u);\n",
                         {"io.tty"}, "capability not granted: fs.read");
    check_nested_operand("  __rng_next_int(__fs_read_text(\"f\", r), g);\n",
                         {"rng.seeded"}, "capability not granted: fs.read");
}

static void check_print_without_type_info()
{
    expect_hosted_diag("fn main(out: cap io.stdout) -> Unit {\n"
                       "  print(1);\n"
                       "  return;\n"
                       "}\n",
                       {"io.stdout"}, std::nullopt, nullptr,
                       "cannot emit print without Int, Bool, or String type "
                       "information in hosted target",
                       "print typing");
}

static void check_string_add_without_type_info()
{
    // No type information: the plain operator applies.
    expect_hosted_ok("fn main() -> Int {\n"
                     "  return 1 + 2;\n"
                     "}\n",
                     {}, std::nullopt, nullptr, {"(1 + 2)"}, "untyped plus");
    // Type information without this node's entry: same fallback.
    curlee::types::TypeInfo empty_info;
    expect_hosted_ok("fn main() -> Int {\n"
                     "  return 1 + 2;\n"
                     "}\n",
                     {}, std::nullopt, &empty_info, {"(1 + 2)"},
                     "untyped plus entry");
    // The print path with type information present but no entry for
    // its argument: still fails closed.
    expect_hosted_diag("fn main(out: cap io.stdout) -> Unit {\n"
                       "  print(1 + 2);\n"
                       "  return;\n"
                       "}\n",
                       {"io.stdout"}, std::nullopt, &empty_info,
                       "cannot emit print without Int, Bool, or String type "
                       "information in hosted target",
                       "untyped print arg");
}

static void check_string_add_operand_failure()
{
    // Both sides type-check as String; the missing baked capability
    // fails the left side first. The sources stay alive throughout:
    // the AST and TypeInfo borrow from them.
    const std::string left_src =
        "fn main(r: cap fs.read, out: cap io.stdout) -> Unit {\n"
        "  let s: String = __fs_read_text(\"f\", r) + \"!\";\n"
        "  print(s);\n"
        "  return;\n"
        "}\n";
    auto left = parse_hosted(left_src, "typed concat lhs");
    auto checked = curlee::types::type_check(left);
    if (!std::holds_alternative<curlee::types::TypeInfo>(checked))
    {
        fail("expected the concat program to type-check");
    }
    const auto& info = std::get<curlee::types::TypeInfo>(checked);
    const auto lhs_result =
        curlee::codegen::codegen_hosted_c(left, &info, {"io.stdout"},
                                          std::nullopt);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            lhs_result))
    {
        fail("expected the unbaked fs read to fail");
    }
    // Same shape with the failing side on the right.
    const std::string right_src =
        "fn main(r: cap fs.read, out: cap io.stdout) -> Unit {\n"
        "  let s: String = \"f\" + __fs_read_text(\"g\", r);\n"
        "  print(s);\n"
        "  return;\n"
        "}\n";
    auto right = parse_hosted(right_src, "typed concat rhs");
    auto checked_right = curlee::types::type_check(right);
    if (!std::holds_alternative<curlee::types::TypeInfo>(checked_right))
    {
        fail("expected the concat program to type-check");
    }
    const auto& info_right = std::get<curlee::types::TypeInfo>(checked_right);
    const auto rhs_result =
        curlee::codegen::codegen_hosted_c(right, &info_right, {"io.stdout"},
                                          std::nullopt);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
            rhs_result))
    {
        fail("expected the unbaked fs read to fail");
    }
}

static void check_static_string()
{
    expect_hosted_diag("static greeting: String = \"hi\";\n"
                       "fn main() -> Int {\n"
                       "  return 1;\n"
                       "}\n",
                       {}, std::nullopt, nullptr,
                       "type 'String' cannot be a module-level static in "
                       "hosted target",
                       "static string");
}

static void check_phys_return_hosted()
{
    const std::string src =
        "fn get_reg(r: Phys<U32>, pm: cap phys.mem) -> Phys<U32> {\n"
        "  return r;\n"
        "}\n"
        "fn main(pm: cap phys.mem) -> Int {\n"
        "  return 1;\n"
        "}\n";
    auto program = parse_hosted(src, "phys return");
    const auto result = curlee::codegen::codegen_hosted_c(
        program, nullptr, {"phys.mem"}, std::nullopt);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
    {
        fail("expected hosted codegen to reject a Phys return");
    }
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(result))
    {
        if (d.message.find("has return type 'Phys' which cannot be returned "
                           "in hosted target") != std::string::npos)
        {
            return;
        }
    }
    fail("expected the hosted Phys return diagnostic");
}

static void check_bare_main_shape()
{
    // No return annotation: Unit-like, exits 0.
    expect_hosted_ok("fn main() {\n"
                     "  return;\n"
                     "}\n",
                     {}, std::nullopt, nullptr,
                     {"curlee_main();\n    return 0;"}, "bare main");
}

static void check_entry_helpers()
{
    // No entry at all: the bake passes, the tail is empty.
    curlee::parser::Program empty{};
    const auto bake_empty = curlee::codegen::check_hosted_bake(
        empty, {}, std::nullopt);
    if (bake_empty.has_value())
    {
        fail("expected an empty bake to pass");
    }
    if (!curlee::codegen::build_hosted_main(empty, {}, std::nullopt).empty())
    {
        fail("expected an empty main tail without an entry");
    }
    const std::string lone_src = "fn helper() -> Int {\n"
                                 "  return 1;\n"
                                 "}\n";
    auto lone = parse_hosted(lone_src, "entryless");
    const auto bake_lone =
        curlee::codegen::check_hosted_bake(lone, {}, std::nullopt);
    if (bake_lone.has_value())
    {
        fail("expected an entryless bake to pass");
    }
    if (!curlee::codegen::build_hosted_main(lone, {}, std::nullopt).empty())
    {
        fail("expected an empty main tail without an entry");
    }
    // A ghost or extern `main` is not the entry.
    const std::string ghost_src = "ghost fn main() -> Unit {\n"
                                  "  return;\n"
                                  "}\n";
    auto ghost = parse_hosted(ghost_src, "ghost main");
    if (curlee::codegen::build_hosted_main(ghost, {}, std::nullopt) != "")
    {
        fail("expected no main tail for a ghost entry");
    }
    const std::string extern_src = "extern fn main() -> Int;\n";
    auto externed = parse_hosted(extern_src, "extern main");
    if (curlee::codegen::build_hosted_main(externed, {}, std::nullopt) != "")
    {
        fail("expected no main tail for an extern entry");
    }
}

static void check_predicate()
{
    using curlee::codegen::hosted_capability_for_builtin;
    const std::pair<const char*, const char*> cases[] = {
        {"print", "io.stdout"},
        {"__read_line", "io.stdin"},
        {"__fs_read_text", "fs.read"},
        {"__fs_write_text", "fs.write"},
        {"__tty_clear", "io.tty"},
        {"__tty_write_at", "io.tty"},
        {"__tty_flush", "io.tty"},
        {"__rng_next_int", "rng.seeded"},
    };
    for (const auto& [name, want] : cases)
    {
        const auto got = hosted_capability_for_builtin(name);
        if (!got.has_value() || *got != want)
        {
            fail(std::string("wrong capability for ") + name);
        }
    }
    const char* others[] = {"len",      "box_ok",     "f32",
                            "variant_is", "port_inb",   "phys_read_u8",
                            "__vec_new_int", "bogus",  "main"};
    for (const auto* name : others)
    {
        if (hosted_capability_for_builtin(name).has_value())
        {
            fail(std::string("unexpected capability for ") + name);
        }
    }
}

static void check_bake_gates()
{
    // Seed gate without an entry: still the seed diagnostic.
    const std::string prog_src = "fn helper() -> Int {\n"
                                 "  return 1;\n"
                                 "}\n";
    auto prog = parse_hosted(prog_src, "seed gate");
    const auto seed_missing = curlee::codegen::check_hosted_bake(
        prog, {"rng.seeded"}, std::nullopt);
    if (!seed_missing.has_value())
    {
        fail("expected the seed gate to fire");
    }
    // Invalid capability name, empty and hostile spellings.
    const auto invalid = curlee::codegen::check_hosted_bake(
        prog, {"ok.cap", "bad\"cap"}, 3);
    if (!invalid.has_value())
    {
        fail("expected the capability-name gate to fire");
    }
    const auto empty_cap =
        curlee::codegen::check_hosted_bake(prog, {""}, std::nullopt);
    if (!empty_cap.has_value())
    {
        fail("expected the empty capability name to fail");
    }
    // A character above 'z' exercises the range-check fallthrough.
    const auto brace_cap =
        curlee::codegen::check_hosted_bake(prog, {"a{b"}, std::nullopt);
    if (!brace_cap.has_value())
    {
        fail("expected the brace capability name to fail");
    }
    // Uppercase, digits, separators and dots are plain names.
    const auto plain = curlee::codegen::check_hosted_bake(
        prog, {"A0_-.x", "io.stdout"}, std::nullopt);
    if (plain.has_value())
    {
        fail("expected plain capability names to pass");
    }
    // A non-Int/Unit main is rejected.
    expect_hosted_diag("fn main() -> Bool {\n"
                       "  return true;\n"
                       "}\n",
                       {}, std::nullopt, nullptr,
                       "'main' must return Int or Unit in hosted target",
                       "main return");
    // A missing entry fails in the emitter, not the bake.
    expect_hosted_diag("fn helper() -> Int {\n"
                       "  return 1;\n"
                       "}\n",
                       {}, std::nullopt, nullptr,
                       "no entry function 'main' found", "no entry");
}

static void check_freestanding_string_local()
{
    // A String local whose initializer emits cleanly reaches the
    // storage diagnostic (a literal initializer fails first, and a
    // String parameter fails in the signature pre-pass).
    const std::string src = "fn main() -> Int {\n"
                            "  let t: String = s;\n"
                            "  return 1;\n"
                            "}\n";
    auto program = parse_hosted(src, "string local");
    const auto result =
        curlee::codegen::codegen_freestanding_c(program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
    {
        fail("expected freestanding codegen to reject a String local");
    }
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(result))
    {
        if (d.message.find("local 't': type 'String' is not supported in "
                           "freestanding target") != std::string::npos)
        {
            return;
        }
    }
    fail("expected the String local diagnostic");
}

int main()
{
    check_arity();
    check_missing_baked_cap();
    check_nested_operand_failures();
    check_print_without_type_info();
    check_string_add_without_type_info();
    check_string_add_operand_failure();
    check_static_string();
    check_bare_main_shape();
    check_entry_helpers();
    check_predicate();
    check_bake_gates();
    check_freestanding_string_local();
    check_phys_return_hosted();
    std::cout << "hosted codegen tests passed\n";
    return 0;
}
