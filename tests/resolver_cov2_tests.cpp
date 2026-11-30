// SPDX-License-Identifier: Apache-2.0
//
// Coverage round 2 for src/resolver/resolver.cpp: state declarations,
// interfaces (with entries, unknown modules, `main` entries), equiv
// declarations, `modifies` clauses (ok / unknown / const / extern /
// phys-range), fuel bounds, parameter refinements, full-path qualified
// uses plus unknown-member errors, forged BoxNew null children, and
// `old(...)` outside `ensures`.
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
#include <utility>
#include <variant>
#include <vector>

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

curlee::parser::Program parse_ok(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
    {
        fail("lex failed");
    }
    auto parsed = curlee::parser::parse(
        std::get<std::vector<curlee::lexer::Token>>(lexed));
    if (!std::holds_alternative<curlee::parser::Program>(parsed))
    {
        const auto& ds =
            std::get<std::vector<curlee::diag::Diagnostic>>(parsed);
        fail("parse failed: " +
             (ds.empty() ? std::string("?") : ds.front().message));
    }
    return std::get<curlee::parser::Program>(std::move(parsed));
}

void expect_ok_src(const std::string& src, const std::string& what)
{
    const auto program = parse_ok(src);
    const auto res = curlee::resolver::resolve(program);
    if (!std::holds_alternative<curlee::resolver::Resolution>(res))
    {
        const auto& ds =
            std::get<std::vector<curlee::diag::Diagnostic>>(res);
        fail("expected resolve ok for " + what + ": " +
             (ds.empty() ? std::string("?") : ds.front().message));
    }
}

void expect_err_src(const std::string& src, const std::string& needle,
                    const std::string& what)
{
    const auto program = parse_ok(src);
    const auto res = curlee::resolver::resolve(program);
    if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(res))
    {
        fail("expected resolve error for " + what);
    }
    const auto& ds = std::get<std::vector<curlee::diag::Diagnostic>>(res);
    bool found = false;
    for (const auto& d : ds)
    {
        if (d.message.find(needle) != std::string::npos)
        {
            found = true;
        }
    }
    if (!found)
    {
        fail("wrong diagnostic for " + what + ": '" +
             (ds.empty() ? std::string("?") : ds.front().message) +
             "' (want '" + needle + "')");
    }
}

