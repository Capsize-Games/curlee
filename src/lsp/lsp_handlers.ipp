
// Response envelope: jsonrpc plus the echoed request id when present.
Json::Object response_envelope(const Json::Object& root,
                               const Json::Object::const_iterator& id_it)
{
    Json::Object response;
    response["jsonrpc"] = Json{std::string("2.0")};
    if (id_it != root.end())
    {
        response["id"] = id_it->second;
    }
    return response;
}

void handle_initialize(const Json::Object& root,
                       const Json::Object::const_iterator& id_it)
{
    Json::Object capabilities;
    capabilities["textDocumentSync"] = Json{1.0};
    capabilities["definitionProvider"] = Json{true};
    capabilities["hoverProvider"] = Json{true};

    // Baseline language features promised by docs/LSP.md. The legend order
    // below is the stable baseline (keyword, function, variable, type,
    // number, string) that semanticTokens/full token indexes refer to.
    Json::Object completion_provider;
    completion_provider["resolveProvider"] = Json{false};
    capabilities["completionProvider"] = Json{completion_provider};
    capabilities["renameProvider"] = Json{true};
    capabilities["codeActionProvider"] = Json{true};

    Json::Array token_types;
    for (const char* name :
         {"keyword", "function", "variable", "type", "number", "string"})
    {
        token_types.push_back(Json{std::string(name)});
    }
    Json::Object legend;
    legend["tokenTypes"] = Json{token_types};
    legend["tokenModifiers"] = Json{Json::Array{}};
    Json::Object semantic_tokens;
    semantic_tokens["legend"] = Json{legend};
    semantic_tokens["full"] = Json{true};
    capabilities["semanticTokensProvider"] = Json{semantic_tokens};

    Json::Object result;
    result["capabilities"] = Json{capabilities};

    Json::Object response = response_envelope(root, id_it);
    response["result"] = Json{result};
    write_lsp_message(json_serialize(Json{response}));
}

void handle_shutdown(const Json::Object& root,
                     const Json::Object::const_iterator& id_it)
{
    Json::Object response = response_envelope(root, id_it);
    response["result"] = Json{std::nullptr_t{}};
    write_lsp_message(json_serialize(Json{response}));
}

bool parse_document_text(const Json::Object& root, const std::string& method,
                         std::string& uri, std::string& text)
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
    uri = *uri_opt;
    if (method == "textDocument/didOpen")
    {
        const auto text_value =
            json_get_string(*text_doc->as_object(), "text");
        if (!text_value.has_value())
        {
            return false;
        }
        text = *text_value;
        return true;
    }
    const auto changes =
        json_get_array(*params->as_object(), "contentChanges");
    if (!changes.has_value() || changes->as_array()->empty())
    {
        return false;
    }
    const auto& first = changes->as_array()->front();
    if (!first.is_object())
    {
        return false;
    }
    const auto new_text = json_get_string(*first.as_object(), "text");
    if (!new_text.has_value())
    {
        return false;
    }
    text = *new_text;
    return true;
}

void handle_document_sync(const Json::Object& root, const std::string& method,
                          std::unordered_map<std::string, Document>& documents)
{
    std::string uri;
    std::string text;
    if (!parse_document_text(root, method, uri, text))
    {
        return;
    }
    auto& doc = documents[uri];
    doc.uri = uri;
    doc.text = text;

    curlee::source::SourceFile file;
    file.path = uri_to_path(uri);
    file.contents = text;
    curlee::source::LineMap map(text);
    const auto diagnostics = collect_diagnostics(file);

    std::ostringstream oss;
    oss << "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/"
           "publishDiagnostics\",";
    oss << "\"params\":{\"uri\":\"" << json_escape(uri) << "\",";
    oss << "\"diagnostics\":"
        << diagnostics_to_json(diagnostics, map, file.path) << "}}";
    write_lsp_message(oss.str());
}

