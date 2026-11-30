// SPDX-License-Identifier: Apache-2.0
// Coverage round 10 (FINAL residual, cli/lsp/interop + remaining):
// reachable arms in src/cli/cli_impl.ipp (deps lockfile pins, build
// --link runtime lookup, --define names), include/curlee/cli/
// dependency_id.h, src/resolver/resolver.cpp (null children,
// invariant scopes), src/resolver/module_loader.cpp (ambiguous
// import hint), src/resolver/ingest.cpp (path_within prefix arm),
// src/interop/npy_reader.cpp (dict-parser / sanitize / decode
// guards) and include/curlee/parser/ast_walk.h (every Expr
// alternative walked). Fresh gcovr: /tmp/r10.json (coverage.sh
// filters, no rebuild before this round).
#include <cstdint>
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <curlee/cli/dependency_id.h>
#include <curlee/interop/npy_reader.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/parser/parser.h>
#include <curlee/resolver/module_loader.h>
#include <curlee/resolver/resolver.h>
#include <curlee/source/source_file.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "../src/cli/cli_argument_helpers.h"

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static void expect(bool ok, const char* what)
{
    if (!ok)
        fail(what);
}
static fs::path temp_path(const std::string& name)
{
    return fs::temp_directory_path() / name;
}
static void write_text_file(const fs::path& path, const std::string& text)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        fail("write failed: " + path.string());
    out << text;
}
static std::string slurp(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        fail("slurp failed: " + path.string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
static int run_cli_capture(const std::vector<std::string>& storage,
                           std::string& out, std::string& err)
{
    std::ostringstream co, ce;
    auto* oo = std::cout.rdbuf(co.rdbuf());
    auto* oe = std::cerr.rdbuf(ce.rdbuf());
    std::vector<std::string> args = storage;
    std::vector<char*> argv;
    for (auto& s : args)
        argv.push_back(s.data());
    const int rc = curlee::cli::run(static_cast<int>(argv.size()),
                                    argv.data());
    std::cout.rdbuf(oo);
    std::cerr.rdbuf(oe);
    out = co.str();
    err = ce.str();
    return rc;
}
static void expect_contains(const std::string& hay, const char* needle,
                            const char* what)
{
    if (hay.find(needle) == std::string::npos)
        fail(std::string(what) + " missing '" + needle + "': " + hay);
}

static void check_dependency_id()
{
    namespace det = curlee::cli::detail;
    // stdlib_dependency_id: second root hits, no root hits.
    const auto hit = det::stdlib_dependency_id(
        fs::path("/tmp/r10mod.curlee"),
        {fs::path("/nonexistent-r10-root"), fs::path("/tmp")});
    expect(hit.has_value() && hit->starts_with("stdlib1/"),
           "stdlib index1 hit");
    const auto miss = det::stdlib_dependency_id(
        fs::path("/tmp/r10mod.curlee"), {fs::path("/nonexistent-r10")});
    expect(!miss.has_value(), "stdlib miss");
    expect(det::stable_dependency_id_for_path(
               fs::path("a/b.curlee"), fs::path("."), {})
               .has_value(),
           "stable entry id");
}

static void check_cli_arg_helpers()
{
    namespace det = curlee::cli::cli_detail;
    expect(det::rooted_entry_path(fs::path("/r"), "rel/x.curlee") ==
               "/r/rel/x.curlee",
           "rooted relative");
    expect(det::rooted_entry_path(fs::path("/r"), "/abs/x.curlee") ==
               "/abs/x.curlee",
           "rooted absolute passthrough");
    expect(det::rooted_entry_path(std::nullopt, "rel/x.curlee") ==
               "rel/x.curlee",
           "unrooted relative");
    expect(det::parse_size("7") == std::optional<std::size_t>{7},
           "parse_size ok");
    expect(!det::parse_size("x").has_value(), "parse_size bad");
}

static curlee::parser::Expr expr(auto node)
{
    curlee::parser::Expr e;
    e.node = std::move(node);
    return e;
}
static std::unique_ptr<curlee::parser::Expr> box(auto node)
{
    return std::make_unique<curlee::parser::Expr>(expr(std::move(node)));
}
static curlee::parser::Expr leaf_int()
{
    return expr(curlee::parser::IntExpr{"1"});
}

static void check_ast_walk()
{
    using namespace curlee::parser;
    int visits = 0;
    auto visit = [&](const Expr&) { ++visits; };
    auto walk = [&](Expr e) {
        visits = 0;
        for_each_subexpr(e, visit);
        return visits;
    };
    expect(walk(leaf_int()) == 1, "walk Int");
    expect(walk(expr(FloatExpr{"1.5"})) == 1, "walk Float");
    expect(walk(expr(BoolExpr{true})) == 1, "walk Bool");
    expect(walk(expr(StringExpr{"\"hi\""})) == 1, "walk String");
    expect(walk(expr(NameExpr{"x"})) == 1, "walk Name");
    expect(walk(expr(ScopedNameExpr{"a", "b"})) == 1, "walk Scoped");
    expect(walk(expr(PhysExpr{"U32", "4096"})) == 1, "walk Phys");
    expect(walk(expr(RefArgExpr{"a", true})) == 1, "walk RefArg");
    expect(walk(expr(UnaryExpr{curlee::lexer::TokenKind::Minus,
                               box(IntExpr{"1"})})) == 2,
           "walk Unary");
    expect(walk(expr(BinaryExpr{curlee::lexer::TokenKind::Plus,
                                box(IntExpr{"1"}),
                                box(IntExpr{"2"})})) == 3,
           "walk Binary");
    CallExpr call;
    call.callee = box(NameExpr{"f"});
    call.args.push_back(leaf_int());
    call.args.push_back(leaf_int());
    expect(walk(expr(std::move(call))) == 4, "walk Call");
    expect(walk(expr(MemberExpr{box(NameExpr{"a"}), "x"})) == 2,
           "walk Member");
    expect(walk(expr(GroupExpr{box(IntExpr{"1"})})) == 2, "walk Group");
    expect(walk(expr(IndexExpr{box(NameExpr{"a"}),
                               box(IntExpr{"0"})})) == 3,
           "walk Index");
    StructLiteralExpr lit;
    lit.type_name = "S";
    StructLiteralExprField with;
    with.name = "x";
    with.value = box(IntExpr{"1"});
    lit.fields.push_back(std::move(with));
    StructLiteralExprField without;
    without.name = "y";
    lit.fields.push_back(std::move(without));
    expect(walk(expr(std::move(lit))) == 2, "walk StructLiteral");
    expect(walk(expr(PhysReadExpr{box(NameExpr{"p"})})) == 2,
           "walk PhysRead");
    expect(walk(expr(PhysWriteExpr{box(NameExpr{"p"}),
                                   box(IntExpr{"1"})})) == 3,
           "walk PhysWrite");
    PortIOExpr port;
    port.op = "port_outb";
    port.port = box(IntExpr{"1"});
    port.value = box(IntExpr{"2"});
    expect(walk(expr(std::move(port))) == 3, "walk PortIO value");
    PortIOExpr port_in;
    port_in.op = "port_inb";
    port_in.port = box(IntExpr{"1"});
    expect(walk(expr(std::move(port_in))) == 2, "walk PortIO null");
    RuntimePhysReadExpr rpr;
    rpr.op = "phys_read_u8";
    rpr.addr = box(IntExpr{"1"});
    expect(walk(expr(std::move(rpr))) == 2, "walk RuntimePhysRead");
    RuntimePhysWriteExpr rpw;
    rpw.op = "phys_write_u8";
    rpw.addr = box(IntExpr{"1"});
    rpw.value = box(IntExpr{"2"});
    expect(walk(expr(std::move(rpw))) == 3, "walk RuntimePhysWrite");
    AddrOfExpr addr;
    addr.target = box(NameExpr{"a"});
    expect(walk(expr(std::move(addr))) == 2, "walk AddrOf");
    expect(walk(expr(AddrOfExpr{})) == 1, "walk AddrOf null");
    PtrOfExpr pof;
    pof.target = box(NameExpr{"a"});
    expect(walk(expr(std::move(pof))) == 2, "walk PtrOf");
    expect(walk(expr(PtrOfExpr{})) == 1, "walk PtrOf null");
    PtrReadExpr prd;
    prd.base = box(NameExpr{"a"});
    expect(walk(expr(std::move(prd))) == 2, "walk PtrRead");
    expect(walk(expr(PtrReadExpr{})) == 1, "walk PtrRead null");
    PtrAddrExpr pad;
    pad.base = box(NameExpr{"a"});
    expect(walk(expr(std::move(pad))) == 2, "walk PtrAddr");
    expect(walk(expr(PtrAddrExpr{})) == 1, "walk PtrAddr null");
    ArrayLiteralExpr arr;
    arr.value = box(IntExpr{"7"});
    arr.list_elements.push_back(leaf_int());
    expect(walk(expr(std::move(arr))) == 3, "walk ArrayLiteral");
    ArrayLiteralExpr list;
    list.list_elements.push_back(leaf_int());
    expect(walk(expr(std::move(list))) == 2, "walk Array list");
    // BoxNew (cov5-C: the one variant this caller never visited; the
    // null arms below also drive the ast_walk.h BoxNew branch pair).
    BoxNewExpr full;
    full.element_name = "Int";
    full.length = box(IntExpr{"7"});
    full.initial = box(IntExpr{"0"});
    expect(walk(expr(std::move(full))) == 3, "walk BoxNew");
    BoxNewExpr len_only;
    len_only.element_name = "Int";
    len_only.length = box(IntExpr{"7"});
    expect(walk(expr(std::move(len_only))) == 2, "walk BoxNew length only");
    BoxNewExpr init_only;
    init_only.element_name = "Int";
    init_only.initial = box(IntExpr{"0"});
    expect(walk(expr(std::move(init_only))) == 2,
           "walk BoxNew initial only");
    expect(walk(expr(BoxNewExpr{})) == 1, "walk BoxNew empty");
}

static curlee::parser::Program program_with(auto node)
{
    curlee::parser::Program prog;
    curlee::parser::Function fn;
    fn.name = "main";
    curlee::parser::Stmt stmt;
    stmt.node = curlee::parser::ExprStmt{expr(std::move(node))};
    fn.body.stmts.push_back(std::move(stmt));
    prog.functions.push_back(std::move(fn));
    return prog;
}

static void check_resolver_null_children()
{
    using namespace curlee::parser;
    const curlee::source::SourceFile file{.path = "r10.curlee",
                                          .contents = ""};
    auto resolves = [&](Program prog) {
        const auto res = curlee::resolver::resolve(prog, file);
        expect(std::holds_alternative<curlee::resolver::Resolution>(res),
               "null-child resolve");
    };
    resolves(program_with(IndexExpr{}));
    resolves(program_with(PhysReadExpr{}));
    resolves(program_with(PhysWriteExpr{}));
    PortIOExpr port;
    port.op = "port_inb";
    resolves(program_with(std::move(port)));
    RuntimePhysReadExpr rpr;
    rpr.op = "phys_read_u8";
    resolves(program_with(std::move(rpr)));
    RuntimePhysWriteExpr rpw;
    rpw.op = "phys_write_u8";
    resolves(program_with(std::move(rpw)));
    resolves(program_with(AddrOfExpr{}));
    resolves(program_with(PtrOfExpr{}));
    resolves(program_with(PtrReadExpr{}));
    resolves(program_with(PtrAddrExpr{}));
}

static void resolve_source(const std::string& src)
{
    const auto lexed = curlee::lexer::lex(src);
    expect(std::holds_alternative<std::vector<curlee::lexer::Token>>(
               lexed),
           "invariant lex");
    const auto& toks =
        std::get<std::vector<curlee::lexer::Token>>(lexed);
    auto parsed = curlee::parser::parse(toks);
    expect(std::holds_alternative<curlee::parser::Program>(parsed),
           "invariant parse");
    const auto& prog = std::get<curlee::parser::Program>(parsed);
    const curlee::source::SourceFile file{.path = "r10.curlee",
                                          .contents = src};
    (void)curlee::resolver::resolve(prog, file);
}

static void check_resolver_invariant_scopes()
{
    // Invariant naming module state, a local, and a shadowing local.
    resolve_source(
        "static counter: Int = 0;\n"
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  while (i < 4)\n"
        "    [ invariant counter >= 0;\n"
        "      decreases 4 - i; ]\n"
        "  { i = i + 1; }\n"
        "  return i;\n}\n");
    resolve_source(
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  while (i < 4)\n"
        "    [ invariant i >= 0;\n"
        "      decreases 4 - i; ]\n"
        "  { i = i + 1; }\n"
        "  return i;\n}\n");
    resolve_source(
        "static a: [Int; 2] = [1, 2] invariant a;\n"
        "fn main() -> Int { return a[0]; }\n");
    resolve_source(
        "static i: Int = 0;\n"
        "fn main() -> Int {\n"
        "  let i: Int = 0;\n"
        "  while (i < 4)\n"
        "    [ invariant i >= 0;\n"
        "      decreases 4 - i; ]\n"
        "  { i = i + 1; }\n"
        "  return i;\n}\n");
}

static void check_module_loader()
{
    const fs::path dir = temp_path("curlee_r10_ambiguous");
    fs::remove_all(dir);
    write_text_file(dir / "a" / "lib" / "b.curlee",
                    "fn two() -> Int { return 2; }\n");
    write_text_file(dir / "b" / "lib" / "b.curlee",
                    "fn two() -> Int { return 2; }\n");
    curlee::resolver::ModuleSearchOptions opts;
    opts.importing_file_dir = dir / "a";
    opts.entry_dir = dir / "b";
    const auto res = curlee::resolver::resolve_module_path(
        {"lib", "b"}, opts);
    expect(!res.has_value(), "ambiguous import rejected");
    bool hint = false;
    for (const auto& note : res.error().notes)
        if (note.message.find("remove/rename") != std::string::npos)
            hint = true;
    expect(hint, "ambiguous hint note");
    fs::remove_all(dir);
}

static std::string padded_header(const std::string& dict)
{
    std::string header = dict;
    const std::size_t base = 10 + header.size() + 1;
    header.append((64 - base % 64) % 64, ' ');
    header.push_back('\n');
    return header;
}
static std::vector<std::uint8_t> npy_file(const std::string& dict,
                                          std::vector<std::uint8_t> payload)
{
    const std::string header = padded_header(dict);
    std::vector<std::uint8_t> bytes{0x93, 'N', 'U', 'M', 'P', 'Y', 1, 0};
    bytes.push_back(static_cast<std::uint8_t>(header.size() & 0xFF));
    bytes.push_back(
        static_cast<std::uint8_t>((header.size() >> 8) & 0xFF));
    bytes.insert(bytes.end(), header.begin(), header.end());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}
static std::string dict_of(const std::string& descr,
                           const std::string& shape,
                           const std::string& fortran = "False")
{
    return "{'descr': '" + descr + "', 'fortran_order': " + fortran +
           ", 'shape': " + shape + ", }";
}
static void expect_npy_error(const std::vector<std::uint8_t>& bytes,
                             const char* needle, const char* what)
{
    const auto header = curlee::interop::parse_npy_header(bytes);
    if (header.has_value())
        fail(std::string(what) + ": expected header error");
    if (header.error().find(needle) == std::string::npos)
        fail(std::string(what) + ": missing '" + needle +
             "' in: " + header.error());
}

static void check_npy()
{
    using curlee::interop::NpyHeader;
    // sanitize_for_diagnostic via unsupported descr: printable,
    // backslash and >=0x7F bytes are escaped/kept per the sanitizer.
    std::string descr = "x\\y";
    descr.push_back(static_cast<char>(0x80));
    descr += "z";
    expect_npy_error(npy_file(dict_of(descr, "(1,)"), {0}),
                     "unsupported", "descr sanitize");
    // Unknown key is sanitized into the diagnostic.
    expect_npy_error(
        npy_file("{'descr': '|u1', 'fortran_order': False, "
                 "'shape': (1,), 'bogus': 1}",
                 {0}),
        "unknown key", "unknown key sanitize");
    // DEL byte in the header is a control character (0x7F arm).
    std::string with_del = dict_of("|u1", "(1,)");
    with_del.insert(with_del.find("|u1"), 1,
                    static_cast<char>(0x7F));
    expect_npy_error(npy_file(with_del, {0}), "control character",
                     "DEL control");
    // Unterminated quoted descr runs to the end of the header text.
    expect_npy_error(
        npy_file("{'descr': 'abc", {}), "bad 'descr'", "unterminated");
    // fortran_order word: digit/underscore word chars, then a
    // non-word first character (empty word).
    expect_npy_error(npy_file(dict_of("|u1", "(1,)", "F4lse_9"), {0}),
                     "fortran_order", "word chars");
    expect_npy_error(npy_file(dict_of("|u1", "(1,)", "'x'"), {0}),
                     "fortran_order", "empty word");
    expect_npy_error(npy_file(dict_of("|u1", "(1,)", "9lives"), {0}),
                     "fortran_order", "word digit first");
    expect_npy_error(npy_file(dict_of("|u1", "(1,)", "_x"), {0}),
                     "fortran_order", "word underscore first");
    expect_npy_error(npy_file(dict_of("|u1", "(1,)", "{x"), {0}),
                     "fortran_order", "word past-z first");
    // Truncated shape: digits then the header simply ends mid-tuple
    // after padding is consumed as whitespace by the dict parser.
    expect_npy_error(npy_file(dict_of("|u1", "(12"), {0, 0}),
                     "shape", "truncated shape");
    // read_npy_elements guards, called directly.
    const std::vector<std::uint8_t> payload{1, 2, 3, 4};
    NpyHeader zero;
    zero.itemsize = 0;
    expect(!curlee::interop::read_npy_elements(payload, zero)
                .has_value(),
           "itemsize zero");
    NpyHeader past;
    past.itemsize = 1;
    past.payload_offset = 99;
    expect(!curlee::interop::read_npy_elements(payload, past)
                .has_value(),
           "offset past end");
    NpyHeader too_many;
    too_many.itemsize = 2;
    too_many.payload_offset = 0;
    too_many.element_count = 3;
    too_many.payload_bytes = 6;
    expect(!curlee::interop::read_npy_elements(payload, too_many)
                .has_value(),
           "element count too large");
    NpyHeader exact;
    exact.itemsize = 2;
    exact.element_count = 2;
    exact.payload_bytes = 4;
    const auto decoded =
        curlee::interop::read_npy_elements(payload, exact);
    expect(decoded.has_value() && decoded->size() == 2, "decode ok");
}

static fs::path make_entry_with_import(const std::string& name)
{
    const fs::path dir = temp_path(name);
    fs::remove_all(dir);
    write_text_file(dir / "main.curlee",
                    "import lib.a;\n"
                    "fn main() -> Int {\n"
                    "  return lib.a.one();\n}\n");
    write_text_file(dir / "lib" / "a.curlee",
                    "fn one() -> Int { return 1; }\n");
    return dir;
}

static void check_cli_deps_lockfiles()
{
    const fs::path dir = make_entry_with_import("curlee_r10_deps");
    const fs::path entry = dir / "main.curlee";
    const fs::path lock = dir / "deps.lock";
    std::string out, err;
    int rc = run_cli_capture(
        {"curlee", "deps", "lock", entry.string(), lock.string()}, out,
        err);
    expect(rc == 0, "deps lock writes");
    const std::string valid = slurp(lock);
    rc = run_cli_capture(
        {"curlee", "deps", "verify", entry.string(), lock.string()},
        out, err);
    expect(rc == 0, "deps verify ok");
    auto verify_with = [&](const std::string& text, const char* needle,
                           const char* what) {
        write_text_file(lock, text);
        std::string o, e;
        const int r = run_cli_capture(
            {"curlee", "deps", "verify", entry.string(),
             lock.string()},
            o, e);
        if (r == 0)
            fail(what);
        expect_contains(e, needle, what);
    };
    verify_with("", "invalid lockfile header", "empty lockfile");
    verify_with("BOGUS\nformat_version=1\n", "invalid lockfile header",
                "bad header");
    // Real entry_hash with malformed import pins (each B633 arm).
    std::string hash_line;
    std::string imports_line;
    {
        std::istringstream in(valid);
        std::string line;
        while (std::getline(in, line))
        {
            if (line.starts_with("entry_hash="))
                hash_line = line;
            if (line.starts_with("imports="))
                imports_line = line;
        }
    }
    expect(!hash_line.empty() && !imports_line.empty(), "lock lines");
    const std::string head =
        "CURLEE_DEPS_LOCK\nformat_version=1\n" + hash_line + "\n";
    verify_with(head + "imports=nocolon\n", "invalid lockfile import pin",
                "pin no colon");
    verify_with(head + "imports=:abcd\n", "invalid lockfile import pin",
                "pin empty path");
    verify_with(head + "imports=abc:\n", "invalid lockfile import pin",
                "pin empty hash");
    // Pin differing only in hash, then only in path (pins_equal arms).
    const std::string pin = imports_line.substr(8);
    const auto colon = pin.find(':');
    expect(colon != std::string::npos, "pin colon");
    verify_with(head + "imports=" + pin.substr(0, colon) + ":00\n",
                "imports mismatch", "pin hash differs");
    verify_with(head + "imports=entry/zzz" + pin.substr(colon) + "\n",
                "imports mismatch", "pin path differs");
    fs::remove_all(dir);
}

static void check_cli_define_names()
{
    const fs::path dir = make_entry_with_import("curlee_r10_define");
    const fs::path entry = dir / "main.curlee";
    std::string out, err;
    int rc = run_cli_capture(
        {"curlee", "check", "--define", "1X=1", entry.string()}, out,
        err);
    expect(rc != 0, "define digit name rejected");
    rc = run_cli_capture(
        {"curlee", "check", "--define", "_X=1", entry.string()}, out,
        err);
    expect(rc == 0, "define underscore name accepted");
    rc = run_cli_capture(
        {"curlee", "check", "--define", "X-Y=1", entry.string()}, out,
        err);
    expect(rc != 0, "define dash name rejected");
    fs::remove_all(dir);
}

static void check_cli_build_link_runtime()
{
    const fs::path dir = make_entry_with_import("curlee_r10_link");
    const fs::path entry = dir / "main.curlee";
    const fs::path elf = dir / "out" / "kernel.elf";
    fs::create_directories(elf.parent_path());
    ::setenv("CC", "/bin/false", 1);
    // Env dir containing the runtime files: from_env hit.
    const fs::path env_dir = dir / "rt_env";
    fs::create_directories(env_dir);
    const fs::path repo_runtime =
        fs::current_path() / "runtime";
    for (const char* name :
         {"crt0.S", "crt0_i386.S", "linker.ld", "rt.c", "rt.h",
          "libgcc32_helpers.c"})
    {
        std::error_code ec;
        fs::copy_file(repo_runtime / name, env_dir / name, ec);
    }
    std::string out, err;
    ::setenv("CURLEE_RUNTIME_DIR", env_dir.string().c_str(), 1);
    int rc = run_cli_capture(
        {"curlee", "build", "--link", "-o", elf.string(),
         entry.string()},
        out, err);
    expect(rc == 1, "link env dir compile fails");
    expect_contains(err, "C compile of generated kernel failed",
                    "link env err");
    // Empty env var: falls through to the exe-dir walk.
    ::setenv("CURLEE_RUNTIME_DIR", "", 1);
    rc = run_cli_capture(
        {"curlee", "build", "--link", "-o", elf.string(),
         entry.string()},
        out, err);
    expect(rc == 1, "link empty env compile fails");
    // Env dir without the files: exists() false, falls through.
    const fs::path empty_dir = dir / "rt_empty";
    fs::create_directories(empty_dir);
    ::setenv("CURLEE_RUNTIME_DIR", empty_dir.string().c_str(), 1);
    rc = run_cli_capture(
        {"curlee", "build", "--link", "-o", elf.string(),
         entry.string()},
        out, err);
    expect(rc == 1, "link missing env compile fails");
    ::unsetenv("CURLEE_RUNTIME_DIR");
    // Compile-time CURLEE_RUNTIME_DIR fallback, reached only when
    // neither the env override nor any exe-dir ancestor provides
    // runtime/: run a copied curlee binary from a scratch cwd that
    // has its own runtime/ directory.
    const fs::path exe =
        fs::read_symlink("/proc/self/exe").parent_path() / "curlee";
    if (fs::exists(exe))
    {
        const fs::path scratch = temp_path("curlee_r10_linkfb");
        fs::remove_all(scratch);
        const fs::path bin = scratch / "bin" / "curlee";
        const fs::path work = scratch / "work";
        write_text_file(work / "main.curlee",
                        "fn main() -> Int { return 1; }\n");
        std::error_code ec;
        fs::create_directories(bin.parent_path(), ec);
        fs::copy_file(exe, bin, ec);
        expect(!ec, "copy curlee binary");
        fs::copy(repo_runtime, work / "runtime",
                 fs::copy_options::recursive, ec);
        expect(!ec, "copy runtime dir");
        // The binary's ancestors (bin/, scratch/, /tmp, /) contain
        // no runtime/; only the cwd-relative fallback can find it.
        const std::string cmd = "cd " + work.string() +
                                " && CC=/bin/false ../bin/curlee "
                                "build --link -o kernel.elf "
                                "main.curlee 2>/dev/null";
        const int sys_rc = std::system(cmd.c_str());
        expect(sys_rc != 0, "link fallback compile fails");
        // Same layout without runtime/: the fallback misses and
        // the boot-stub check reports the failure.
        const fs::path work2 = scratch / "work2";
        write_text_file(work2 / "main.curlee",
                        "fn main() -> Int { return 1; }\n");
        const std::string cmd2 = "cd " + work2.string() +
                                 " && CC=/bin/false ../bin/curlee "
                                 "build --link -o kernel.elf "
                                 "main.curlee 2>&1";
        const int sys_rc2 = std::system(cmd2.c_str());
        expect(sys_rc2 != 0, "link without runtime fails");
        fs::remove_all(scratch);
    }
    ::unsetenv("CC");
    fs::remove_all(dir);
}

static void check_cli_ingest_symlink_escape()
{
    const fs::path dir = temp_path("curlee_r10_ingest");
    fs::remove_all(dir);
    write_text_file(dir / "src" / "main.curlee",
                    "static tbl: [U8; 1] = ingest(\"linkdir\");\n"
                    "fn main() -> Int { return 0; }\n");
    std::error_code ec;
    fs::create_directory_symlink(dir, dir / "src" / "linkdir", ec);
    expect(!ec, "symlink created");
    std::string out, err;
    const int rc = run_cli_capture(
        {"curlee", "check", (dir / "src" / "main.curlee").string()},
        out, err);
    expect(rc != 0, "ingest escaping symlink rejected");
    expect_contains(err, "outside the declaring directory",
                    "ingest escape");
    fs::remove_all(dir);
}

int main()
{
    ::unsetenv("CURLEE_RUNTIME_DIR");
    ::unsetenv("CURLEE_STDLIB_ROOT");
    check_dependency_id();
    check_cli_arg_helpers();
    check_ast_walk();
    check_resolver_null_children();
    check_resolver_invariant_scopes();
    check_module_loader();
    check_npy();
    check_cli_deps_lockfiles();
    check_cli_define_names();
    check_cli_build_link_runtime();
    check_cli_ingest_symlink_escape();
    std::cout << "coverage_r10_tests: all passed\n";
    return 0;
}