std::filesystem::path make_temp_dir(const std::string& stem)
{
    const auto dir = std::filesystem::temp_directory_path() /
                     ("curlee_resolver_cov2_" + stem + "_" +
                      std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

void write_file(const std::filesystem::path& path, const std::string& text)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
}

void check_state_decl()
{
    expect_ok_src("state File { Open, Closed }\n"
                  "fn main() -> Int { return 0; }\n",
                  "state declaration");
}

void check_modifies_ok()
{
    expect_ok_src("static a: Int = 0;\n"
                  "fn bump() -> Int [ modifies a; ] { a = 1; return a; }\n"
                  "fn main() -> Int { return bump(); }\n",
                  "modifies ok");
}

void check_modifies_errors()
{
    expect_err_src("static a: Int = 0;\n"
                   "fn f() -> Int [ modifies nosuch; ] { return 0; }\n"
                   "fn main() -> Int { return 0; }\n",
                   "is not a static", "modifies unknown static");
    expect_err_src("const C: [Int; 2] = [3, 4];\n"
                   "fn f() -> Int [ modifies C; ] { return 0; }\n"
                   "fn main() -> Int { return 0; }\n",
                   "is a constant and cannot be modified",
                   "modifies const static");
    expect_err_src("extern static e: Int = 0;\n"
                   "static plain: Int = 0;\n"
                   "extern fn ef() -> Int [ modifies plain; ];\n"
                   "fn main() -> Int { return 0; }\n",
                   "an extern fn can only modify extern statics",
                   "extern modifies non-extern");
    expect_ok_src("extern static e: Int = 0;\n"
                  "extern fn ef() -> Int [ modifies e; ];\n"
                  "fn main() -> Int { return 0; }\n",
                  "extern modifies extern");
}

void check_phys_range()
{
    // Well-formed interval resolves; an inverted one is rejected here so
    // later passes can rely on `end >= start`.
    expect_ok_src("extern static e: Int = 0;\n"
                  "extern fn ef() -> Int [ modifies phys[0x1000..0x2000]; ];\n"
                  "fn main() -> Int { return 0; }\n",
                  "phys range ok");
    expect_err_src("extern static e: Int = 0;\n"
                   "extern fn ef() -> Int [ modifies phys[0x2000..0x1000]; ];\n"
                   "fn main() -> Int { return 0; }\n",
                   "physical range end is before its start",
                   "inverted phys range");
}

void check_fuel_and_refinements()
{
    expect_ok_src("fn daw(n: Int where n >= 0) -> Int [\n"
                  "  fuel 20 * n + 20;\n"
                  "] { return n; }\n"
                  "fn main() -> Int { return daw(3); }\n",
                  "fuel bound and param refinement");
    expect_err_src("fn daw(n: Int where n >= 0) -> Int { return n; }\n"
                   "fn daw(n: Int) -> Int { return n; }\n"
                   "fn main() -> Int { return 0; }\n",
                   "duplicate function", "duplicate function");
}

void check_let_refinement()
{
    expect_ok_src("fn main() -> Int {\n"
                  "  let x: Int where x >= 0 = 3;\n"
                  "  return x;\n}\n",
                  "let refinement");
}

void check_old_in_requires()
{
    expect_err_src("fn f(x: Int) -> Int [\n"
                   "  requires old(x) == 0;\n"
                   "] { return x; }\n"
                   "fn main() -> Int { return f(0); }\n",
                   "old() is only allowed in an 'ensures' clause",
                   "old in requires");
    expect_ok_src("fn f(x: Int) -> Int [\n"
                  "  ensures old(x) == x;\n"
                  "] { return x; }\n"
                  "fn main() -> Int { return f(0); }\n",
                  "old in ensures");
}

void check_equivs()
{
    expect_ok_src("fn f() -> Int { return 1; }\n"
                  "fn main() -> Int { return 0; }\n"
                  "equiv f == main;\n",
                  "equiv declarations");
    expect_err_src("fn f() -> Int { return 1; }\n"
                   "fn main() -> Int { return 0; }\n"
                   "equiv f == nosuchfn;\n",
                   "unknown name", "equiv unknown name");
}

void check_interfaces()
{
    const auto dir = make_temp_dir("iface");
    const auto depdir = dir / "dep";
    write_file(depdir / "vec.curlee",
               "struct Pair { x: Int; y: Int; }\n"
               "enum Color { Red; Blue; }\n"
               "fn get_int(v: Int) -> Int { return v; }\n");
    const std::string src =
        "import dep.vec;\n"
        "interface dep.vec {\n"
        "  fn get_int(v: Int) -> Int;\n"
        "}\n"
        "fn main() -> Int { return dep.vec.get_int(1); }\n";
    const auto program = parse_ok(src);
    const curlee::source::SourceFile file{
        .path = (dir / "main.curlee").string(), .contents = src};
    const auto res = curlee::resolver::resolve(program, file);
    if (!std::holds_alternative<curlee::resolver::Resolution>(res))
    {
        const auto& ds =
            std::get<std::vector<curlee::diag::Diagnostic>>(res);
        fail("expected interface resolve ok: " +
             (ds.empty() ? std::string("?") : ds.front().message));
    }
    // Unknown member through a qualified path.
    {
        const std::string bad =
            "import dep.vec;\n"
            "fn main() -> Int { return dep.vec.missing(1); }\n";
        const auto badprog = parse_ok(bad);
        const curlee::source::SourceFile badfile{
            .path = (dir / "bad.curlee").string(), .contents = bad};
        const auto badres = curlee::resolver::resolve(badprog, badfile);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                badres))
        {
            fail("expected unknown qualified member error");
        }
    }
    // Unknown module in the interface declaration.
    expect_err_src("interface nope { fn get(x: Int) -> Int; }\n"
                   "fn main() -> Int { return 0; }\n",
                   "unknown module in interface declaration: 'nope'",
                   "interface unknown module");
    // `main` cannot be an interface entry.
    {
        const std::string srcmain =
            "import dep.vec;\n"
            "interface dep.vec {\n"
            "  fn main() -> Int;\n"
            "}\n"
            "fn main() -> Int { return 0; }\n";
        const auto mainprog = parse_ok(srcmain);
        const curlee::source::SourceFile mainfile{
            .path = (dir / "main2.curlee").string(), .contents = srcmain};
        const auto mainres = curlee::resolver::resolve(mainprog, mainfile);
        if (!std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(
                mainres))
        {
            fail("expected interface main entry error");
        }
        const auto& ds =
            std::get<std::vector<curlee::diag::Diagnostic>>(mainres);
        if (ds.empty() ||
            ds.front().message.find("interface entries cannot declare 'main'") ==
                std::string::npos)
        {
            fail("wrong interface-main diagnostic");
        }
    }
}

void check_forged_box_new_nulls()
{
    using namespace curlee::parser;
    const curlee::source::SourceFile file{.path = "boxnull.curlee",
                                          .contents = ""};
    auto wrap_expr = [](auto node)
    {
        Expr e;
        e.node = std::move(node);
        return e;
    };
    auto resolves = [&](Program prog, const char* what)
    {
        const auto res = curlee::resolver::resolve(prog, file);
        if (!std::holds_alternative<curlee::resolver::Resolution>(res))
        {
            fail(std::string("expected forged box_new resolve ok: ") + what);
        }
    };
    auto program_with = [&](Expr inner)
    {
        Program prog;
        Function fn;
        fn.name = "main";
        Stmt stmt;
        stmt.node = ExprStmt{std::move(inner)};
        fn.body.stmts.push_back(std::move(stmt));
        prog.functions.push_back(std::move(fn));
        return prog;
    };
    // Both children null.
    resolves(program_with(wrap_expr(BoxNewExpr{})), "both null");
    // Length set, initial null.
    {
        BoxNewExpr box;
        Expr len;
        len.node = IntExpr{.lexeme = "3"};
        box.length = std::make_unique<Expr>(std::move(len));
        resolves(program_with(wrap_expr(std::move(box))), "initial null");
    }
    // Initial set, length null.
    {
        BoxNewExpr box;
        Expr init;
        init.node = IntExpr{.lexeme = "7"};
        box.initial = std::make_unique<Expr>(std::move(init));
        resolves(program_with(wrap_expr(std::move(box))), "length null");
    }
}

} // namespace

int main()
{
    check_state_decl();
    check_modifies_ok();
    check_modifies_errors();
    check_phys_range();
    check_fuel_and_refinements();
    check_let_refinement();
    check_old_in_requires();
    check_equivs();
    check_interfaces();
    check_forged_box_new_nulls();
    std::cout << "resolver_cov2_tests: all passed\n";
    return 0;
}
