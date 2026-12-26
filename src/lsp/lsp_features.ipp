// SPDX-License-Identifier: Apache-2.0
// Baseline completion/rename/semanticTokens/codeAction handlers for the
// LSP server (issue #384). Included from lsp.cpp after lsp_handlers.ipp,
// inside the same anonymous namespace, so every helper there (analyze,
// to_lsp_range, response_envelope, write_lsp_message, ...) is visible.
//
// Each handler mirrors the established silent-drop convention: a request
// that names an unknown document or carries unusable params produces no
// response, exactly like hover/definition. Only an unknown *method* with a
// request id receives a JSON-RPC error (see main()).

bool is_lsp_keyword_kind(curlee::lexer::TokenKind kind)
{
    return kind >= curlee::lexer::TokenKind::KwFn &&
           kind <= curlee::lexer::TokenKind::KwPhys;
}

// Baseline keyword list mirrors the lexer's reserved words in declaration
// order (keyword_or_ident in src/lexer/lexer.cpp, KwFn..KwPhys).
std::string_view completion_keyword_at(std::size_t index)
{
    static constexpr std::string_view kWords[] = {
        "fn",        "extern",    "let",     "if",     "else",
        "while",     "for",       "in",      "return", "true",
        "false",     "requires",  "ensures", "where",  "ghost",
        "invariant", "decreases", "fuel",    "state",  "equiv",
        "interface", "unsafe",    "cap",     "import", "as",
        "struct",    "enum",      "match",   "static", "const",
        "break",     "continue",  "phys"};
    if (index >= sizeof(kWords) / sizeof(kWords[0]))
    {
        return {};
    }
    return kWords[index];
}

std::size_t completion_keyword_count()
{
    std::size_t count = 0;
    while (!completion_keyword_at(count).empty())
    {
        ++count;
    }
    return count;
}

bool locate_open_document(const Json::Object& root,
                          std::unordered_map<std::string, Document>& documents,
                          std::string& uri, const Document** doc)
{
    const auto params = json_get_object(root, "params");
    if (!params.has_value())
    {
        return false;
    }
    const auto text_doc =
        json_get_object(*params->as_object(), "textDocument");
    if (!text_doc.has_value())
    {
        return false;
    }
    const auto uri_opt = json_get_string(*text_doc->as_object(), "uri");
    if (!uri_opt.has_value())
    {
        return false;
    }
    const auto doc_it = documents.find(*uri_opt);
    if (doc_it == documents.end())
    {
        return false;
    }
    uri = *uri_opt;
    *doc = &doc_it->second;
    return true;
}

void handle_completion(const Json::Object& root,
                       const Json::Object::const_iterator& id_it,
                       std::unordered_map<std::string, Document>& documents)
{
    std::string uri;
    const Document* doc = nullptr;
    if (!locate_open_document(root, documents, uri, &doc))
    {
        return;
    }

    // Baseline: every keyword is always a candidate; declared function
    // names join in when the document analyzes cleanly.
    std::vector<std::pair<std::string, double>> items;
    for (std::size_t i = 0; i < completion_keyword_count(); ++i)
    {
        items.emplace_back(std::string(completion_keyword_at(i)),
                           14.0); // Keyword
    }
    curlee::source::SourceFile file;
    file.path = uri_to_path(uri);
    file.contents = doc->text;
    if (const auto analysis = analyze(file))
    {
        for (const auto& f : analysis->program.functions)
        {
            items.emplace_back(std::string(f.name), 3.0); // Function
        }
    }

    Json::Array json_items;
    for (const auto& [label, kind] : items)
    {
        Json::Object item;
        item["label"] = Json{label};
        item["kind"] = Json{kind};
        json_items.push_back(Json{item});
    }
    Json::Object result;
    result["isIncomplete"] = Json{false};
    result["items"] = Json{json_items};

    Json::Object response = response_envelope(root, id_it);
    response["result"] = Json{result};
    write_lsp_message(json_serialize(Json{response}));
}

bool is_name_char(char c)
{
    const unsigned char uc = static_cast<unsigned char>(c);
    return (std::isalnum(uc) != 0) || c == '_';
}

