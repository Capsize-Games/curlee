// SPDX-License-Identifier: Apache-2.0
//
// Extended `codegen_hosted_c` direct tests: shared-builtin lowering,
// per-target diagnostics, bake-gate edge cases, and hosted-only
// rejections. Companion to hosted_codegen_tests.cpp; kept in a separate
// binary so each stays within the project size budgets.
#include <cstdint>
#include <curlee/cli/cli.h>
#include <curlee/codegen/codegen.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type_check.h>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "../src/codegen/codegen_internal.h"
#include "cli_harness.h"

namespace
{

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

static void expect_hosted_diag_via_info(curlee::parser::Program& program,
                                        const curlee::types::TypeInfo& info)
{
    // Variant of expect_hosted_diag for a caller-built TypeInfo (used
    // when the type checker itself would reject the program).
    const auto result = curlee::codegen::codegen_hosted_c(
        program, &info, {"io.stdout"}, std::nullopt);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
    {
        fail("expected hosted codegen to fail for hand-typed input");
    }
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(result))
    {
        if (d.message.find("cannot emit print without Int, Bool, or String "
                           "type information in hosted target") !=
            std::string::npos)
        {
            return;
        }
    }
    fail("expected the unprintable-argument diagnostic");
}

static void check_hosted_shared_builtin_calls()
{
    // Shared helpers lower exactly as on the freestanding target; the
    // vector helper is rejected for hosted use.
    expect_hosted_diag("fn main() -> Int {\n"
                       "  box_ok(x);\n"
                       "  box_free(x);\n"
                       "  f32(1);\n"
                       "  f64(1);\n"
                       "  __vec_new_int(4);\n"
                       "  return 1;\n"
                       "}\n",
                       {}, std::nullopt, nullptr,
                       "builtin __vec_new_int is not supported in hosted "
                       "target",
                       "shared builtins");
}

static void check_hosted_variant_calls()
{
    // variant_is/unwrap lower through the shared enum path in hosted
    // builds too.
    const std::string src =
        "enum Maybe {\n"
        "  Some(Int);\n"
        "  None;\n"
        "}\n"
        "fn check(m: Maybe) -> Int {\n"
        "  if (variant_is(m, Maybe::Some)) {\n"
        "    return variant_unwrap(m, Maybe::Some);\n"
        "  }\n"
        "  return 0;\n"
        "}\n"
        "fn main() -> Int {\n"
        "  return check(Maybe::Some(1));\n"
        "}\n";
    auto program = parse_hosted(src, "hosted variant");
    auto checked = curlee::types::type_check(program);
    if (!std::holds_alternative<curlee::types::TypeInfo>(checked))
    {
        fail("expected the variant program to type-check");
    }
    const auto& info = std::get<curlee::types::TypeInfo>(checked);
    expect_hosted_ok(src, {}, std::nullopt, &info, {"curlee_Maybe", ".tag"},
                     "hosted variant");
}

static void check_hosted_vec_param()
{
    // A Vec parameter has no storable C representation; the shared
    // signature validator names the hosted target.
    expect_hosted_diag("fn f(v: Vec) -> Int {\n"
                       "  return 1;\n"
                       "}\n"
                       "fn main() -> Int {\n"
                       "  return 1;\n"
                       "}\n",
                       {}, std::nullopt, nullptr,
                       "not supported in hosted target", "vec param");
}

