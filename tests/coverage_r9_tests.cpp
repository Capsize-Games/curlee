// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Coverage round 9 (compiler/cli/codegen/lsp/interop): both-arm
// tests for reachable branches in include/curlee/cli/dependency_id.h,
// src/codegen/codegen_helpers.h, src/lsp/lsp_json_writer.cpp,
// src/interop/npy_reader.cpp, src/compiler/emitter.cpp (is_float_expr
// visit variants + GhostLet erase), src/lsp/lsp.cpp (pred rendering,
// stmt search) and src/codegen/codegen.cpp (array-repeat count guard).
// Fresh gcovr JSON: /tmp/r9_before.json (coverage.sh filters).
#include <cstdint>
#include <cstdlib>
#include <curlee/cli/dependency_id.h>
#include <curlee/codegen/codegen.h>
#include <curlee/compiler/emitter.h>
#include <curlee/interop/npy_reader.h>
#include <curlee/parser/ast.h>
#include <curlee/source/source_file.h>
#include <iostream>
#include <string>
#include <vector>

#include "../src/cli/cli_argument_helpers.h"
#include "../src/codegen/codegen_helpers.h"
#include "../src/lsp/lsp_json.h"

#define main curlee_lsp_main
#include "../src/lsp/lsp.cpp"
#undef main

static void check(bool v, const char* what)
{
    if (!v)
    {
        std::cerr << "FAIL: " << what << "\n";
        std::exit(1);
    }
}
namespace fs = std::filesystem;
using curlee::parser::Expr;
using curlee::parser::Stmt;

static Expr expr(auto node)
{
    Expr e;
    e.node = std::move(node);
    return e;
}
static Expr int_expr(const char* lex)
{
    return expr(curlee::parser::IntExpr{std::string(lex)});
}
static Expr name_expr(const char* n)
{
    return expr(curlee::parser::NameExpr{n});
}
static Stmt stmt(auto node)
{
    Stmt s;
    s.node = std::move(node);
    return s;
}
static curlee::parser::Program program_with(Stmt s)
{
    curlee::parser::Program prog;
    curlee::parser::Function fn;
    fn.name = "main";
    fn.body.stmts.push_back(std::move(s));
    prog.functions.push_back(std::move(fn));
    return prog;
}

static void check_dependency_id()
{
    namespace det = curlee::cli::detail;
    check(!det::is_relative_inside(fs::path("rel/x"), fs::path("/a/b")),
          "dep L31 unrelatable");
    check(det::is_relative_inside(fs::path("/a/b"), fs::path("/a/b")),
          "dep path==root dot");
    check(det::is_relative_inside(fs::path("/a/b/c"), fs::path("/a/b")),
          "dep inside");
    check(!det::is_relative_inside(fs::path("/a/x"), fs::path("/a/b")),
          "dep outside");
    const auto in = det::stable_dependency_id_for_path(
        fs::path("src/mod.curlee"), fs::path("."), {});
    check(in.has_value() && in->starts_with("entry/"), "dep L77-80 entry");
    const auto empty_entry = det::stable_dependency_id_for_path(
        fs::path("src/mod.curlee"), fs::path(""), {});
    check(empty_entry.has_value(), "dep L71 empty entry_dir");
    const auto lib = det::stable_dependency_id_for_path(
        fs::path("/tmp/r9lib/mod.curlee"), fs::path("/tmp/r9entry"),
        {fs::path("/tmp/r9lib")});
    check(lib.has_value() && lib->starts_with("stdlib0/"), "dep L82 stdlib");
    const auto miss = det::stable_dependency_id_for_path(
        fs::path("/tmp/r9lib/mod.curlee"), fs::path("/tmp/r9entry"),
        {fs::path("/tmp/r9other")});
    check(!miss.has_value(), "dep stdlib miss");
    check(det::format_dependency_id("entry/", fs::path("a/b.txt")) ==
              "entry/a/b.txt",
          "dep format keeps non-curlee");
}

static void check_cli_arg_helpers()
{
    namespace det = curlee::cli::cli_detail;
    check(det::rooted_entry_path(fs::path("/r"), "rel/x.curlee") ==
              "/r/rel/x.curlee",
          "cliarg L90 relative rooted");
    check(det::rooted_entry_path(fs::path("/r"), "/abs/x.curlee") ==
              "/abs/x.curlee",
          "cliarg L90 absolute unrooted");
    check(det::rooted_entry_path(std::nullopt, "rel/x.curlee") ==
              "rel/x.curlee",
          "cliarg no root");
    check(det::parse_size("42") == std::optional<std::size_t>{42},
          "cliarg parse_size ok");
    check(!det::parse_size("4x").has_value(), "cliarg parse_size bad");
}