// The span of the whole-word occurrence of `name` inside `haystack`: the
// occurrence containing `must_contain` when given, else the first one.
// Whole-word matching keeps a rename of `foo` from touching `foobar`.
std::optional<curlee::source::Span>
identifier_occurrence_in(const std::string& text, std::string_view name,
                         const curlee::source::Span& haystack,
                         std::optional<std::size_t> must_contain)
{
    if (name.empty() || haystack.end <= haystack.start ||
        haystack.start >= text.size())
    {
        return std::nullopt;
    }
    const std::string needle(name);
    const std::size_t end = std::min(haystack.end, text.size());
    std::size_t pos = haystack.start;
    while (pos + needle.size() <= end)
    {
        const std::size_t found = text.find(needle, pos);
        if (found == std::string::npos || found + needle.size() > end)
        {
            return std::nullopt;
        }
        const bool left_ok = found == 0 || !is_name_char(text[found - 1]);
        const bool right_ok = found + needle.size() >= text.size() ||
                              !is_name_char(text[found + needle.size()]);
        if (left_ok && right_ok &&
            (!must_contain.has_value() ||
             (found <= *must_contain &&
              *must_contain < found + needle.size())))
        {
            return curlee::source::Span{.start = found,
                                        .end = found + needle.size()};
        }
        pos = found + 1;
    }
    return std::nullopt;
}

struct RenameRequest
{
    std::string uri;
    std::string new_name;
    std::size_t offset = 0;
};

bool parse_rename_request(const Json::Object& root,
                          std::unordered_map<std::string, Document>& documents,
                          RenameRequest& out)
{
    const auto params = json_get_object(root, "params");
    if (!params.has_value())
    {
        return false;
    }
    const auto text_doc =
        json_get_object(*params->as_object(), "textDocument");
    const auto position = json_get_object(*params->as_object(), "position");
    const auto new_name = json_get_string(*params->as_object(), "newName");
    if (!text_doc.has_value() || !position.has_value() ||
        !new_name.has_value() || new_name->empty())
    {
        return false;
    }
    const auto uri_opt = json_get_string(*text_doc->as_object(), "uri");
    const auto line = json_get_number(*position->as_object(), "line");
    const auto character =
        json_get_number(*position->as_object(), "character");
    if (!uri_opt.has_value() || !line.has_value() || !character.has_value())
    {
        return false;
    }
    const auto doc_it = documents.find(*uri_opt);
    if (doc_it == documents.end())
    {
        return false;
    }
    curlee::source::LineMap map(doc_it->second.text);
    const auto offset_opt = offset_from_position(
        map, LspPosition{static_cast<std::size_t>(*line),
                         static_cast<std::size_t>(*character)});
    if (!offset_opt.has_value())
    {
        return false;
    }
    out.uri = *uri_opt;
    out.new_name = *new_name;
    out.offset = *offset_opt;
    return true;
}

