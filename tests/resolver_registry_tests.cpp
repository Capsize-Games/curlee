// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/resolver/resolver.h>
#include <curlee/source/source_file.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <unistd.h>
#include <variant>
#include <vector>

namespace fs = std::filesystem;

namespace
{

void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

fs::path temp_root()
{
    const auto dir = fs::temp_directory_path() / "curlee_registry_tests";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec)
    {
        fail("failed to create temp dir: " + ec.message());
    }
    return dir;
}

void write_text(const fs::path& path, const std::string& contents)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        fail("failed to open file: " + path.string());
    }
    out << contents;
    if (!out)
    {
        fail("failed to write file: " + path.string());
    }
}

curlee::parser::Program parse_ok(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail("lex failed unexpectedly");
    }
    auto parsed = curlee::parser::parse(std::get<std::vector<curlee::lexer::Token>>(lexed));
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        fail("parse failed unexpectedly");
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

bool has_message(const std::vector<curlee::diag::Diagnostic>& diags, const std::string& needle)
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

const std::string kDepSource = "fn calc(x: Int) -> Int\n"
                               "  [ requires x >= 0;\n"
                               "    ensures result >= x;\n"
                               "    fuel 10; ] {\n"
                               "  return x;\n"
                               "}\n";

} // namespace

int main()
{
    const fs::path root = temp_root() / ("run_" + std::to_string(::getpid()));
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec)
    {
        fail("failed to create run dir: " + ec.message());
    }
    write_text(root / "dep.curlee", kDepSource);

    // The registry retains the full imported Function ASTs, keyed by
    // fully-qualified module name.
    {
        const std::string entry = "import dep;\n\nfn main() -> Int {\n  return 0;\n}\n";
        const curlee::source::SourceFile file{(root / "main.curlee").string(), entry};
        const auto resolved = curlee::resolver::resolve_with_registry(
            parse_ok(entry), file, std::optional<fs::path>(root));
        if (!std::holds_alternative<curlee::resolver::ResolvedModules>(resolved))
        {
            fail("expected registry resolution to succeed");
        }
        const auto& modules = std::get<curlee::resolver::ResolvedModules>(resolved);
        const curlee::parser::Function* calc = modules.registry.lookup("dep", "calc");
        if (calc == nullptr)
        {
            fail("expected dep.calc in the registry");
        }
        if (calc->requires_clauses.size() != 1 || calc->ensures.size() != 1)
        {
            fail("expected retained requires and ensures for dep.calc");
        }
        if (!calc->fuel_bound.has_value())
        {
            fail("expected retained fuel bound for dep.calc");
        }
        if (modules.registry.lookup("dep", "missing") != nullptr ||
            modules.registry.lookup("nope", "calc") != nullptr)
        {
            fail("expected registry lookup to miss unknown names");
        }
    }

    // The plain resolve overload keeps working on the same program.
    {
        const std::string entry = "import dep;\n\nfn main() -> Int {\n  return 0;\n}\n";
        const curlee::source::SourceFile file{(root / "main.curlee").string(), entry};
        const auto resolved = curlee::resolver::resolve(
            parse_ok(entry), file, std::optional<fs::path>(root));
        if (!std::holds_alternative<curlee::resolver::Resolution>(resolved))
        {
            fail("expected plain resolution to succeed");
        }
    }

    // An interface for a module that was never imported is rejected.
    {
        const std::string entry = "import dep;\n\ninterface nope {\n"
                                  "  fn f() -> Int;\n"
                                  "}\n\nfn main() -> Int {\n  return 0;\n}\n";
        const curlee::source::SourceFile file{(root / "main.curlee").string(), entry};
        const auto resolved = curlee::resolver::resolve_with_registry(
            parse_ok(entry), file, std::optional<fs::path>(root));
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&resolved);
        if (diags == nullptr ||
            !has_message(*diags, "unknown module in interface declaration: 'nope'"))
        {
            fail("expected unknown-module interface diagnostic");
        }
    }

    // A single-segment alias names the same module as its full path.
    {
        const std::string entry = "import dep as d;\n\ninterface d {\n"
                                  "  fn calc(x: Int) -> Int;\n"
                                  "}\n\nfn main() -> Int {\n  return 0;\n}\n";
        const curlee::source::SourceFile file{(root / "main.curlee").string(), entry};
        const auto resolved = curlee::resolver::resolve_with_registry(
            parse_ok(entry), file, std::optional<fs::path>(root));
        if (!std::holds_alternative<curlee::resolver::ResolvedModules>(resolved))
        {
            fail("expected aliased interface to resolve");
        }
    }

    // A main entry is meaningless (imported modules cannot define main).
    {
        const std::string entry = "import dep;\n\ninterface dep {\n"
                                  "  fn main() -> Int;\n"
                                  "}\n\nfn main() -> Int {\n  return 0;\n}\n";
        const curlee::source::SourceFile file{(root / "main.curlee").string(), entry};
        const auto resolved = curlee::resolver::resolve_with_registry(
            parse_ok(entry), file, std::optional<fs::path>(root));
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&resolved);
        if (diags == nullptr ||
            !has_message(*diags, "interface entries cannot declare 'main'"))
        {
            fail("expected main-entry interface diagnostic");
        }
    }

    // A multi-segment unknown module skips the alias lookup (issue #265):
    // only single-segment paths can be aliases.
    {
        const std::string entry = "import dep;\n\ninterface nope.nope2 {\n"
                                  "  fn f() -> Int;\n"
                                  "}\n\nfn main() -> Int {\n  return 0;\n}\n";
        const curlee::source::SourceFile file{(root / "main.curlee").string(), entry};
        const auto resolved = curlee::resolver::resolve_with_registry(
            parse_ok(entry), file, std::optional<fs::path>(root));
        const auto* diags =
            std::get_if<std::vector<curlee::diag::Diagnostic>>(&resolved);
        if (diags == nullptr ||
            !has_message(*diags,
                         "unknown module in interface declaration: 'nope.nope2'"))
        {
            fail("expected multi-segment unknown-module interface diagnostic");
        }
    }

    std::cout << "OK\n";
    return 0;
}
