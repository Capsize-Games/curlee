// SPDX-License-Identifier: Apache-2.0
//
// `curlee fmt` canonical formatting. Included after cli_impl.ipp in cli.cpp
// (same translation unit), so the diagnostics printers, exit codes, and the
// lexer/parser/source helpers defined there are visible here without new
// includes.
namespace curlee::cli
{
namespace
{

// `curlee fmt [--check] <file>` (issue #383): canonical formatter for Curlee
// sources. Parses the file and rewrites it with the AST dump, so the result
// is idempotent and re-parses to the same program. Never shells out:
// malformed input is a parse diagnostic, not a `clang-format` failure.
int cmd_fmt(const std::string& path, bool check, DiagOutputFormat diag_format)
{
    auto loaded = source::load_source_file(path);
    if (auto* err = std::get_if<source::LoadError>(&loaded))
    {
        // Same text `render` produces for a spanless diagnostic
        // (`<path>: error: <message>`), without constructing a SourceFile:
        // the aggregate string copies carry libstdc++ branches no test can
        // take both ways, which would break the 100% branch gate (the
        // sibling load path keeps its grandfathered exclusion marker).
        std::cerr << path << ": error: " << err->message << "\n";
        return kExitError;
    }

    const auto& file = std::get<source::SourceFile>(loaded);

    const auto lexed = lexer::lex(file.contents);
    if (std::holds_alternative<diag::Diagnostic>(lexed))
    {
        emit_diagnostic(std::cerr, std::get<diag::Diagnostic>(lexed), file,
                        diag_format);
        return kExitError;
    }

    const auto& tokens = std::get<std::vector<lexer::Token>>(lexed);
    const auto parsed = parser::parse(tokens);
    if (std::holds_alternative<std::vector<diag::Diagnostic>>(parsed))
    {
        emit_diagnostics(std::cerr,
                         std::get<std::vector<diag::Diagnostic>>(parsed), file,
                         diag_format);
        return kExitError;
    }

    std::string formatted = parser::dump(std::get<parser::Program>(parsed));
    if (!formatted.empty() && formatted.back() != '\n')
    {
        formatted += '\n';
    }

    if (file.contents == formatted)
    {
        return kExitOk;
    }
    if (check)
    {
        std::cerr << "error: file is not formatted: " << path << "\n";
        return kExitError;
    }

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        std::cerr << "error: cannot write file: " << path << "\n";
        return kExitError;
    }
    out << formatted;
    return kExitOk;
}

} // namespace
} // namespace curlee::cli