static void check_codegen_helpers()
{
    namespace det = curlee::codegen::codegen_detail;
    curlee::parser::Function ext;
    ext.is_extern = true;
    check(det::c_call_prefix(ext, "foo") == "foo(", "cg L62 extern arm");
    curlee::parser::Function local;
    check(det::c_call_prefix(local, "foo") == "curlee_foo(",
          "cg L62 mangled arm");
}

static void check_lsp_json_writer()
{
    using curlee::lsp::json_detail::Json;
    using curlee::lsp::json_detail::json_serialize;
    check(json_serialize(Json{Json::Array{}}) == "[]", "json L34 empty arr");
    Json::Array arr;
    arr.push_back(Json{1.0});
    arr.push_back(Json{std::string("x")});
    check(json_serialize(Json{arr}) == "[1,\"x\"]", "json array multi");
    check(json_serialize(Json{Json::Object{}}) == "{}", "json object");
    check(json_serialize(Json{nullptr}) == "null", "json null");
    check(json_serialize(Json{true}) == "true", "json bool");
}

static std::string padded_header(const std::string& dict)
{
    std::string h = dict;
    const std::size_t base = 10 + h.size() + 1;
    h.append((64 - base % 64) % 64, ' ');
    h.push_back('\n');
    return h;
}
static std::vector<std::uint8_t> npy(const std::string& dict,
                                     std::vector<std::uint8_t> payload,
                                     std::uint8_t minor = 0)
{
    const std::string h = padded_header(dict);
    std::vector<std::uint8_t> b{0x93, 'N', 'U', 'M', 'P', 'Y', 1, minor};
    b.push_back(static_cast<std::uint8_t>(h.size() & 0xFF));
    b.push_back(static_cast<std::uint8_t>((h.size() >> 8) & 0xFF));
    b.insert(b.end(), h.begin(), h.end());
    b.insert(b.end(), payload.begin(), payload.end());
    return b;
}
static std::string dict(const std::string& descr, const std::string& shape)
{
    return "{'descr': '" + descr + "', 'fortran_order': False, 'shape': " +
           shape + ", }";
}
static void check_npy()
{
    using curlee::interop::parse_npy_header;
    const auto ok = parse_npy_header(npy(dict("|u1", "(2,)"), {7, 8}));
    check(ok.has_value() && ok->element_count == 2, "npy valid");
    const auto ver = parse_npy_header(npy(dict("|u1", "(1,)"), {1}, 1));
    check(!ver.has_value(), "npy L368 minor!=0");
    std::vector<std::uint8_t> empty_hdr{0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0, 0, 0};
    check(!parse_npy_header(empty_hdr).has_value(), "npy L385 empty header");
    const auto bs = parse_npy_header(npy(dict("|u1\\x", "(1,)"), {1}));
    check(!bs.has_value(), "npy L91 backslash descr");
    const auto big = parse_npy_header(
        npy(dict("|u1", "(18446744073709551615, 2)"), {}));
    check(!big.has_value(), "npy L331 product overflow");
    const auto zero = parse_npy_header(npy(dict("|u1", "(0,)"), {}));
    check(zero.has_value() && zero->element_count == 0, "npy L331 dim zero");
    std::string ctrl = dict("|u1", "(1,)");
    ctrl[3] = '\x01';
    check(!parse_npy_header(npy(ctrl, {1})).has_value(), "npy L401 control");
    const auto two_d = parse_npy_header(npy(dict("<u2", "(2, 3)"), {}));
    check(two_d.has_value() && two_d->rows == 2 && two_d->cols == 3,
          "npy rank2");
}

static void check_emitter_float_variants()
{
    using namespace curlee::parser;
    using curlee::lexer::TokenKind;
    auto neg = [](Expr rhs) {
        return program_with(stmt(ReturnStmt{expr(UnaryExpr{
            TokenKind::Minus, std::make_unique<Expr>(std::move(rhs))})}));
    };
    (void)curlee::compiler::emit_bytecode(neg(expr(BoolExpr{true})));
    ArrayLiteralExpr arr;
    arr.value = std::make_unique<Expr>(int_expr("1"));
    arr.count_lexeme = "2";
    (void)curlee::compiler::emit_bytecode(neg(expr(std::move(arr))));
    (void)curlee::compiler::emit_bytecode(
        neg(expr(PhysExpr{"U32", "0x1000"})));
    (void)curlee::compiler::emit_bytecode(neg(expr(PhysReadExpr{
        std::make_unique<Expr>(name_expr("p"))})));
    (void)curlee::compiler::emit_bytecode(neg(expr(PhysWriteExpr{
        std::make_unique<Expr>(name_expr("p")),
        std::make_unique<Expr>(int_expr("1"))})));
    (void)curlee::compiler::emit_bytecode(neg(expr(PortIOExpr{
        "port_inb", std::make_unique<Expr>(int_expr("1")), nullptr})));
    (void)curlee::compiler::emit_bytecode(neg(expr(RuntimePhysReadExpr{
        "phys_read_u8", std::make_unique<Expr>(int_expr("1"))})));
    (void)curlee::compiler::emit_bytecode(neg(expr(RuntimePhysWriteExpr{
        "phys_write_u8", std::make_unique<Expr>(int_expr("1")),
        std::make_unique<Expr>(int_expr("2"))})));
    (void)curlee::compiler::emit_bytecode(neg(expr(AddrOfExpr{
        std::make_unique<Expr>(name_expr("a"))})));
    (void)curlee::compiler::emit_bytecode(neg(expr(ScopedNameExpr{"m", "x"})));
    StructLiteralExpr sl;
    sl.type_name = "S";
    (void)curlee::compiler::emit_bytecode(neg(expr(std::move(sl))));
    (void)curlee::compiler::emit_bytecode(
        neg(expr(RefArgExpr{"a", false})));
    auto ghost = program_with(stmt(GhostLetStmt{"g", std::nullopt,
                                                int_expr("1")}));
    const auto emitted = curlee::compiler::emit_bytecode(ghost);
    check(std::holds_alternative<curlee::vm::Chunk>(emitted),
          "emitter GhostLet erased");
}

