// SPDX-License-Identifier: Apache-2.0
//
// Direct internal unit tests for src/lsp/lsp_features.ipp and the
// unsupported-type verifier filter in src/lsp/lsp.cpp (issue #384).
#include <curlee/parser/ast.h>
#include <curlee/source/source_file.h>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define main curlee_lsp_main
#include "../src/lsp/lsp.cpp"
#undef main

namespace
{

[[noreturn]] void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

void expect(bool cond, const std::string& msg)
{
    if (!cond)
    {
        fail(msg);
    }
}

Json::Object parse_obj(const std::string& json_text)
{
    const auto parsed = parse_json(json_text);
    if (!parsed.has_value() || parsed->as_object() == nullptr)
    {
        fail("failed to parse test JSON: " + json_text);
    }
    return *parsed->as_object();
}

std::string capture_stdout(const std::function<void()>& fn)
{
    std::ostringstream out;
    std::streambuf* old = std::cout.rdbuf(out.rdbuf());
    fn();
    std::cout.rdbuf(old);
    return out.str();
}

void check_locate_and_completion()
{
    std::unordered_map<std::string, Document> docs;
    docs["file:///bad.curlee"] =
        Document{"file:///bad.curlee", "fn main( -> Int {"};
    std::string uri;
    const Document* doc = nullptr;

    expect(!locate_open_document(parse_obj("{}"), docs, uri, &doc),
           "missing params");
    expect(
        !locate_open_document(parse_obj("{\"params\":{}}"), docs, uri, &doc),
        "missing textDocument");
    expect(!locate_open_document(
               parse_obj("{\"params\":{\"textDocument\":{}}}"), docs, uri,
               &doc),
           "missing uri");
    expect(!locate_open_document(
               parse_obj("{\"params\":{\"textDocument\":"
                         "{\"uri\":\"file:///nope.curlee\"}}}"),
               docs, uri, &doc),
           "unopened uri");

    const auto bad_req = parse_obj(
        "{\"id\":1,\"params\":{\"textDocument\":"
        "{\"uri\":\"file:///bad.curlee\"}}}");
    const std::string out = capture_stdout(
        [&]() { handle_completion(bad_req, bad_req.find("id"), docs); });
    expect(out.find("\"label\":\"fn\"") != std::string::npos,
           "completion still yields keywords when analyze fails");
}

void check_identifier_occurrence()
{
    expect(is_name_char('_') && is_name_char('a') && !is_name_char(' '),
           "is_name_char arms");
    const curlee::source::Span empty_span{.start = 3, .end = 3};
    const curlee::source::Span oob_span{.start = 99, .end = 105};
    expect(!identifier_occurrence_in("foo", "", {.start = 0, .end = 3},
                                     std::nullopt)
                .has_value(),
           "empty name");
    expect(!identifier_occurrence_in("foo", "foo", empty_span, std::nullopt)
                .has_value(),
           "empty haystack");
    expect(!identifier_occurrence_in("foo", "foo", oob_span, std::nullopt)
                .has_value(),
           "oob haystack");
    expect(!identifier_occurrence_in("a", "foo", {.start = 0, .end = 1},
                                     std::nullopt)
                .has_value(),
           "haystack shorter than needle");
    expect(!identifier_occurrence_in("bar", "foo", {.start = 0, .end = 3},
                                     std::nullopt)
                .has_value(),
           "needle absent");
    expect(!identifier_occurrence_in("ab foo", "foo", {.start = 0, .end = 4},
                                     std::nullopt)
                .has_value(),
           "needle past haystack end");
    const auto at_start = identifier_occurrence_in(
        "foo", "foo", {.start = 0, .end = 3}, std::nullopt);
    expect(at_start.has_value() && at_start->start == 0 && at_start->end == 3,
           "match at start and end of text");
    const auto skip_sub = identifier_occurrence_in(
        "xfoo foobar foo bar", "foo", {.start = 0, .end = 19}, std::nullopt);
    expect(skip_sub.has_value() && skip_sub->start == 12,
           "skip left/right substring matches");
    const auto second = identifier_occurrence_in(
        "foo foo", "foo", {.start = 0, .end = 7}, std::size_t{5});
    expect(second.has_value() && second->start == 4, "must_contain second");
    expect(!identifier_occurrence_in("foo foo", "foo", {.start = 3, .end = 7},
                                     std::size_t{0})
                .has_value(),
           "must_contain before every match");
}

void check_rename_parsing()
{
    std::unordered_map<std::string, Document> docs;
    const std::string uri = "file:///ren.curlee";
    docs[uri] = Document{uri, "fn add(a: Int) -> Int { return a; }\n"
                              "fn main() -> Int { return add(1); }\n"};

    RenameRequest req;
    const std::vector<std::string> bad_reqs = {
        "{}",
        "{\"params\":{}}",
        "{\"params\":{\"textDocument\":{\"uri\":\"" + uri + "\"}}}",
        "{\"params\":{\"textDocument\":{\"uri\":\"" + uri +
            "\"},\"position\":{\"line\":0,\"character\":3},\"newName\":\"\"}}",
        "{\"params\":{\"textDocument\":{},\"position\":{\"line\":0,"
        "\"character\":3},\"newName\":\"x\"}}",
        "{\"params\":{\"textDocument\":{\"uri\":\"" + uri +
            "\"},\"position\":{\"character\":3},\"newName\":\"x\"}}",
        "{\"params\":{\"textDocument\":{\"uri\":\"" + uri +
            "\"},\"position\":{\"line\":0},\"newName\":\"x\"}}",
        "{\"params\":{\"textDocument\":{\"uri\":\"file:///missing.curlee\"},"
        "\"position\":{\"line\":0,\"character\":0},\"newName\":\"x\"}}",
        "{\"params\":{\"textDocument\":{\"uri\":\"" + uri +
            "\"},\"position\":{\"line\":99,\"character\":0},"
            "\"newName\":\"x\"}}",
    };
    for (const auto& j : bad_reqs)
    {
        expect(!parse_rename_request(parse_obj(j), docs, req),
               "expected bad rename request rejected: " + j);
    }
}

void check_rename_handlers()
{
    std::unordered_map<std::string, Document> docs;
    const std::string uri = "file:///ren.curlee";
    docs[uri] = Document{uri, "fn add(a: Int) -> Int { return a; }\n"
                              "fn main() -> Int { return add(1); }\n"};

    const auto decl_req = parse_obj(
        "{\"id\":2,\"params\":{\"textDocument\":{\"uri\":\"" + uri +
        "\"},\"position\":{\"line\":0,\"character\":3},\"newName\":\"inc\"}}");
    const std::string decl_out = capture_stdout(
        [&]() { handle_rename(decl_req, decl_req.find("id"), docs); });
    expect(decl_out.find("\"newText\":\"inc\"") != std::string::npos,
           "rename from declaration emits edits");

    const auto ws_req = parse_obj(
        "{\"id\":3,\"params\":{\"textDocument\":{\"uri\":\"" + uri +
        "\"},\"position\":{\"line\":0,\"character\":2},\"newName\":\"inc\"}}");
    expect(capture_stdout(
               [&]() { handle_rename(ws_req, ws_req.find("id"), docs); })
               .empty(),
           "rename on whitespace stays silent");

    docs["file:///err.curlee"] =
        Document{"file:///err.curlee", "fn main( -> Int {"};
    const auto err_req = parse_obj(
        "{\"id\":4,\"params\":{\"textDocument\":"
        "{\"uri\":\"file:///err.curlee\"},"
        "\"position\":{\"line\":0,\"character\":0},\"newName\":\"x\"}}");
    expect(capture_stdout(
               [&]() { handle_rename(err_req, err_req.find("id"), docs); })
               .empty(),
           "rename on unanalyzable doc stays silent");
}

void check_rename_forged_and_trigger_edge()
{
    Analysis analysis;
    curlee::resolver::Symbol sym;
    sym.id = curlee::resolver::SymbolId{0};
    sym.name = "x";
    sym.span = curlee::source::Span{.start = 50, .end = 60};
    analysis.resolution.symbols.push_back(sym);
    const std::string text = "let y = x;";

    expect(!collect_rename_edits(analysis, text, 0, 0).has_value(),
           "empty edits yields nullopt");

    curlee::resolver::NameUse bad_target;
    bad_target.target = curlee::resolver::SymbolId{99};
    bad_target.span = curlee::source::Span{.start = 0, .end = 3};
    analysis.resolution.uses.push_back(bad_target);
    expect(!find_rename_symbol(analysis, text, 1).has_value(),
           "corrupt use target degrades cleanly");

    analysis.resolution.uses.clear();
    analysis.resolution.uses.push_back(
        curlee::resolver::NameUse{.target = sym.id,
                                  .span = {.start = 0, .end = 3}});
    analysis.resolution.uses.push_back(
        curlee::resolver::NameUse{.target = sym.id,
                                  .span = {.start = 8, .end = 9}});
    analysis.resolution.uses.push_back(
        curlee::resolver::NameUse{.target = sym.id,
                                  .span = {.start = 8, .end = 9}});
    const auto edits = collect_rename_edits(analysis, text, 0, 8);
    expect(edits.has_value() && edits->size() == 1,
           "duplicate edit collapsed and non-trigger miss skipped");

    analysis.resolution.uses.clear();
    analysis.resolution.uses.push_back(
        curlee::resolver::NameUse{.target = sym.id,
                                  .span = {.start = 0, .end = 2}});
    expect(!collect_rename_edits(analysis, "xx x", 0, 1).has_value(),
           "trigger miss returns nullopt");

    std::unordered_map<std::string, Document> docs;
    const std::string uri = "file:///ref.curlee";
    docs[uri] = Document{
        uri,
        "fn f(x: &mut [Int; 2]) -> Int { return x[0]; }\n"
        "fn main() -> Int { let a: [Int; 2] = [0; 2]; "
        "return f(&mut a); }\n"};
    const auto ref_req = parse_obj(
        "{\"id\":5,\"params\":{\"textDocument\":{\"uri\":\"" + uri +
        "\"},\"position\":{\"line\":1,\"character\":54},\"newName\":\"b\"}}");
    expect(capture_stdout(
               [&]() { handle_rename(ref_req, ref_req.find("id"), docs); })
               .empty(),
           "rename on & of &mut a stays silent");
}

void check_semantic_tokens()
{
    const std::string rich_src =
        "struct Pt { x: Int; }\n"
        "enum E { A; }\n"
        "fn main() -> Int {\n"
        "  let f: F64 = 1.5;\n"
        "  let s: String = \"hi\";\n"
        "  return 0;\n"
        "}\n";
    std::unordered_map<std::string, Document> docs;
    docs["file:///rich.curlee"] = Document{"file:///rich.curlee", rich_src};
    docs["file:///lexerr.curlee"] =
        Document{"file:///lexerr.curlee", "fn main() -> Int { return \"u;"};
    docs["file:///parseerr.curlee"] =
        Document{"file:///parseerr.curlee", "fn main( -> Int {"};

    const auto tok_req = parse_obj(
        "{\"id\":6,\"params\":{\"textDocument\":"
        "{\"uri\":\"file:///rich.curlee\"}}}");
    const std::string rich_out = capture_stdout([&]() {
        handle_semantic_tokens_full(tok_req, tok_req.find("id"), docs);
    });
    expect(rich_out.find("\"data\":[") != std::string::npos,
           "semantic tokens emitted for rich doc");

    Analysis no_ret;
    curlee::parser::Function f;
    f.name = "bare";
    no_ret.program.functions.push_back(std::move(f));
    std::unordered_set<std::string> fns;
    std::unordered_set<std::string> types;
    collect_semantic_names(no_ret, fns, types);
    expect(fns.count("bare") == 1, "collect_semantic_names bare fn");
    expect(classify_semantic_token(curlee::lexer::TokenKind::FloatLiteral,
                                   "1.5", fns, types) == 4.0,
           "float semantic token");
    expect(classify_semantic_token(curlee::lexer::TokenKind::PhysAddrLiteral,
                                   "0x1000p", fns, types) == 4.0,
           "phys semantic token");
    expect(classify_semantic_token(curlee::lexer::TokenKind::StringLiteral,
                                   "\"hi\"", fns, types) == 5.0,
           "string semantic token");

    for (const char* u : {"file:///lexerr.curlee", "file:///parseerr.curlee"})
    {
        const auto r = parse_obj(
            std::string("{\"id\":7,\"params\":{\"textDocument\":{\"uri\":\"") +
            u + "\"}}}");
        const std::string out = capture_stdout(
            [&]() { handle_semantic_tokens_full(r, r.find("id"), docs); });
        expect(out.find("\"data\":[") != std::string::npos,
               "semanticTokens handles error doc");
    }
}

void check_dispatch_and_diag_filter()
{
    std::unordered_map<std::string, Document> docs;
    const auto empty_obj = parse_obj("{}");
    expect(dispatch_text_document_request("initialized", empty_obj,
                                          empty_obj.end(), docs),
           "initialized notification handled");
    expect(dispatch_text_document_request("$/cancelRequest", empty_obj,
                                          empty_obj.end(), docs),
           "$/ notification handled");
    expect(!dispatch_text_document_request("custom/unknown", empty_obj,
                                           empty_obj.end(), docs),
           "unknown method returns false");

    const curlee::source::SourceFile ghost_str{
        .path = "ghost_str.curlee",
        .contents = "ghost fn g(s: String) -> Int { return 0; }\n"
                    "fn main() -> Int { return 0; }\n"};
    const auto diags = collect_diagnostics(ghost_str);
    expect(diags.empty(), "unsupported verifier type diagnostic filtered");
}

} // namespace

int main()
{
    check_locate_and_completion();
    check_identifier_occurrence();
    check_rename_parsing();
    check_rename_handlers();
    check_rename_forged_and_trigger_edge();
    check_semantic_tokens();
    check_dispatch_and_diag_filter();
    std::cout << "lsp_features_internal_tests: all passed\n";
    return 0;
}