bool locate_request_target(
    const Json::Object& root,
    std::unordered_map<std::string, Document>& documents, std::string& uri,
    std::size_t& offset)
{
    const auto params = json_get_object(root, "params");
    if (!params.has_value())
    {
        return false;
    }
    const auto text_doc =
        json_get_object(*params->as_object(), "textDocument");
    const auto position = json_get_object(*params->as_object(), "position");
    if (!text_doc.has_value() || !position.has_value())
    {
        return false;
    }
    const auto uri_opt = json_get_string(*text_doc->as_object(), "uri");
    if (!uri_opt.has_value())
    {
        return false;
    }
    const auto line = json_get_number(*position->as_object(), "line");
    const auto character =
        json_get_number(*position->as_object(), "character");
    if (!line.has_value() || !character.has_value())
    {
        return false;
    }
    const auto doc_it = documents.find(*uri_opt);
    if (doc_it == documents.end())
    {
        return false;
    }
    uri = *uri_opt;
    curlee::source::LineMap map(doc_it->second.text);
    const auto offset_opt = offset_from_position(
        map, LspPosition{static_cast<std::size_t>(*line),
                         static_cast<std::size_t>(*character)});
    if (!offset_opt.has_value())
    {
        return false;
    }
    offset = *offset_opt;
    return true;
}

std::optional<curlee::source::Span>
find_definition_span(const Analysis& analysis, const std::string& text,
                     std::size_t offset)
{
    for (const auto& use : analysis.resolution.uses)
    {
        if (span_contains(use.span, offset))
        {
            const auto sym_index = static_cast<std::size_t>(use.target.value);
            // ASSERT_INVARIANT: lsp.resolution-symbol-index
            assert(sym_index < // GCOVR_EXCL_BR_LINE: invariant
                   analysis.resolution.symbols.size()); // GCOVR_EXCL_LINE
            const auto& sym = analysis.resolution.symbols[sym_index];
            return identifier_span_in_definition(sym, text).value_or(sym.span);
        }
    }
    return std::nullopt;
}

std::vector<std::string> collect_obligations(
    const curlee::parser::Function& f,
    const std::unordered_map<std::string, std::string>& substitutions)
{
    std::vector<std::string> obligations;
    obligations.reserve(f.requires_clauses.size() + f.params.size());
    std::unordered_set<std::string> seen;
    for (const auto& req : f.requires_clauses)
    {
        const auto s = pred_to_string_with_subst(req, substitutions);
        if (seen.insert(s).second)
        {
            obligations.push_back(s);
        }
    }
    for (const auto& p : f.params)
    {
        if (!p.refinement.has_value())
        {
            continue;
        }
        const auto s = pred_to_string_with_subst(*p.refinement, substitutions);
        if (seen.insert(s).second)
        {
            obligations.push_back(s);
        }
    }
    return obligations;
}