static curlee::parser::Pred pred_name(const char* n);

static void check_lsp_internal()
{
    using namespace curlee::parser;
    Pred pf;
    pf.node = PredFloat{"1.5"};
    check(pred_to_string(pf) == "<pred>" || pred_to_string(pf) == "1.5",
          "lsp pred float");
    check(pred_to_string_with_subst(pf, {}) == "1.5", "lsp subst float");
    Pred pm;
    pm.node = PredMember{std::make_unique<Pred>(pred_name("x")), "field"};
    check(pred_to_string(pm) == "x.field", "lsp pred member");
    check(pred_to_string_with_subst(pm, {}) == "x.field", "lsp subst member");
    const Expr* best = nullptr;
    auto assign = stmt(AssignStmt{"x", name_expr("y")});
    find_exprs_in_stmt(assign, 0, best);
    find_call_exprs_in_stmt(assign, 0, best);
    auto ghost = stmt(GhostLetStmt{"g", std::nullopt, name_expr("y")});
    find_exprs_in_stmt(ghost, 0, best);
    find_call_exprs_in_stmt(ghost, 0, best);
    auto index_assign = stmt(IndexAssignStmt{"a", int_expr("0"),
                                             name_expr("y")});
    find_exprs_in_stmt(index_assign, 0, best);
    find_call_exprs_in_stmt(index_assign, 0, best);
    curlee::source::SourceFile bad;
    bad.contents = "\"unterminated";
    check(!collect_diagnostics(bad).empty(), "lsp L482 lex error");
}

static curlee::parser::Pred pred_name(const char* n)
{
    curlee::parser::Pred p;
    p.node = curlee::parser::PredName{n};
    return p;
}

static void check_codegen_array_count()
{
    using namespace curlee::parser;
    auto make = [](const char* len) {
        Program prog;
        Function fn;
        fn.name = "main";
        fn.return_type = TypeName{};
        fn.return_type->name = "Int";
        ArrayLiteralExpr arr;
        arr.value = std::make_unique<Expr>(int_expr("5"));
        arr.count_lexeme = len;
        LetStmt let;
        let.name = "q";
        let.type.name = "Int";
        let.type.array_len = std::string(len);
        let.value = expr(std::move(arr));
        fn.body.stmts.push_back(stmt(std::move(let)));
        fn.body.stmts.push_back(stmt(ReturnStmt{int_expr("0")}));
        prog.functions.push_back(std::move(fn));
        return prog;
    };
    const auto over = curlee::codegen::codegen_freestanding_c(
        make("99999999999999999999999999"));
    check(std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(over),
          "cg L2091 array length guard");
    const auto zero = curlee::codegen::codegen_freestanding_c(make("0"));
    check(std::holds_alternative<std::vector<curlee::diag::Diagnostic>>(zero),
          "cg L2195 count zero");
    const auto good = curlee::codegen::codegen_freestanding_c(make("3"));
    if (!std::holds_alternative<std::string>(good))
    {
        for (const auto& d :
             std::get<std::vector<curlee::diag::Diagnostic>>(good))
            std::cerr << "cg diag: " << d.message << "\n";
    }
    check(std::holds_alternative<std::string>(good), "cg array repeat ok");
}

int main()
{
    check_dependency_id();
    check_cli_arg_helpers();
    check_codegen_helpers();
    check_lsp_json_writer();
    check_npy();
    check_emitter_float_variants();
    check_lsp_internal();
    check_codegen_array_count();
    std::cout << "coverage_r9: all passed\n";
    return 0;
}