// The rename target is the symbol used at the cursor, or the symbol
// declared at the cursor. Defensive bounds checks (no production assert):
// resolution data comes from the same analysis, but a corrupt index must
// degrade to no response, never an abort.
std::optional<std::size_t> find_rename_symbol(const Analysis& analysis,
                                              const std::string& text,
                                              std::size_t offset)
{
    for (const auto& use : analysis.resolution.uses)
    {
        if (!span_contains(use.span, offset))
        {
            continue;
        }
        const auto sym_index = static_cast<std::size_t>(use.target.value);
        if (sym_index < analysis.resolution.symbols.size())
        {
            return sym_index;
        }
    }
    for (std::size_t i = 0; i < analysis.resolution.symbols.size(); ++i)
    {
        const auto ident = identifier_span_in_definition(
            analysis.resolution.symbols[i], text);
        if (ident.has_value() && span_contains(*ident, offset))
        {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::vector<curlee::source::Span>>
collect_rename_edits(const Analysis& analysis, const std::string& text,
                     std::size_t sym_index, std::size_t offset)
{
    const auto& sym = analysis.resolution.symbols[sym_index];
    std::vector<curlee::source::Span> edits;
    if (const auto decl = identifier_span_in_definition(sym, text))
    {
        edits.push_back(*decl);
    }
    for (const auto& use : analysis.resolution.uses)
    {
        if (use.target != sym.id)
        {
            continue;
        }
        const bool is_trigger = span_contains(use.span, offset);
        const auto occurrence = identifier_occurrence_in(
            text, sym.name, use.span,
            is_trigger ? std::optional<std::size_t>{offset} : std::nullopt);
        if (!occurrence.has_value())
        {
            if (is_trigger)
            {
                return std::nullopt;
            }
            continue;
        }
        bool duplicate = false;
        for (const auto& edit : edits)
        {
            if (edit.start == occurrence->start)
            {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
        {
            edits.push_back(*occurrence);
        }
    }
    return edits.empty() ? std::nullopt
                         : std::optional<std::vector<curlee::source::Span>>(
                               std::move(edits));
}

void handle_rename(const Json::Object& root,
                   const Json::Object::const_iterator& id_it,
                   std::unordered_map<std::string, Document>& documents)
{
    RenameRequest request;
    if (!parse_rename_request(root, documents, request))
    {
        return;
    }
    const std::string& text = documents.at(request.uri).text;
    curlee::source::SourceFile file;
    file.path = uri_to_path(request.uri);
    file.contents = text;
    const auto analysis = analyze(file);
    if (!analysis.has_value())
    {
        return;
    }
    const auto sym_index = find_rename_symbol(*analysis, text, request.offset);
    if (!sym_index.has_value())
    {
        return;
    }
    const auto edits =
        collect_rename_edits(*analysis, text, *sym_index, request.offset);
    if (!edits.has_value())
    {
        return;
    }
    curlee::source::LineMap map(text);
    std::vector<curlee::source::Span> sorted = *edits;
    std::sort(sorted.begin(), sorted.end(),
              [](const curlee::source::Span& a, const curlee::source::Span& b)
              { return a.start < b.start; });

    Json::Array json_edits;
    for (const auto& edit : sorted)
    {
        Json::Object json_edit;
        json_edit["range"] = lsp_range_json(to_lsp_range(edit, map));
        json_edit["newText"] = Json{request.new_name};
        json_edits.push_back(Json{json_edit});
    }
    Json::Object changes;
    changes[request.uri] = Json{json_edits};
    Json::Object result;
    result["changes"] = Json{changes};

    Json::Object response = response_envelope(root, id_it);
    response["result"] = Json{result};
    write_lsp_message(json_serialize(Json{response}));
}

// Baseline classification: keywords/numbers/strings come straight from
// the lexer; an identifier is a function when it names a declared
// function, a type when it names a declared struct/enum or a signature
// type, else a variable.
void collect_semantic_names(const Analysis& analysis,
                            std::unordered_set<std::string>& function_names,
                            std::unordered_set<std::string>& type_names)
{
    for (const auto& f : analysis.program.functions)
    {
        function_names.insert(std::string(f.name));
        for (const auto& p : f.params)
        {
            type_names.insert(std::string(p.type.name));
        }
        if (f.return_type.has_value())
        {
            type_names.insert(std::string(f.return_type->name));
        }
    }
    for (const auto& s : analysis.program.structs)
    {
        type_names.insert(std::string(s.name));
    }
    for (const auto& e : analysis.program.enums)
    {
        type_names.insert(std::string(e.name));
    }
}

std::optional<double>
classify_semantic_token(curlee::lexer::TokenKind kind, std::string_view lexeme,
                        const std::unordered_set<std::string>& function_names,
                        const std::unordered_set<std::string>& type_names)
{
    if (is_lsp_keyword_kind(kind))
    {
        return 0.0; // keyword
    }
    if (kind == curlee::lexer::TokenKind::IntLiteral ||
        kind == curlee::lexer::TokenKind::FloatLiteral ||
        kind == curlee::lexer::TokenKind::PhysAddrLiteral)
    {
        return 4.0; // number
    }
    if (kind == curlee::lexer::TokenKind::StringLiteral)
    {
        return 5.0; // string
    }
    if (kind == curlee::lexer::TokenKind::Identifier)
    {
        const std::string name(lexeme);
        if (function_names.count(name) != 0)
        {
            return 1.0; // function
        }
        if (type_names.count(name) != 0)
        {
            return 3.0; // type
        }
        return 2.0; // variable
    }
    return std::nullopt; // Punctuation/operators carry no baseline token.
}

void handle_semantic_tokens_full(
    const Json::Object& root, const Json::Object::const_iterator& id_it,
    std::unordered_map<std::string, Document>& documents)
{
    std::string uri;
    const Document* doc = nullptr;
    if (!locate_open_document(root, documents, uri, &doc))
    {
        return;
    }
    const std::string& text = doc->text;
    const auto lexed = curlee::lexer::lex(text);

    Json::Array data;
    if (!std::holds_alternative<curlee::diag::Diagnostic>(lexed))
    {
        std::unordered_set<std::string> function_names;
        std::unordered_set<std::string> type_names;
        curlee::source::SourceFile file;
        file.path = uri_to_path(uri);
        file.contents = text;
        if (const auto analysis = analyze(file))
        {
            collect_semantic_names(*analysis, function_names, type_names);
        }

        const auto& toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
        curlee::source::LineMap map(text);
        std::size_t prev_line = 0;
        std::size_t prev_char = 0;
        for (const auto& tok : toks)
        {
            if (tok.kind == curlee::lexer::TokenKind::Eof)
            {
                continue; // Lexer never emits multi-line tokens; skip EOF.
            }
            const auto token_type = classify_semantic_token(
                tok.kind, tok.lexeme, function_names, type_names);
            if (!token_type.has_value())
            {
                continue;
            }
            const auto lc = map.offset_to_line_col(tok.span.start);
            const std::size_t line = lc.line - 1;
            const std::size_t character = lc.col - 1;
            const std::size_t delta_line = line - prev_line;
            const std::size_t delta_char =
                (delta_line == 0) ? character - prev_char : character;
            data.push_back(Json{static_cast<double>(delta_line)});
            data.push_back(Json{static_cast<double>(delta_char)});
            data.push_back(Json{static_cast<double>(tok.span.length())});
            data.push_back(Json{*token_type});
            data.push_back(Json{0.0});
            prev_line = line;
            prev_char = character;
        }
    }

    Json::Object result;
    result["data"] = Json{data};
    Json::Object response = response_envelope(root, id_it);
    response["result"] = Json{result};
    write_lsp_message(json_serialize(Json{response}));
}

void handle_code_action(const Json::Object& root,
                        const Json::Object::const_iterator& id_it,
                        std::unordered_map<std::string, Document>& documents)
{
    // Baseline: no automated fixes are offered yet; the empty array keeps
    // the promised method live without inventing edits.
    std::string uri;
    const Document* doc = nullptr;
    if (!locate_open_document(root, documents, uri, &doc))
    {
        return;
    }
    Json::Object response = response_envelope(root, id_it);
    response["result"] = Json{Json::Array{}};
    write_lsp_message(json_serialize(Json{response}));
}

// Single entry point for every textDocument/* method plus the
// no-reply control notifications, so main() stays a thin loop (issue
// #384 grew the method set past a readable if-chain). Returns true when
// the method was handled (whether or not it produced a response).
bool dispatch_text_document_request(
    const std::string& method, const Json::Object& root,
    const Json::Object::const_iterator& id_it,
    std::unordered_map<std::string, Document>& documents)
{
    if (method == "textDocument/didOpen" || method == "textDocument/didChange")
    {
        handle_document_sync(root, method, documents);
        return true;
    }
    if (method == "textDocument/definition" || method == "textDocument/hover")
    {
        handle_definition_or_hover(root, method, id_it, documents);
        return true;
    }
    if (method == "textDocument/completion")
    {
        handle_completion(root, id_it, documents);
        return true;
    }
    if (method == "textDocument/rename")
    {
        handle_rename(root, id_it, documents);
        return true;
    }
    if (method == "textDocument/semanticTokens/full")
    {
        handle_semantic_tokens_full(root, id_it, documents);
        return true;
    }
    if (method == "textDocument/codeAction")
    {
        handle_code_action(root, id_it, documents);
        return true;
    }
    if (method == "initialized" || method.rfind("$/", 0) == 0)
    {
        // Server-to-client control notifications need no reply.
        return true;
    }
    return false;
}

// Unknown methods must not vanish silently: a request carries
// a JSON-RPC Method-not-found error, while a notification
// (no id) stays silent (the caller only invokes this when an id
// is present).
void write_method_not_found_error(
    const Json::Object& root, const Json::Object::const_iterator& id_it,
    const std::string& method)
{
    Json::Object error;
    error["code"] = Json{-32601.0};
    error["message"] = Json{std::string("Method not found: ") + method};
    Json::Object response = response_envelope(root, id_it);
    response["error"] = Json{error};
    write_lsp_message(json_serialize(Json{response}));
}