static void check_hosted_print_unprintable()
{
    // A typed-but-unprintable argument falls through the suffix chain
    // instead of emitting a mistyped call. The source stays alive for
    // the whole test: the AST borrows from it.
    const std::string src =
        "fn main(out: cap io.stdout) -> Unit {\n"
        "  print(b);\n"
        "  return;\n"
        "}\n";
    auto program = parse_hosted(src, "unprintable print");
    const curlee::parser::CallExpr* print_call = nullptr;
    for (const auto& f : program.functions)
    {
        if (f.name != "main")
        {
            continue;
        }
        for (const auto& s : f.body.stmts)
        {
            const auto* expr_stmt =
                std::get_if<curlee::parser::ExprStmt>(&s.node);
            if (expr_stmt == nullptr)
            {
                continue;
            }
            const auto* call =
                std::get_if<curlee::parser::CallExpr>(&expr_stmt->expr.node);
            if (call == nullptr || call->args.empty())
            {
                continue;
            }
            print_call = call;
        }
    }
    if (print_call == nullptr)
    {
        fail("expected a print call in the fixture");
    }
    curlee::types::TypeInfo info;
    info.expr_types[print_call->args[0].id] =
        curlee::types::Type{curlee::types::TypeKind::U8};
    expect_hosted_diag_via_info(program, info);
}

static void check_hosted_port_rejections()
{
    // Port and physical-memory accessors are freestanding-only; the
    // hosted emitter rejects them before any address is taken.
    expect_hosted_diag("fn main() -> Int {\n"
                       "  return port_inb(0x3FD);\n"
                       "}\n",
                       {}, std::nullopt, nullptr,
                       "builtin port_inb is not supported in hosted target",
                       "hosted port");
    expect_hosted_diag("fn main() -> Int {\n"
                       "  return phys_read_u8(512);\n"
                       "}\n",
                       {}, std::nullopt, nullptr,
                       "builtin phys_read_u8 is not supported in hosted "
                       "target",
                       "hosted phys read");
    expect_hosted_diag("fn main() -> Unit {\n"
                       "  phys_write_u8(512, 7);\n"
                       "  return;\n"
                       "}\n",
                       {}, std::nullopt, nullptr,
                       "builtin phys_write_u8 is not supported in hosted "
                       "target",
                       "hosted phys write");
}

static void check_hosted_cap_name_shapes()
{
    // Underscores and dashes are legal capability characters.
    expect_hosted_ok("fn main() -> Int {\n"
                     "  return 1;\n"
                     "}\n",
                     {"a_b", "a-c"}, std::nullopt, nullptr,
                     {"curlee_main"}, "cap name shapes");
}

static void check_hosted_seed_gate_direct()
{
    // The codegen-level seed gate fires even when the CLI gate is
    // bypassed by a direct call.
    const std::string prog_src = "fn main() -> Int {\n"
                                 "  return 1;\n"
                                 "}\n";
    auto program = parse_hosted(prog_src, "direct seed gate");
    const auto result = curlee::codegen::codegen_hosted_c(
        program, nullptr, {"rng.seeded"}, std::nullopt);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(result))
    {
        fail("expected the direct seed gate to fire");
    }
    for (const auto& d :
         std::get<std::vector<curlee::diag::Diagnostic>>(result))
    {
        if (d.message.find("missing RNG seed; pass --seed <n>") !=
            std::string::npos)
        {
            return;
        }
    }
    fail("expected the direct seed-gate diagnostic");
}

static void check_hosted_huge_seed()
{
    // A maximum seed exercises the full-width integer formatting path.
    const std::string prog_src = "fn main() -> Int {\n"
                                 "  return 1;\n"
                                 "}\n";
    auto program = parse_hosted(prog_src, "huge seed");
    const auto result = curlee::codegen::codegen_hosted_c(
        program, nullptr, {"rng.seeded"},
        std::numeric_limits<std::uint64_t>::max());
    if (!std::holds_alternative<std::string>(result))
    {
        fail("expected a huge seed to emit hosted C");
    }
    if (std::get<std::string>(result).find("18446744073709551615ULL") ==
        std::string::npos)
    {
        fail("expected the baked huge seed in hosted C");
    }
}

} // namespace

int main()
{
    check_hosted_shared_builtin_calls();
    check_hosted_variant_calls();
    check_hosted_vec_param();
    check_hosted_print_unprintable();
    check_hosted_port_rejections();
    check_hosted_cap_name_shapes();
    check_hosted_seed_gate_direct();
    check_hosted_huge_seed();

    std::cout << "hosted codegen extra tests passed\n";
    return 0;
}
