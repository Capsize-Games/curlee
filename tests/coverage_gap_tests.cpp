// SPDX-License-Identifier: Apache-2.0

// Focused coverage tests for diagnosis gaps: predicate string-literal
// decoding errors, package-manifest validation errors, package-import
// resolution errors, array display with a defaulted element kind, and
// forged box_new emission guards.

#include <curlee/compiler/emitter.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/parser/parser.h>
#include <curlee/resolver/module_loader.h>
#include <curlee/resolver/package.h>
#include <curlee/types/type.h>

#include "../src/verification/predicate_lowering_string.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace fs = std::filesystem;
using curlee::parser::BoxNewExpr;
using curlee::parser::Expr;
using curlee::parser::LetStmt;
using curlee::verification::string_detail::decode_string_literal;
using curlee::verification::string_detail::string_literal_value;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

static void check(bool cond, const std::string& what)
{
    if (!cond)
    {
        fail(what);
    }
}

// Predicate string literals: every decode_string_literal error arm plus the
// literal-value nullopt arm, and the supported escape set.
static void test_string_decode()
{
    {
        std::string error;
        auto got = decode_string_literal("\"hello\"", error);
        check(got.has_value() && *got == "hello", "decode plain literal");
    }
    {
        std::string error;
        auto got = decode_string_literal("\"\"", error);
        check(got.has_value() && got->empty(), "decode empty literal");
    }
    {
        std::string error;
        auto got = decode_string_literal("\"a\\nb\\tc\\rd\\\\e\\\"f\"",
                                         error);
        check(got.has_value() && *got == "a\nb\tc\rd\\e\"f",
              "decode supported escapes");
    }
    {
        std::string error;
        auto got = decode_string_literal("abc", error);
        check(!got.has_value() && error == "malformed string literal",
              "decode malformed literal");
    }
    {
        std::string error;
        auto got = decode_string_literal("\"ab\\\"", error);
        check(!got.has_value() &&
                  error == "unterminated escape in string literal",
              "decode unterminated escape");
    }
    {
        std::string error;
        auto got = decode_string_literal("\"a\\qb\"", error);
        check(!got.has_value() &&
                  error == "unsupported escape \\q in string literal",
              "decode unsupported escape");
    }
    {
        // The literal-value wrapper propagates decode failure as nullopt.
        z3::context ctx;
        std::string error;
        auto got = string_literal_value(ctx, "abc", error);
        check(!got.has_value(), "literal value of malformed is nullopt");
    }
    {
        z3::context ctx;
        std::string error;
        auto got = string_literal_value(ctx, "\"hi\"", error);
        check(got.has_value(), "literal value of valid literal");
    }
}

static void write_all(const fs::path& path, const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        fail("cannot write fixture: " + path.string());
    }
    out << contents;
}

// Package manifests: every load_package_manifest validation error arm, plus
// blank and keyless lines tolerated on the happy path.
static void test_package_manifests(const fs::path& root)
{
    {
        const fs::path dir = root / "bad_header";
        write_all(dir / "curlee.package", "BOGUS\nformat_version=1\n");
        std::string error;
        (void)curlee::resolver::load_package_manifest(dir, error);
        check(error.find("invalid package manifest header") !=
                  std::string::npos,
              "manifest bad header");
    }
    {
        const fs::path dir = root / "bad_version_value";
        write_all(dir / "curlee.package",
                  "CURLEE_PACKAGE_V1\nformat_version=abc\n"
                  "name=badv\nversion=1.0.0\n");
        std::string error;
        (void)curlee::resolver::load_package_manifest(dir, error);
        check(error.find("invalid package manifest format version") !=
                  std::string::npos,
              "manifest invalid format version");
    }
    {
        const fs::path dir = root / "missing_format";
        write_all(dir / "curlee.package",
                  "CURLEE_PACKAGE_V1\nname=mf\nversion=1.0.0\n");
        std::string error;
        (void)curlee::resolver::load_package_manifest(dir, error);
        check(error.find("missing package manifest format version") !=
                  std::string::npos,
              "manifest missing format version");
    }
    {
        const fs::path dir = root / "unsupported_version";
        write_all(dir / "curlee.package",
                  "CURLEE_PACKAGE_V1\nformat_version=2\n"
                  "name=uv\nversion=1.0.0\n");
        std::string error;
        (void)curlee::resolver::load_package_manifest(dir, error);
        check(error.find("unsupported package manifest format version") !=
                  std::string::npos,
              "manifest unsupported format version");
    }
    {
        const fs::path dir = root / "tolerant";
        write_all(dir / "curlee.package",
                  "CURLEE_PACKAGE_V1\n\nformat_version=1\n"
                  "this line has no equals\nname=ok\nversion=2.1.3\n");
        std::string error;
        const auto manifest =
            curlee::resolver::load_package_manifest(dir, error);
        check(error.empty(), "tolerant manifest has no error: " + error);
        check(manifest.name == "ok" && manifest.version == "2.1.3",
              "tolerant manifest fields");
    }
}