std::optional<Json> build_call_hover(const Analysis& analysis,
                                     const std::string& text,
                                     const curlee::source::LineMap& map,
                                     std::size_t offset)
{
    const curlee::parser::Expr* best_call = nullptr;
    for (const auto& func : analysis.program.functions)
    {
        for (const auto& stmt : func.body.stmts)
        {
            find_call_exprs_in_stmt(stmt, offset, best_call);
        }
    }
    if (best_call == nullptr)
    {
        return std::nullopt;
    }
    const auto* call = std::get_if<curlee::parser::CallExpr>(&best_call->node);
    if (call == nullptr || // GCOVR_EXCL_BR_LINE: get_if arm
        call->callee == nullptr)
    {
        return std::nullopt;
    }
    const auto* callee_name =
        std::get_if<curlee::parser::NameExpr>(&call->callee->node);
    if (callee_name == nullptr)
    {
        return std::nullopt;
    }
    const auto* f = find_function_by_name(analysis.program, callee_name->name);
    if (f == nullptr)
    {
        return std::nullopt;
    }

    std::unordered_map<std::string, std::string> substitutions;
    const std::size_t n = std::min(f->params.size(), call->args.size());
    substitutions.reserve(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        substitutions.emplace(std::string(f->params[i].name),
                              slice_span_text(text, call->args[i].span));
    }

    std::ostringstream body;
    body << function_signature_to_string(*f);
    for (const auto& req : f->requires_clauses)
    {
        body << "\nrequires " << pred_to_string_with_subst(req, substitutions);
    }
    for (const auto& p : f->params)
    {
        if (p.refinement.has_value())
        {
            body << "\nrefines " << p.name << ": "
                 << pred_to_string_with_subst(*p.refinement, substitutions);
        }
    }
    const auto obligations = collect_obligations(*f, substitutions);
    if (!obligations.empty())
    {
        body << "\nobligations: ";
        for (std::size_t i = 0; i < obligations.size(); ++i)
        {
            if (i > 0)
            {
                body << ", ";
            }
            body << obligations[i];
        }
    }

    Json::Object contents;
    contents["kind"] = Json{std::string("plaintext")};
    contents["value"] = Json{body.str()};
    const auto range = to_lsp_range(call->callee->span, map);
    Json::Object hover;
    hover["contents"] = Json{contents};
    hover["range"] = lsp_range_json(range);
    return Json{hover};
}

std::optional<Json> build_expr_hover(const Analysis& analysis,
                                     const curlee::source::LineMap& map,
                                     std::size_t offset)
{
    const curlee::parser::Expr* best_expr = nullptr;
    for (const auto& func : analysis.program.functions)
    {
        for (const auto& stmt : func.body.stmts)
        {
            find_exprs_in_stmt(stmt, offset, best_expr);
        }
    }
    for (const auto& stat : analysis.program.statics)
    {
        best_expr = find_expr_at(stat.value, offset, best_expr);
    }
    if (best_expr == nullptr)
    {
        return std::nullopt;
    }
    const auto it = analysis.type_info.expr_types.find(best_expr->id);
    if (it == analysis.type_info.expr_types.end())
    {
        return std::nullopt;
    }
    Json::Object contents;
    contents["kind"] = Json{std::string("plaintext")};
    contents["value"] =
        Json{std::string(curlee::types::to_string(it->second))};
    Json::Object hover;
    hover["contents"] = Json{contents};
    return Json{hover};
}

void handle_definition_or_hover(
    const Json::Object& root, const std::string& method,
    const Json::Object::const_iterator& id_it,
    std::unordered_map<std::string, Document>& documents)
{
    std::string uri;
    std::size_t offset = 0;
    if (!locate_request_target(root, documents, uri, offset))
    {
        return;
    }
    const auto& doc = documents.at(uri);
    curlee::source::LineMap map(doc.text);

    curlee::source::SourceFile file;
    file.path = uri_to_path(uri);
    file.contents = doc.text;
    const auto analysis = analyze(file);
    if (!analysis.has_value())
    {
        return;
    }

    Json::Object response = response_envelope(root, id_it);
    if (method == "textDocument/definition")
    {
        const auto target = find_definition_span(*analysis, doc.text, offset);
        if (target.has_value())
        {
            Json::Object result;
            result["uri"] = Json{uri};
            result["range"] = lsp_range_json(to_lsp_range(*target, map));
            response["result"] = Json{result};
        }
        else
        {
            response["result"] = Json{std::nullptr_t{}};
        }
        write_lsp_message(json_serialize(Json{response}));
        return;
    }

    if (auto hover = build_call_hover(*analysis, doc.text, map, offset))
    {
        response["result"] = Json{*hover};
        write_lsp_message(json_serialize(Json{response}));
        return;
    }
    if (auto hover = build_expr_hover(*analysis, map, offset))
    {
        response["result"] = Json{*hover};
        write_lsp_message(json_serialize(Json{response}));
        return;
    }
    response["result"] = Json{std::nullptr_t{}};
    write_lsp_message(json_serialize(Json{response}));
}