// Package imports via the public resolver: invalid names/parts, unknown
// packages, and a module file that does not exist on disk.
static void test_module_imports(const fs::path& root)
{
    curlee::resolver::ModuleSearchOptions opts;
    const fs::path pkg = root / "pkgs" / "present";
    write_all(pkg / "here.curlee", "fn here() -> Int {\n  return 1;\n}\n");
    opts.packages.push_back(curlee::resolver::PackageRoot{
        .name = "present", .version = "1.0.0", .dir = pkg});

    {
        const auto got = curlee::resolver::resolve_module_path(
            {"pkg", "bad!name", "here"}, opts);
        check(!got.has_value() &&
                  got.error().message.find("invalid package name") !=
                      std::string::npos,
              "import invalid package name");
    }
    {
        const auto got = curlee::resolver::resolve_module_path(
            {"pkg", "present", ".."}, opts);
        check(!got.has_value() &&
                  got.error().message.find("invalid package import") !=
                      std::string::npos,
              "import invalid part");
    }
    {
        const auto got = curlee::resolver::resolve_module_path(
            {"pkg", "absent", "here"}, opts);
        check(!got.has_value() &&
                  got.error().message.find("package not found") !=
                      std::string::npos,
              "import unknown package");
    }
    {
        const auto got = curlee::resolver::resolve_module_path(
            {"pkg", "present", "missing"}, opts);
        check(!got.has_value() &&
                  got.error().message.find("import not found") !=
                      std::string::npos,
              "import missing module file");
    }
    {
        const auto got = curlee::resolver::resolve_module_path(
            {"pkg", "present", "here"}, opts);
        check(got.has_value(), "import present module resolves");
        check(got->path.filename() == "here.curlee",
              "import present module path");
    }
}

// Array display with no element name and no element kind: the value_or
// default arm of to_display_string.
static void test_array_display_default()
{
    curlee::types::Type t;
    t.kind = curlee::types::TypeKind::Array;
    const std::string got = curlee::types::to_display_string(t);
    check(got == "[Int; <unknown>]", "array display defaults to Int, got '" +
                                          got + "'");
}

// Forged box_new emission guards: the parser always fills length/initial,
// so these arms only fire on post-parse AST surgery.
static curlee::parser::Program parse_or_fail(const std::string& source)
{
    const auto lexed = curlee::lexer::lex(source);
    check(!std::holds_alternative<curlee::diag::Diagnostic>(lexed),
          "box fixture lexes");
    const auto& tokens =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(tokens);
    check(!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
              parsed),
          "box fixture parses");
    return std::get<curlee::parser::Program>(std::move(parsed));
}

static BoxNewExpr* find_box_new(curlee::parser::Program& program)
{
    for (auto& fn : program.functions)
    {
        for (auto& stmt : fn.body.stmts)
        {
            auto* let = std::get_if<LetStmt>(&stmt.node);
            if (let == nullptr)
            {
                continue;
            }
            if (auto* box =
                    std::get_if<BoxNewExpr>(&let->value.node))
            {
                return box;
            }
        }
    }
    return nullptr;
}

static std::string emit_first_diag(curlee::parser::Program& program)
{
    const auto emitted = curlee::compiler::emit_bytecode(program);
    check(std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
              emitted),
          "forged box_new emission fails");
    const auto& diags =
        std::get<std::vector<curlee::diag::Diagnostic>>(emitted);
    check(!diags.empty(), "forged box_new reports a diagnostic");
    return diags[0].message;
}

static void test_box_new_forged()
{
    const std::string source =
        "fn main() -> Int {\n"
        "  let b: Box<[Int]> = box_new::<Int>(2, 5);\n"
        "  return 0;\n"
        "}\n";
    {
        auto program = parse_or_fail(source);
        BoxNewExpr* box = find_box_new(program);
        check(box != nullptr, "box fixture contains box_new");
        box->length.reset();
        const std::string msg = emit_first_diag(program);
        check(msg.find("invalid box_new expression") != std::string::npos,
              "null length box_new diagnostic, got '" + msg + "'");
    }
    {
        auto program = parse_or_fail(source);
        BoxNewExpr* box = find_box_new(program);
        check(box != nullptr, "box fixture contains box_new");
        box->initial.reset();
        const std::string msg = emit_first_diag(program);
        check(msg.find("invalid box_new expression") != std::string::npos,
              "null initial box_new diagnostic, got '" + msg + "'");
    }
    {
        auto program = parse_or_fail(source);
        BoxNewExpr* box = find_box_new(program);
        check(box != nullptr, "box fixture contains box_new");
        curlee::source::Span span{};
        Expr unknown;
        unknown.span = span;
        unknown.node = curlee::parser::NameExpr{.name = "no_such_slot"};
        box->length = std::make_unique<Expr>(std::move(unknown));
        (void)emit_first_diag(program);
    }
}

int main()
{
    test_string_decode();
    const fs::path root =
        fs::temp_directory_path() / "curlee_coverage_gap_tests";
    fs::remove_all(root);
    fs::create_directories(root);
    test_package_manifests(root);
    test_module_imports(root);
    fs::remove_all(root);
    test_array_display_default();
    test_box_new_forged();
    std::cout << "OK\n";
    return 0;
}
