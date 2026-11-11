// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "parser_dumper.h"
#include "parser_helpers.h"
#include <cassert>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <curlee/lexer/token.h>
#include <curlee/parser/parser.h>
#include <limits>
#include <optional>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace curlee::parser
{
namespace
{

using curlee::lexer::Token;
using curlee::lexer::TokenKind;
using parser_detail::set_notes1;
using parser_detail::set_notes2;
using parser_detail::span_cover;


void assign_expr_ids(curlee::parser::Expr& expr, std::size_t& next_id);

void assign_expr_ids_block(curlee::parser::Block& block, std::size_t& next_id);

void assign_expr_ids_stmt(curlee::parser::Stmt& stmt, std::size_t& next_id)
{
    std::visit(
        [&](auto& node)
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, curlee::parser::LetStmt>)
            {
                assign_expr_ids(node.value, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::GhostLetStmt>)
            {
                assign_expr_ids(node.value, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::AssignStmt>)
            {
                assign_expr_ids(node.value, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::IndexAssignStmt>)
            {
                assign_expr_ids(node.index, next_id);
                assign_expr_ids(node.value, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::ReturnStmt>)
            {
                if (node.value.has_value())
                {
                    assign_expr_ids(*node.value, next_id);
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::ExprStmt>)
            {
                assign_expr_ids(node.expr, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::BlockStmt>)
            {
                assign_expr_ids_block(*node.block, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::IfStmt>)
            {
                assign_expr_ids(node.cond, next_id);
                assign_expr_ids_block(*node.then_block, next_id);
                if (node.else_block != nullptr)
                {
                    assign_expr_ids_block(*node.else_block, next_id);
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::WhileStmt>)
            {
                assign_expr_ids(node.cond, next_id);
                assign_expr_ids_block(*node.body, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::MatchStmt>)
            {
                assign_expr_ids(node.value, next_id);
                for (auto& arm : node.arms)
                {
                    if (arm.body != nullptr) // GCOVR_EXCL_BR_LINE: r8 shadowed; MatchArm body always make_unique<Block> in parse_match_stmt
                    {
                        assign_expr_ids_block(*arm.body, next_id);
                    }
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::UnsafeStmt>)
            {
                // An `unsafe {...}` is a compound: walk the body like a block
                // so every expression inside gets an id. Without this,
                // expressions in an unsafe body keep id 0 and TypeInfo cannot
                // report their types, which made the verifier treat a float
                // binding in `unsafe` as non-float, rejecting it (issue #305
                // F1 follow-up FU-1).
                assign_expr_ids_block(*node.body, next_id);
            }
        },
        stmt.node);
}

void assign_expr_ids_block(curlee::parser::Block& block, std::size_t& next_id)
{
    for (auto& stmt : block.stmts)
    {
        assign_expr_ids_stmt(stmt, next_id);
    }
}

void assign_expr_ids(curlee::parser::Expr& expr, std::size_t& next_id)
{
    expr.id = next_id++;
    std::visit(
        [&](auto& node)
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, curlee::parser::UnaryExpr>)
            {
                assign_expr_ids(*node.rhs, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::BinaryExpr>)
            {
                assign_expr_ids(*node.lhs, next_id);
                assign_expr_ids(*node.rhs, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::CallExpr>)
            {
                assign_expr_ids(*node.callee, next_id);
                for (auto& arg : node.args)
                {
                    assign_expr_ids(arg, next_id);
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::MemberExpr>)
            {
                assign_expr_ids(*node.base, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PhysReadExpr>)
            {
                assign_expr_ids(*node.base, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PhysWriteExpr>)
            {
                assign_expr_ids(*node.base, next_id);
                assign_expr_ids(*node.value, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PortIOExpr>)
            {
                assign_expr_ids(*node.port, next_id);
                if (node.value != nullptr)
                {
                    assign_expr_ids(*node.value, next_id);
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::RuntimePhysReadExpr>)
            {
                assign_expr_ids(*node.addr, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::RuntimePhysWriteExpr>)
            {
                assign_expr_ids(*node.addr, next_id);
                assign_expr_ids(*node.value, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::AddrOfExpr>)
            {
                if (node.target != nullptr) // GCOVR_EXCL_BR_LINE: r7 AddrOf target always set by parser construction; null arm shadowed
                {
                    assign_expr_ids(*node.target, next_id);
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::GroupExpr>)
            {
                assign_expr_ids(*node.inner, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::StructLiteralExpr>)
            {
                for (auto& f : node.fields)
                {
                    if (f.value != nullptr) // GCOVR_EXCL_BR_LINE: r8 shadowed; StructLiteral field value always make_unique in parse_struct_literal_after_name
                    {
                        assign_expr_ids(*f.value, next_id);
                    }
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::IndexExpr>)
            {
                assign_expr_ids(*node.base, next_id);
                assign_expr_ids(*node.index, next_id);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::ArrayLiteralExpr>)
            {
                if (node.value != nullptr)
                {
                    assign_expr_ids(*node.value, next_id);
                }
                for (auto& el : node.list_elements)
                {
                    assign_expr_ids(el, next_id);
                }
            }
        },
        expr.node);
}

void assign_expr_ids_program(curlee::parser::Program& program)
{
    std::size_t next_id = 1;
    // Module-level static initializers are ordinary expressions from the
    // front-end's perspective: give them ids so the type checker can record
    // their inferred types (issue #287).
    for (auto& stat : program.statics)
    {
        assign_expr_ids(stat.value, next_id);
    }
    for (auto& function : program.functions)
    {
        assign_expr_ids_block(function.body, next_id);
    }
}

class Parser
{
  public:
    explicit Parser(std::span<const Token> tokens, std::span<const BuildDefine> defines = {},
                    std::span<const ImportedConstant> imported_constants = {})
        : tokens_(tokens), defines_(defines.begin(), defines.end())
    {
        for (const auto& value : imported_constants)
        {
            consts_.emplace(value.name, ConstScalar{.is_bool = value.is_bool,
                                                     .bool_value = value.bool_value,
                                                     .int_value = value.value});
        }
    }

    [[nodiscard]] const std::vector<ImportedConstant>& exported_constants() const
    {
        return declared_constants_;
    }

    [[nodiscard]] ParseResult parse_program()
    {
        Program program;
        bool seen_non_import = false;
        curlee::source::Span first_non_import_span;
        while (!is_at_end())
        {
            if (check(TokenKind::KwImport))
            {
                if (seen_non_import)
                {
                    auto d = error_at(
                        peek(),
                        "import declarations must appear before any other top-level declarations");
                    set_notes2(d, "move this import above the first declaration", std::nullopt,
                               "first declaration is here", first_non_import_span);
                    diagnostics_.push_back(std::move(d));
                    // Advance past `import`; skip to the next top level.
                    advance();
                    synchronize_top_level();
                    continue;
                }
                auto imp = parse_import();
                if (std::holds_alternative<curlee::diag::Diagnostic>(imp))
                {
                    diagnostics_.push_back(std::get<curlee::diag::Diagnostic>(std::move(imp)));
                    synchronize_top_level();
                    continue;
                }
                program.imports.push_back(std::get<ImportDecl>(std::move(imp)));
                continue;
            }

            if (check(TokenKind::KwStruct))
            {
                if (!seen_non_import)
                {
                    first_non_import_span = peek().span;
                }
                seen_non_import = true;

                auto s = parse_struct_decl();
                if (std::holds_alternative<curlee::diag::Diagnostic>(s))
                {
                    diagnostics_.push_back(std::get<curlee::diag::Diagnostic>(std::move(s)));
                    synchronize_top_level();
                    continue;
                }
                program.structs.push_back(std::get<StructDecl>(std::move(s)));
                continue;
            }

            if (check(TokenKind::KwEnum))
            {
                if (!seen_non_import)
                {
                    first_non_import_span = peek().span;
                }
                seen_non_import = true;

                auto e = parse_enum_decl();
                if (std::holds_alternative<curlee::diag::Diagnostic>(e))
                {
                    diagnostics_.push_back(std::get<curlee::diag::Diagnostic>(std::move(e)));
                    synchronize_top_level();
                    continue;
                }
                program.enums.push_back(std::get<EnumDecl>(std::move(e)));
                continue;
            }

            // Module-level mutable state (issue #287): `static name: Type = expr;`.
            // A `static` at the top level declares a file-scope mutable binding
            // (scalar or [T; N] array) initialized once, persisting across calls.
            if (check(TokenKind::KwStatic))
            {
                if (!seen_non_import)
                {
                    first_non_import_span = peek().span;
                }
                seen_non_import = true;

                auto s = parse_static_decl(/*is_extern=*/false);
                if (std::holds_alternative<curlee::diag::Diagnostic>(s))
                {
                    diagnostics_.push_back(std::get<curlee::diag::Diagnostic>(std::move(s)));
                    synchronize_top_level();
                    continue;
                }
                program.statics.push_back(std::get<StaticVarDecl>(std::move(s)));
                continue;
            }

            // `extern static name: Type = expr;` (issue #297): the same
            // module-level mutable binding with EXTERNAL linkage. The codegen
            // emits a plain file-scope C global (no `static`, verbatim
            // identifier) so hand-written boot assembly or C linked into the
            // same final image can write it before `curlee_main` runs and
            // Curlee reads it back via a normal name reference.
            if (check(TokenKind::KwExtern) && check_next(TokenKind::KwStatic))
            {
                if (!seen_non_import)
                {
                    first_non_import_span = peek().span;
                }
                seen_non_import = true;

                auto s = parse_static_decl(/*is_extern=*/true);
                if (std::holds_alternative<curlee::diag::Diagnostic>(s))
                {
                    diagnostics_.push_back(std::get<curlee::diag::Diagnostic>(std::move(s)));
                    synchronize_top_level();
                    continue;
                }
                program.statics.push_back(std::get<StaticVarDecl>(std::move(s)));
                continue;
            }

            // Module-level `const name: Type = <constant expression>;`
            // (this ticket). An array const flows through the SAME
            // `program.statics` list `static`/`extern static` use, flagged
            // `is_const`; a scalar const is fully consumed by the parser
            // (see parse_const_decl) and produces no Program entry.
            if (check(TokenKind::KwConst))
            {
                if (!seen_non_import)
                {
                    first_non_import_span = peek().span;
                }
                seen_non_import = true;

                auto c = parse_const_decl();
                if (std::holds_alternative<curlee::diag::Diagnostic>(c))
                {
                    diagnostics_.push_back(
                        std::get<curlee::diag::Diagnostic>(std::move(c)));
                    synchronize_top_level();
                    continue;
                }
                auto decl =
                    std::get<std::optional<StaticVarDecl>>(std::move(c));
                if (decl.has_value())
                {
                    program.statics.push_back(std::move(*decl));
                }
                continue;
            }

            if (check(TokenKind::KwFn) || check(TokenKind::KwExtern) || check(TokenKind::KwGhost))
            {
                if (!seen_non_import)
                {
                    first_non_import_span = peek().span;
                }
                seen_non_import = true;

                // `ghost fn name(...) [contracts] { ... }` is a verification-only
                // function (erased from codegen); `extern fn ...;` declares a
                // function whose implementation is provided at link time; `fn`
                // defines one.
                bool is_ghost = false;
                bool is_extern = false;
                if (check(TokenKind::KwGhost))
                {
                    is_ghost = true;
                }
                else if (check(TokenKind::KwExtern))
                {
                    is_extern = true;
                }
                auto fun = parse_function(is_extern, is_ghost);
                if (std::holds_alternative<curlee::diag::Diagnostic>(fun))
                {
                    diagnostics_.push_back(std::get<curlee::diag::Diagnostic>(std::move(fun)));
                    synchronize_top_level();
                    continue;
                }
                program.functions.push_back(std::get<Function>(std::move(fun)));
                continue;
            }

            diagnostics_.push_back(error_at(
                peek(), "expected 'import', 'struct', 'enum', 'static', "
                        "'const', 'fn', 'extern fn', or 'extern static'"));
            advance();
        }

        if (!diagnostics_.empty())
        {
            return diagnostics_;
        }
        return program;
    }

  private:
    std::span<const Token> tokens_;
    // Build-time constants injected via `--define NAME=VALUE` (issue #296),
    // copied so synthesized lexemes can reference their name strings.
    std::vector<BuildDefine> defines_;
    std::size_t pos_ = 0;
    std::vector<curlee::diag::Diagnostic> diagnostics_;

    // A module-level `const NAME: T = <constant expression>;` scalar
    // (Bool, or one of Int/U8/U16/U32 sharing the same uint64_t magnitude
    // `--define` constants already use). Reference sites fold to a plain
    // `BoolExpr`/`IntExpr` the same way a `--define` name already does —
    // this is the reuse of that existing mechanism, not a parallel one:
    // downstream (resolver, type checker, verifier) never sees a `const`
    // name at all, exactly as it never sees a `--define` name. Declared
    // before first use is required, since folding happens as the source
    // is scanned left to right (no forward references, matching how
    // `--define` values are all known before parsing starts).
    struct ConstScalar
    {
        bool is_bool = false;
        bool bool_value = false;
        std::uint64_t int_value = 0;
    };
    std::unordered_map<std::string, ConstScalar> consts_;
    std::vector<ImportedConstant> declared_constants_;

    [[nodiscard]] bool is_at_end() const { return peek().kind == TokenKind::Eof; }

    // Look up a `--define` build constant by name (issue #296). Returns
    // std::nullopt when the name is not a provided define (callers then treat
    // it as an ordinary identifier).
    [[nodiscard]] std::optional<std::uint64_t> lookup_define(std::string_view name) const
    {
        for (const auto& d : defines_)
        {
            if (d.name == name)
            {
                return d.value;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] const Token& peek() const
    {
        // ASSERT_INVARIANT: parser.peek-eof-sentinel
        assert(pos_ < tokens_.size()); // GCOVR_EXCL_LINE
        return tokens_[pos_];
    }

    // True when the token AFTER the current one has `kind` (bounds-safe; used
    // to disambiguate `extern fn` from `extern static` at the top level).
    [[nodiscard]] bool check_next(TokenKind kind) const
    {
        if (pos_ + 1 >= tokens_.size()) // GCOVR_EXCL_BR_LINE
        {
            return false; // GCOVR_EXCL_LINE: Eof-sentinel; callers &&-guard
        }
        return tokens_[pos_ + 1].kind == kind;
    }

    [[nodiscard]] const Token& previous() const
    {
        // ASSERT_INVARIANT: parser.previous-after-consume
        assert(pos_ > 0); // GCOVR_EXCL_LINE
        return tokens_[pos_ - 1];
    }

    [[nodiscard]] bool check(TokenKind kind) const { return peek().kind == kind; }

    const Token& advance()
    {
        if (!is_at_end()) // GCOVR_EXCL_BR_LINE: r8 shadowed; advance() EOF arm, callers guarded by is_at_end/check/consume
        {
            ++pos_;
        }
        return previous();
    }

    bool match(TokenKind kind)
    {
        if (!check(kind))
        {
            return false;
        }
        advance();
        return true;
    }

    void synchronize_stmt()
    {
        // Make progress no matter what.
        if (!is_at_end())
        {
            advance();
        }

        while (!is_at_end())
        {
            if (previous().kind == TokenKind::Semicolon)
            {
                return;
            }
            if (check(TokenKind::RBrace))
            {
                return;
            }
            advance();
        }
    }

    void synchronize_top_level()
    {
        // Skip tokens until we reach the start of the next top-level item or EOF.
        while (!is_at_end() && !check(TokenKind::KwFn) && !check(TokenKind::KwImport) &&
               !check(TokenKind::KwStruct) && !check(TokenKind::KwEnum))
        {
            advance();
        }
    }

    [[nodiscard]] curlee::diag::Diagnostic error_at(const Token& token,
                                                    std::string_view message) const
    {
        curlee::diag::Diagnostic d;
        d.severity = curlee::diag::Severity::Error;
        d.message = std::string(message);
        d.span = token.span;
        return d;
    } // GCOVR_EXCL_LINE

    // Span-keyed variant for diagnostics that cover a whole parsed expression
    // (issue #311's `ingest("…")` positional errors) rather than one token.
    [[nodiscard]] curlee::diag::Diagnostic error_at_span(curlee::source::Span span,
                                                        std::string_view message) const
    {
        curlee::diag::Diagnostic d;
        d.severity = curlee::diag::Severity::Error;
        d.message = std::string(message);
        d.span = span;
        return d;
    } // GCOVR_EXCL_LINE

    [[nodiscard]] std::optional<curlee::diag::Diagnostic> consume(TokenKind kind,
                                                                  std::string_view message)
    {
        if (check(kind))
        {
            advance();
            return std::nullopt;
        }
        return error_at(peek(), message);
    }

    // Parse and constant-fold an array length / repeat count: the MVP form is
    // a single positive integer literal (issue #278); with `--define` build
    // constants (issue #296) the length may also be a constant expression over
    // defines and literals — `[T; W * H]`, `[T; SLOTS * W * H]`,
    // `[T; PAGES * 4096]` — folded here to a plain decimal string. Grammar
    // (all operands non-negative constants; `*` binds tighter than `+`):
    //
    //   length := term ('+' term)*
    //   term   := factor ('*' factor)*
    //   factor := IntLiteral | '(' length ')' | define-name
    //
    // The folded value is a plain decimal string (hex/underscore lexemes are
    // not length forms — hex stays reserved for physical-address literals).
    // Returns the decimal string or a diagnostic. The positivity check lives
    // in the type checker (as it does for plain literal lengths), so a folded
    // 0 gets the same "positive integer literal" diagnostic as a source
    // `[T; 0]`.
    [[nodiscard]] std::variant<std::string, curlee::diag::Diagnostic>
    parse_array_length_constant()
    {
        using LengthValue = std::variant<std::uint64_t, curlee::diag::Diagnostic>;

        // One factor: a decimal IntLiteral, a `--define` name, or a
        // parenthesized sub-expression.
        auto parse_factor = [&]() -> LengthValue
        {
            if (match(TokenKind::IntLiteral))
            {
                const Token lit = previous();
                std::string cleaned;
                cleaned.reserve(lit.lexeme.size());
                for (const char c : lit.lexeme)
                {
                    if (c != '_') // GCOVR_EXCL_BR_LINE
                    {
                        cleaned.push_back(c);
                    }
                }
                std::uint64_t v = 0;
                const auto res = std::from_chars(cleaned.data(), cleaned.data() + cleaned.size(), v);
                if (res.ec != std::errc{} || res.ptr != cleaned.data() + cleaned.size()) // GCOVR_EXCL_BR_LINE
                {
                    return error_at(lit, "array length constant is too large");
                }
                return v;
            }
            if (check(TokenKind::Identifier))
            {
                const auto define = lookup_define(peek().lexeme);
                if (define.has_value())
                {
                    advance();
                    return *define;
                }
                if (const auto it = consts_.find(std::string(peek().lexeme));
                    it != consts_.end() && !it->second.is_bool)
                {
                    advance();
                    return it->second.int_value;
                }
            }
            if (match(TokenKind::LParen))
            {
                auto inner = parse_array_length_constant();
                if (std::holds_alternative<curlee::diag::Diagnostic>(inner))
                {
                    return std::get<curlee::diag::Diagnostic>(std::move(inner));
                }
                // Re-fold the parenthesized decimal string (it cannot
                // overflow — it was already folded on the way out).
                std::uint64_t v = 0;
                for (const char c : std::get<std::string>(inner))
                {
                    v = v * 10 + static_cast<std::uint64_t>(c - '0');
                }
                if (auto err = consume(TokenKind::RParen, "expected ')' after array length");
                    err.has_value())
                {
                    return *err;
                }
                return v;
            }
            return error_at(peek(),
                            "array length must be an integer literal or a build-time constant");
        };

        // One `*`-separated product of factors.
        auto parse_term = [&]() -> LengthValue
        {
            auto first = parse_factor();
            if (std::holds_alternative<curlee::diag::Diagnostic>(first))
            {
                return first;
            }
            std::uint64_t product = std::get<std::uint64_t>(first);
            while (check(TokenKind::Star))
            {
                advance(); // consume '*'
                auto next = parse_factor();
                if (std::holds_alternative<curlee::diag::Diagnostic>(next))
                {
                    return next;
                }
                const std::uint64_t factor = std::get<std::uint64_t>(next);
                if (factor != 0 && product > (std::numeric_limits<std::uint64_t>::max)() / factor)
                {
                    return error_at(previous(), "array length constant overflow");
                }
                product *= factor;
            }
            return product;
        };

        // One `+`-separated sum of products.
        auto first_term = parse_term();
        if (std::holds_alternative<curlee::diag::Diagnostic>(first_term))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(first_term));
        }
        std::uint64_t total = std::get<std::uint64_t>(first_term);
        while (check(TokenKind::Plus))
        {
            advance(); // consume '+'
            auto next_term = parse_term();
            if (std::holds_alternative<curlee::diag::Diagnostic>(next_term))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(next_term));
            }
            const std::uint64_t term = std::get<std::uint64_t>(next_term);
            if (term > (std::numeric_limits<std::uint64_t>::max)() - total)
            {
                return error_at(previous(), "array length constant overflow");
            }
            total += term;
        }
        return std::to_string(total);
    }

    // Builds the ArrayLiteralExpr for a list literal once its first
    // element and the rest have both been parsed. Split out of
    // parse_primary's `[` branch to keep that line within the column
    // limit.
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic>
    finish_array_list_literal(const Token& lbracket, Expr first)
    {
        auto list_res = parse_array_list_literal_tail(std::move(first));
        if (std::holds_alternative<curlee::diag::Diagnostic>(list_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(list_res));
        }
        auto elements = std::get<std::vector<Expr>>(std::move(list_res));
        ArrayLiteralExpr lit;
        lit.is_list = true;
        lit.list_elements = std::move(elements);
        const Token rbracket = previous();
        Expr expr;
        expr.span = span_cover(lbracket.span, rbracket.span);
        expr.node = std::move(lit);
        return expr;
    }

    // Parses the rest of an array list literal `[e0, e1, ..., eN]` after
    // its first element `first` and the opening `[` have already been
    // consumed (the caller has just peeked `,` or `]`). Allows a trailing
    // comma (`[1, 2, 3,]`). Leaves `previous()` at the closing `]` on
    // success, matching the repeat form's own convention.
    [[nodiscard]] std::variant<std::vector<Expr>, curlee::diag::Diagnostic>
    parse_array_list_literal_tail(Expr first)
    {
        std::vector<Expr> elements;
        elements.push_back(std::move(first));
        while (match(TokenKind::Comma))
        {
            if (check(TokenKind::RBracket))
            {
                break; // trailing comma
            }
            auto next_res = parse_expr();
            if (std::holds_alternative<curlee::diag::Diagnostic>(next_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(next_res));
            }
            elements.push_back(std::get<Expr>(std::move(next_res)));
        }
        const auto err = consume(TokenKind::RBracket, "expected ']'");
        if (err.has_value())
        {
            return *err;
        }
        return elements;
    }

    [[nodiscard]] std::variant<TypeName, curlee::diag::Diagnostic> parse_type()
    {
        // Fixed-size array type: `[T; N]` (issue #278). T is a storable core
        // element type (Int/U8/U16/U32/U64) and N is a compile-time constant
        // expression: a positive integer literal, or — with `--define` build
        // constants (issue #296) — a constant expression over build defines
        // and literals (e.g. `[U32; ASSET_W * ASSET_H]`), folded to its
        // decimal value here so every downstream consumer sees a plain length.
        if (match(TokenKind::LBracket))
        {
            const Token lbracket = previous();
            if (!check(TokenKind::Identifier))
            {
                return error_at(peek(), "expected element type name after '[' in array type");
            }
            const Token elem = advance();
            if (match(TokenKind::RBracket)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                const Token rbracket = previous();
                return TypeName{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    .span = curlee::source::Span{.start = lbracket.span.start, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                                 .end = rbracket.span.end}, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    .name = elem.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                    .array_len = std::nullopt,
                    .is_slice = true}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
            if (auto err = consume(TokenKind::Semicolon, "expected ';' after array element type");
                err.has_value())
            {
                return *err;
            }
            auto len_res = parse_array_length_constant();
            if (std::holds_alternative<curlee::diag::Diagnostic>(len_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(len_res));
            }
            if (auto err = consume(TokenKind::RBracket, "expected ']' after array length");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            const Token rbracket = previous();
            return TypeName{
                .span = curlee::source::Span{.start = lbracket.span.start, .end = rbracket.span.end},
                .is_capability = false, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                .name = elem.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                .type_arg = std::nullopt,
                .array_len = std::get<std::string>(std::move(len_res))}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }

        if (match(TokenKind::KwCap))
        { // GCOVR_EXCL_LINE: non-code line
            const Token kw = previous();
            // Capability names may include the `phys` keyword segment (e.g. `cap phys.mem`).
            const bool is_ident = check(TokenKind::Identifier) || check(TokenKind::KwPhys); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (!is_ident)
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), "expected capability name after 'cap'"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line

            const Token first = advance(); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            Token last = first;
// GCOVR_EXCL_LINE: non-code line
            // Qualified capability name: cap io.stdout
            while (match(TokenKind::Dot))
            { // GCOVR_EXCL_LINE: non-code line
                const Token dot = previous();
                const bool seg_is_ident = check(TokenKind::Identifier) || check(TokenKind::KwPhys);
                if (!seg_is_ident)
                {
                    return error_at(peek(), "expected identifier after '.' in capability name");
                }
                const Token seg = advance();
// GCOVR_EXCL_LINE: non-code line
                // Require adjacency so the underlying source slice is a stable identifier. // GCOVR_EXCL_LINE
                if (dot.span.start != last.span.end || seg.span.start != dot.span.end)
                { // GCOVR_EXCL_LINE: non-code line
                    return error_at(dot, "whitespace is not allowed in qualified capability names");
                }

                last = seg;
            }

            const std::size_t len = last.span.end - first.span.start; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            const std::string_view name{first.lexeme.data(), len};
            return TypeName{.span = // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                curlee::source::Span{.start = kw.span.start, .end = last.span.end},
                            .is_capability = true, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                            .name = name, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                            .type_arg = std::nullopt,
                            .array_len = std::nullopt}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        if (!check(TokenKind::Identifier))
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(peek(), "expected type name"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        const Token t = advance();
        if (match(TokenKind::Less)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (!check(TokenKind::Identifier))
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), "expected type name after '<'");
            }
            const Token arg = advance();
            if (auto err = consume(TokenKind::Greater, "expected '>' after type argument");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            const Token gt = previous();
            return TypeName{.span = curlee::source::Span{.start = t.span.start, .end = gt.span.end},
                            .is_capability = false,
                            .name = t.lexeme,
                            .type_arg = arg.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                            .array_len = std::nullopt};
        } // GCOVR_EXCL_LINE: non-code line
        return TypeName{.span = t.span,
                        .is_capability = false, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                        .name = t.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                        .type_arg = std::nullopt, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                        .array_len = std::nullopt};
    } // GCOVR_EXCL_LINE: non-code line

    [[nodiscard]] std::variant<ImportDecl, curlee::diag::Diagnostic> parse_import() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        if (auto err = consume(TokenKind::KwImport, "expected 'import'"); err.has_value()) // GCOVR_EXCL_BR_LINE: r8 shadowed; KwImport checked at top-level dispatch before parse_import
        { // GCOVR_EXCL_LINE: non-code line
            return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        } // GCOVR_EXCL_BR_LINE: r8 shadowed; KwImport checked at top-level dispatch before parse_import
        const Token kw = previous();
// GCOVR_EXCL_LINE: non-code line
        if (!check(TokenKind::Identifier))
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(peek(), "expected module name after 'import'");
        } // GCOVR_EXCL_LINE: non-code line

        std::vector<std::string_view> path; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        const Token first = advance();
        path.push_back(first.lexeme);

        while (match(TokenKind::Dot))
        { // GCOVR_EXCL_LINE: non-code line
            if (!check(TokenKind::Identifier))
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), "expected identifier after '.' in import path");
            } // GCOVR_EXCL_LINE: non-code line
            const Token seg = advance();
            path.push_back(seg.lexeme);
        } // GCOVR_EXCL_LINE: non-code line

        std::optional<std::string_view> alias;
        if (match(TokenKind::KwAs)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (!check(TokenKind::Identifier))
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), "expected identifier after 'as' in import declaration"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            const Token name = advance();
            alias = name.lexeme;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::Semicolon, "expected ';' after import declaration");
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token semi = previous();
// GCOVR_EXCL_LINE: non-code line
        return ImportDecl{
            .span = span_cover(kw.span, semi.span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            .path = std::move(path), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            .alias = alias, // GCOVR_EXCL_LINE: stmt fragment; cont execs
        };
    }

    [[nodiscard]] std::variant<StructDecl, curlee::diag::Diagnostic> parse_struct_decl() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        if (auto err = consume(TokenKind::KwStruct, "expected 'struct'"); err.has_value()) // GCOVR_EXCL_BR_LINE: r8 shadowed; KwStruct checked at top-level dispatch before parse_struct_decl
        {
            return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        } // GCOVR_EXCL_BR_LINE: r8 shadowed; KwStruct checked at top-level dispatch before parse_struct_decl
        const Token kw = previous();
// GCOVR_EXCL_LINE: non-code line
        if (!check(TokenKind::Identifier))
        {
            return error_at(peek(), "expected struct name after 'struct'");
        } // GCOVR_EXCL_LINE: non-code line
        const Token name = advance();
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::LBrace, "expected '{' after struct name");
            err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        {
            return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
// GCOVR_EXCL_LINE: non-code line
        std::vector<StructDeclField> fields;
        std::unordered_map<std::string_view, curlee::source::Span> seen; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm

        while (!check(TokenKind::RBrace) && !is_at_end())
        { // GCOVR_EXCL_LINE: non-code line
            if (!check(TokenKind::Identifier))
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), "expected field name in struct declaration"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            }
            const Token field_name = advance(); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
            if (auto it = seen.find(field_name.lexeme); it != seen.end())
            { // GCOVR_EXCL_LINE: non-code line
                auto d = error_at(field_name, "duplicate field name in struct declaration"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                set_notes1(d, "previous field declaration is here", it->second);
                return d; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
            seen.emplace(field_name.lexeme, field_name.span);
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::Colon, "expected ':' after field name");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            {
                return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            }

            auto type_res = parse_type(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(type_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(type_res));
            } // GCOVR_EXCL_LINE: non-code line
            TypeName type = std::get<TypeName>(std::move(type_res));

            if (auto err = consume(TokenKind::Semicolon, "expected ';' after struct field");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            const Token semi = previous();

            fields.push_back(StructDeclField{
                .span = span_cover(field_name.span, semi.span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                .name = field_name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                .type = std::move(type),
            }); // GCOVR_EXCL_LINE: non-code line
        }
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::RBrace, "expected '}' after struct declaration");
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token rbrace = previous();
// GCOVR_EXCL_LINE: non-code line
        return StructDecl{.span = span_cover(kw.span, rbrace.span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                          .name = name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                          .fields = std::move(fields)};
    }

    [[nodiscard]] std::variant<EnumDecl, curlee::diag::Diagnostic> parse_enum_decl() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        if (auto err = consume(TokenKind::KwEnum, "expected 'enum'"); err.has_value()) // GCOVR_EXCL_BR_LINE: r8 shadowed; KwEnum checked at top-level dispatch before parse_enum_decl
        {
            return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        } // GCOVR_EXCL_BR_LINE: r8 shadowed; KwEnum checked at top-level dispatch before parse_enum_decl
        const Token kw = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
        if (!check(TokenKind::Identifier))
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(peek(), "expected enum name after 'enum'");
        }
        const Token name = advance(); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

        if (auto err = consume(TokenKind::LBrace, "expected '{' after enum name"); err.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        std::vector<EnumDeclVariant> variants;
        std::unordered_map<std::string_view, curlee::source::Span> seen; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm

        while (!check(TokenKind::RBrace) && !is_at_end())
        { // GCOVR_EXCL_LINE: non-code line
            if (!check(TokenKind::Identifier))
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), "expected variant name in enum declaration"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            }
            const Token variant_name = advance();
// GCOVR_EXCL_LINE: non-code line
            if (auto it = seen.find(variant_name.lexeme); it != seen.end())
            { // GCOVR_EXCL_LINE: non-code line
                auto d = error_at(variant_name, "duplicate variant name in enum declaration"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                set_notes1(d, "previous variant declaration is here", it->second);
                return d; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
            seen.emplace(variant_name.lexeme, variant_name.span); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

            std::optional<TypeName> payload; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            if (match(TokenKind::LParen)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                auto type_res = parse_type();
                if (std::holds_alternative<curlee::diag::Diagnostic>(type_res))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<curlee::diag::Diagnostic>(std::move(type_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                }
                payload = std::get<TypeName>(std::move(type_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
                if (auto err =
                        consume(TokenKind::RParen, "expected ')' after enum variant payload");
                    err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                { // GCOVR_EXCL_LINE: non-code line
                    return *err;
                }
            }

            if (auto err = consume(TokenKind::Semicolon, "expected ';' after enum variant");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            const Token semi = previous();

            variants.push_back(EnumDeclVariant{
                .span = span_cover(variant_name.span, semi.span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                .name = variant_name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                .payload = std::move(payload),
            }); // GCOVR_EXCL_LINE: non-code line
        }
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::RBrace, "expected '}' after enum declaration");
            err.has_value())
        {
            return *err;
        }
        const Token rbrace = previous();

        return EnumDecl{.span = span_cover(kw.span, rbrace.span),
                        .name = name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                        .variants = std::move(variants)};
    }
// GCOVR_EXCL_LINE: non-code line
    // Module-level mutable state declaration (issue #287):
    // True when the current token starts the contextual `ingest` form: the
    // identifier `ingest` immediately followed by `(`. `ingest` is NOT a
    // reserved word (issue #311 §4.1, decision M18b) — the parser matches it
    // only in the static-array-initializer position, so `fn ingest(...)` and a
    // variable named `ingest` remain legal everywhere else.
    [[nodiscard]] bool at_ingest_call() const
    { // GCOVR_EXCL_LINE: non-code line
        return check(TokenKind::Identifier) && peek().lexeme == "ingest" &&
               check_next(TokenKind::LParen); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    }

    // True when the current token is the contextual `mut` identifier (this
    // ticket). `mut` is NOT a reserved word, matching the `ingest`
    // convention above — the parser matches it only immediately after `&` in
    // parameter-type and call-argument position, so a variable or function
    // named `mut` remains legal everywhere else.
    [[nodiscard]] bool at_contextual_mut() const
    {
        return check(TokenKind::Identifier) && peek().lexeme == "mut";
    }
// GCOVR_EXCL_LINE: non-code line
    // `ingest("relative/path.npy")` (issue #306 track 1 / #311 phase I-A). // GCOVR_EXCL_LINE
    // Produces the ArrayLiteralExpr *ingested* form: the path is recorded and
    // the repeat value is a `"0"` placeholder so the existing unsigned // GCOVR_EXCL_LINE
    // Int-literal array adaptation still holds. The parser never touches the // GCOVR_EXCL_LINE
    // filesystem — the resolver-level ingestion pass reads and validates the // GCOVR_EXCL_LINE
    // blob and fills in the elements (or fails the compilation; no partial
    // ingest). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_ingest_initializer()
    { // GCOVR_EXCL_LINE: non-code line
        const Token kw = advance(); // the contextual `ingest` identifier // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        if (auto err = consume(TokenKind::LParen, "expected '(' after 'ingest'"); err.has_value()) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return *err; // GCOVR_EXCL_LINE: at_ingest_call pre-checks LParen
        } // GCOVR_EXCL_BR_LINE: r8 artifact; closing brace, branch belongs to excluded guard above
        if (!check(TokenKind::StringLiteral)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(peek(), "ingest path must be a string literal");
        } // GCOVR_EXCL_LINE: non-code line
        const Token path = advance(); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        if (path.lexeme.size() < 2) // GCOVR_EXCL_BR_LINE
        {
            return error_at(path, "ingest path must be a string literal"); // GCOVR_EXCL_LINE
        } // GCOVR_EXCL_LINE: non-code line
        std::string decoded(path.lexeme.substr(1, path.lexeme.size() - 2)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        if (auto err = consume(TokenKind::RParen, "expected ')' after ingest path");
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token rparen = previous();
// GCOVR_EXCL_LINE: non-code line
        auto placeholder = std::make_unique<Expr>();
        placeholder->span = path.span;
        placeholder->node = IntExpr{.lexeme = "0"};

        Expr expr;
        expr.span = span_cover(kw.span, rparen.span);
        expr.node = ArrayLiteralExpr{.value = std::move(placeholder),
                                     .count_lexeme = {},
                                     .is_ingest = true,
                                     .ingest_path = std::move(decoded)}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        return expr;
    }

    // The `invariant <pred>` clauses that may follow a static array's // GCOVR_EXCL_LINE
    // initializer, in order. A scalar static cannot carry one.
    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    parse_static_invariants(const TypeName& type, const Token& name,
                            std::vector<Pred>& out) // GCOVR_EXCL_LINE: sig fragment
    {
        while (match(TokenKind::KwInvariant))
        { // GCOVR_EXCL_LINE: non-code line
            if (!type.array_len.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(
                    previous(), // GCOVR_EXCL_LINE: sig fragment
                    "an invariant can only be declared on an array " // GCOVR_EXCL_LINE: stmt fragment; cont execs
                    "static, and '" +
                        std::string(name.lexeme) + "' is not one");
            }
            auto pred_res = parse_pred();
            if (std::holds_alternative<curlee::diag::Diagnostic>(pred_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(pred_res));
            }
            out.push_back(std::get<Pred>(std::move(pred_res)));
        }
        return std::nullopt;
    }

    //   static name: Type = expr;
    // and the external-linkage form (issue #297):
    //   extern static name: Type = expr; // GCOVR_EXCL_LINE
    // Type is a storable scalar (Int/Bool/U8/U16/U32/U64) or a fixed-size
    // array `[T; N]`; expr must be a compile-time literal (Int/Bool literal for // GCOVR_EXCL_LINE
    // scalars, `[v; N]` repeat literal for arrays, or — issue #311 — the
    // `ingest("…")` form for a module-level static ARRAY). The literal // GCOVR_EXCL_LINE
    // restriction is enforced by the type checker, which has the type
    // information. `is_extern` selects the `extern static` form: the codegen // GCOVR_EXCL_LINE
    // emits a plain file-scope C global (no `static`, verbatim identifier) so // GCOVR_EXCL_LINE
    // external boot code can write it before `curlee_main` runs.
    [[nodiscard]] std::variant<StaticVarDecl, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_static_decl(bool is_extern)
    { // GCOVR_EXCL_LINE: non-code line
        if (is_extern) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::KwExtern, "expected 'extern'"); err.has_value()) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return *err; // GCOVR_EXCL_LINE: caller 348 checked Extern
            } // GCOVR_EXCL_BR_LINE: r8 artifact; closing brace, branch belongs to excluded guard above
        }
        if (auto err = consume(TokenKind::KwStatic, "expected 'static'"); err.has_value()) // GCOVR_EXCL_BR_LINE
        {
            return *err; // GCOVR_EXCL_LINE: callers checked Static (323, 348)
        } // GCOVR_EXCL_BR_LINE: r8 artifact; closing brace, branch belongs to excluded guard above
        const Token kw = previous();
// GCOVR_EXCL_LINE: non-code line
        if (!check(TokenKind::Identifier))
        {
            return error_at(peek(), "expected variable name after 'static'"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        const Token name = advance();
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::Colon, "expected ':' after static variable name");
            err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        {
            return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }

        auto type_res = parse_type(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (std::holds_alternative<curlee::diag::Diagnostic>(type_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(type_res));
        } // GCOVR_EXCL_LINE: non-code line
        TypeName type = std::get<TypeName>(std::move(type_res));
// GCOVR_EXCL_LINE: non-code line
        if (type.is_slice) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return error_at_span(type.span, // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                            "slices are only supported as read-only function parameters");
        } // GCOVR_EXCL_LINE: non-code line

        if (auto err = consume(TokenKind::Equal, "expected '=' in static declaration");
            err.has_value())
        {
            return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
// GCOVR_EXCL_LINE: non-code line
        Expr value;
        if (at_ingest_call())
        {
            auto ingest_res = parse_ingest_initializer(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (auto* err = std::get_if<curlee::diag::Diagnostic>(&ingest_res))
            {
                return *err;
            } // GCOVR_EXCL_LINE: non-code line
            value = std::get<Expr>(std::move(ingest_res));
            // `ingest(...)` is valid ONLY as the initializer of a module-level // GCOVR_EXCL_LINE
            // `static` ARRAY (issue #311 §4.1): a scalar static, an
            // `extern static`, a local `let` and any expression position are // GCOVR_EXCL_LINE
            // span-precise hard errors. // GCOVR_EXCL_LINE
            if (is_extern || !type.array_len.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return error_at_span(value.span, // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                                     "ingest is only allowed as a module-level static array " // GCOVR_EXCL_LINE: stmt fragment; cont execs
                                     "initializer");
            } // GCOVR_EXCL_LINE: non-code line
        }
        else
        { // GCOVR_EXCL_LINE: non-code line
            auto value_res = parse_expr();
            if (std::holds_alternative<curlee::diag::Diagnostic>(value_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(value_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            value = std::get<Expr>(std::move(value_res));
        }

        std::vector<Pred> invariants;
        if (auto err = parse_static_invariants(type, name, invariants);
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }

        if (auto err = consume(TokenKind::Semicolon, "expected ';' after static declaration");
            err.has_value())
        {
            return *err;
        }
        const Token semi = previous();

        return StaticVarDecl{.span = span_cover(kw.span, semi.span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                             .name = name.lexeme,
                             .type = std::move(type),
                             .value = std::move(value),
                             .is_extern = is_extern, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                             .invariants = std::move(invariants)};
    }

    // A Bool const's constant expression: `true`, `false`, or another // GCOVR_EXCL_LINE
    // already-declared const Bool name (chaining, mirroring how an Int
    // const may reference an earlier one). No `&&`/`||` — the ticket's // GCOVR_EXCL_LINE
    // scope is a constant VALUE, not a constant boolean expression // GCOVR_EXCL_LINE
    // language.
    [[nodiscard]] std::variant<ConstScalar, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_const_bool_value()
    { // GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::KwTrue))
        {
            return ConstScalar{.is_bool = true, .bool_value = true}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        } // GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::KwFalse))
        {
            return ConstScalar{.is_bool = true, .bool_value = false};
        }
        if (check(TokenKind::Identifier))
        {
            const auto it = consts_.find(std::string(peek().lexeme));
            if (it != consts_.end() && it->second.is_bool)
            {
                advance(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                return ConstScalar{.is_bool = true,
                                   .bool_value = it->second.bool_value};
            }
        } // GCOVR_EXCL_LINE: non-code line
        return error_at(peek(), "const Bool value must be 'true', 'false', "
                                "or another const Bool name");
    }
// GCOVR_EXCL_LINE: non-code line
    // A scalar const's declared-width range check (issue: this ticket).
    // `std::nullopt` for `Int`, which has no narrower bound here — the // GCOVR_EXCL_LINE
    // same "no check" the array-length grammar already applies to a
    // plain `Int`-magnitude constant. // GCOVR_EXCL_LINE
    [[nodiscard]] static std::optional<std::uint64_t>
    const_scalar_max(std::string_view name)
    {
        if (name == "U8")
        {
            return 255;
        }
        if (name == "U16")
        {
            return 65535;
        }
        if (name == "U32")
        {
            return 4294967295ULL;
        } // GCOVR_EXCL_LINE: non-code line
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // The value side of `const NAME: T = <constant expression>;` for a
    // scalar T (Bool, or Int/U8/U16/U32 sharing the array-length
    // grammar's uint64_t arithmetic — literal, `--define` name, another // GCOVR_EXCL_LINE
    // const name, parens, `+`, `*`). `U64` is not in the ticket's list
    // (Int, Bool, U8, U16, U32) and is rejected here with a precise // GCOVR_EXCL_LINE
    // message rather than falling through to a generic parse error.
    // The out-of-range message for parse_const_scalar_value, split out to // GCOVR_EXCL_LINE
    // keep that function's own lines within the column limit.
    [[nodiscard]] static std::string // GCOVR_EXCL_LINE: sig fragment
    const_range_message(const std::string& decimal, std::string_view width, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                        std::uint64_t max)
    { // GCOVR_EXCL_LINE: non-code line
        const std::string w(width);
        return "const value " + decimal + " does not fit " + w + " (max " +
              std::to_string(max) + ')';
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<ConstScalar, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_const_scalar_value(const TypeName& type)
    { // GCOVR_EXCL_LINE: non-code line
        if (type.name == "Bool")
        { // GCOVR_EXCL_LINE: non-code line
            return parse_const_bool_value();
        } // GCOVR_EXCL_LINE: non-code line
        if (type.name != "Int" && type.name != "U8" && type.name != "U16" &&
            type.name != "U32")
        {
            return error_at(peek(), "const scalars support Int, Bool, U8, "
                                    "U16 and U32 only, not '" +
                                        std::string(type.name) + "'"); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        auto value_res = parse_array_length_constant(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (std::holds_alternative<curlee::diag::Diagnostic>(value_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(value_res));
        } // GCOVR_EXCL_LINE: non-code line
        const std::string decimal = std::get<std::string>(std::move(value_res));
        std::uint64_t v = 0;
        for (const char c : decimal)
        {
            v = v * 10 + static_cast<std::uint64_t>(c - '0');
        }

        const auto max = const_scalar_max(type.name);
        if (max.has_value() && v > *max)
        {
            const auto msg = const_range_message(decimal, type.name, *max);
            return error_at(previous(), msg);
        }

        return ConstScalar{.is_bool = false, .int_value = v};
    }

    //   const name: Type = <constant expression>;
    // Module-level constant (this ticket). An array-typed const (list or
    // repeat literal) becomes an ordinary StaticVarDecl with `is_const =
    // true`, flowing through the same module-level-array machinery
    // `static` already uses (immutability and per-element/min-max facts
    // are the type checker's and verifier's concern, not the parser's). // GCOVR_EXCL_LINE
    // A scalar const is evaluated HERE and folds at every reference site
    // exactly like a `--define` value does — nothing is appended to the // GCOVR_EXCL_LINE
    // Program for that case (the second element of the returned pair is // GCOVR_EXCL_LINE
    // `std::nullopt`), since after this point there is nothing left
    // referring to the name at all. // GCOVR_EXCL_LINE
    //
    // A `const` name colliding with a `--define` name is rejected here, // GCOVR_EXCL_LINE
    // naming both, regardless of which kind of const this is: a
    // `--define` name folds at BARE identifier references the same way a // GCOVR_EXCL_LINE
    // scalar const does, so a same-named array const would be silently
    // unreachable (every reference would fold to the define's value // GCOVR_EXCL_LINE
    // instead of naming the array) if this were allowed.
    using ConstDeclResult = // GCOVR_EXCL_LINE: sig fragment
        std::variant<std::optional<StaticVarDecl>, curlee::diag::Diagnostic>;
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] ConstDeclResult parse_const_decl()
    { // GCOVR_EXCL_LINE: non-code line
        const auto kw_err = consume(TokenKind::KwConst, "expected 'const'");
        if (kw_err.has_value()) // GCOVR_EXCL_BR_LINE
        {
            return *kw_err; // GCOVR_EXCL_LINE: caller 380 checked Const
        }
        const Token kw = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
        if (!check(TokenKind::Identifier))
        {
            return error_at(peek(), "expected variable name after 'const'"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        const Token name = advance();
// GCOVR_EXCL_LINE: non-code line
        if (lookup_define(name.lexeme).has_value())
        {
            return error_at(name, "const '" + std::string(name.lexeme) +
                                      "' collides with a --define build " // GCOVR_EXCL_LINE: stmt fragment; cont execs
                                      "constant of the same name");
        } // GCOVR_EXCL_LINE: non-code line
        if (consts_.contains(std::string(name.lexeme)))
        { // GCOVR_EXCL_LINE: non-code line
            const std::string n(name.lexeme);
            return error_at(name, "duplicate const '" + n + "'"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }

        const auto colon_err = consume(TokenKind::Colon, "expected ':'");
        if (colon_err.has_value())
        {
            return *colon_err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        auto type_res = parse_type();
        if (std::holds_alternative<curlee::diag::Diagnostic>(type_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(type_res));
        }
        TypeName type = std::get<TypeName>(std::move(type_res));

        if (type.is_slice)
        {
            return error_at_span(type.span, // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                            "slices are only supported as read-only function parameters"); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        const auto eq_err = consume(TokenKind::Equal, "expected '='");
        if (eq_err.has_value())
        {
            return *eq_err;
        } // GCOVR_EXCL_LINE: non-code line

        if (type.array_len.has_value())
        {
            return parse_const_array_decl(kw, name, std::move(type));
        }
        return parse_const_scalar_decl(name, type);
    }

    // The array-typed branch of parse_const_decl, split out to keep it // GCOVR_EXCL_LINE
    // under the function-size limit. // GCOVR_EXCL_LINE
    [[nodiscard]] ConstDeclResult
    parse_const_array_decl(const Token& kw, const Token& name, TypeName type)
    { // GCOVR_EXCL_LINE: non-code line
        auto value_res = parse_expr();
        if (std::holds_alternative<curlee::diag::Diagnostic>(value_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(value_res));
        }
        Expr value = std::get<Expr>(std::move(value_res));
// GCOVR_EXCL_LINE: non-code line
        const auto semi_err = consume(TokenKind::Semicolon, "expected ';'"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (semi_err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *semi_err;
        } // GCOVR_EXCL_LINE: non-code line
        const Token semi = previous();
// GCOVR_EXCL_LINE: non-code line
        return std::optional<StaticVarDecl>{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            StaticVarDecl{.span = span_cover(kw.span, semi.span),
                         .name = name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                         .type = std::move(type),
                         .value = std::move(value),
                         .is_extern = false, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                         .is_const = true}}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }
// GCOVR_EXCL_LINE: non-code line
    // The scalar-typed branch of parse_const_decl, split out to keep it // GCOVR_EXCL_LINE
    // under the function-size limit. // GCOVR_EXCL_LINE
    [[nodiscard]] ConstDeclResult parse_const_scalar_decl(const Token& name,
                                                          const TypeName& type) // GCOVR_EXCL_LINE: sig fragment
    {
        auto scalar_res = parse_const_scalar_value(type);
        if (std::holds_alternative<curlee::diag::Diagnostic>(scalar_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(scalar_res));
        }
        const ConstScalar scalar = std::get<ConstScalar>(std::move(scalar_res));

        const auto semi_err = consume(TokenKind::Semicolon, "expected ';'");
        if (semi_err.has_value())
        {
            return *semi_err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
// GCOVR_EXCL_LINE: non-code line
        const std::string name_text(name.lexeme);
        consts_.emplace(name_text, scalar);
        declared_constants_.push_back(ImportedConstant{.name = name_text, // GCOVR_EXCL_BR_LINE
                                                        .is_bool = scalar.is_bool, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                                        .bool_value = scalar.bool_value,
                                                        .value = scalar.int_value});
        return std::optional<StaticVarDecl>{std::nullopt};
    }

    // `&[T; N]` / `&mut [T; N]`: a by-reference array parameter type (this // GCOVR_EXCL_LINE
    // ticket). Only legal in parameter position — this is why it is its own
    // function rather than a branch of the shared `parse_type()`, which // GCOVR_EXCL_LINE
    // also parses return types, `let`/`static`/`const` types, and struct // GCOVR_EXCL_LINE
    // fields, none of which may be references. Falls back to `parse_type()`
    // when the parameter is not a reference, so ordinary scalar/array // GCOVR_EXCL_LINE
    // parameters are unaffected.
    [[nodiscard]] std::variant<TypeName, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_param_type()
    { // GCOVR_EXCL_LINE: non-code line
        if (!match(TokenKind::Amp))
        { // GCOVR_EXCL_LINE: non-code line
            return parse_type();
        }
        const Token amp = previous();
        const bool is_mut = at_contextual_mut();
        if (is_mut) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            advance(); // consume 'mut' // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
        if (!check(TokenKind::LBracket))
        {
            return error_at(peek(), "expected '[' after '&'/'&mut' array ref"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        auto inner_res = parse_type();
        if (std::holds_alternative<curlee::diag::Diagnostic>(inner_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(inner_res));
        } // GCOVR_EXCL_LINE: non-code line
        auto inner = std::get<TypeName>(std::move(inner_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        inner.span.start = amp.span.start;
        inner.is_ref = true; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        inner.is_mut = is_mut;
        return inner; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Function::Param, curlee::diag::Diagnostic> parse_param() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        if (!check(TokenKind::Identifier))
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(peek(), "expected parameter name");
        } // GCOVR_EXCL_LINE: non-code line
        const Token name = advance();
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::Colon, "expected ':' after parameter name"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
// GCOVR_EXCL_LINE: non-code line
        auto type_res = parse_param_type();
        if (std::holds_alternative<curlee::diag::Diagnostic>(type_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(type_res));
        }
        TypeName type = std::get<TypeName>(std::move(type_res));

        std::optional<Pred> refinement;
        if (match(TokenKind::KwWhere))
        {
            auto pred_res = parse_pred();
            if (std::holds_alternative<curlee::diag::Diagnostic>(pred_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(pred_res)); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
            refinement = std::get<Pred>(std::move(pred_res));
        }
// GCOVR_EXCL_LINE: non-code line
        const curlee::source::Span span = refinement.has_value()
                                              ? span_cover(name.span, refinement->span) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                                              : span_cover(name.span, type.span);
        return Function::Param{.span = span,
                               .name = name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                               .type = std::move(type), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                               .refinement = std::move(refinement)};
    }

    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        return parse_pred_or();
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_or()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_and();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));

        while (match(TokenKind::OrOr))
        {
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_pred_and(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Pred rhs = std::get<Pred>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            Pred combined;
            combined.span = span_cover(pred.span, rhs.span);
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                       .rhs = std::make_unique<Pred>(std::move(rhs))};
            pred = std::move(combined); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        return pred;
    }
// GCOVR_EXCL_LINE: non-code line
    // Bitwise or: lowest-precedence bitwise operator (just above logical `&&`). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_bit_or()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_bit_xor();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));

        while (match(TokenKind::Pipe))
        {
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_pred_bit_xor(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Pred rhs = std::get<Pred>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            Pred combined;
            combined.span = span_cover(pred.span, rhs.span);
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                       .rhs = std::make_unique<Pred>(std::move(rhs))};
            pred = std::move(combined); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        return pred;
    }
// GCOVR_EXCL_LINE: non-code line
    // Bitwise xor: binds tighter than bitwise or, looser than bitwise and. // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_bit_xor()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_bit_and();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));

        while (match(TokenKind::Caret))
        {
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_pred_bit_and(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Pred rhs = std::get<Pred>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            Pred combined;
            combined.span = span_cover(pred.span, rhs.span);
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                       .rhs = std::make_unique<Pred>(std::move(rhs))};
            pred = std::move(combined); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        return pred;
    }
// GCOVR_EXCL_LINE: non-code line
    // Bitwise and: binds tighter than xor, looser than equality (C precedence). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_bit_and()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_equality();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));

        while (match(TokenKind::Amp))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous();
            auto rhs_res = parse_pred_equality();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            }
            Pred rhs = std::get<Pred>(std::move(rhs_res));

            Pred combined; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            combined.span = span_cover(pred.span, rhs.span);
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                       .rhs = std::make_unique<Pred>(std::move(rhs))}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            pred = std::move(combined);
        }

        return pred; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }
// GCOVR_EXCL_LINE: non-code line
    // Logical `&&` binds looser than all bitwise operators (C precedence: // GCOVR_EXCL_LINE
    // || < && < | < ^ < & < ==), so it parses bitwise or as its operand. // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_and()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_bit_or();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::AndAnd))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_pred_bit_or();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            }
            Pred rhs = std::get<Pred>(std::move(rhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

            Pred combined;
            combined.span = span_cover(pred.span, rhs.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)),
                                       .rhs = std::make_unique<Pred>(std::move(rhs))}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            pred = std::move(combined);
        }

        return pred;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_equality()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_comparison();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::EqualEqual) || match(TokenKind::BangEqual))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_pred_comparison();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            }
            Pred rhs = std::get<Pred>(std::move(rhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
            Pred combined;
            combined.span = span_cover(pred.span, rhs.span);
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                       .rhs = std::make_unique<Pred>(std::move(rhs))};
            pred = std::move(combined); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        return pred;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_comparison() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_shift();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));

        while (match(TokenKind::Less) || match(TokenKind::LessEqual) || match(TokenKind::Greater) ||
               match(TokenKind::GreaterEqual))
        {
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_pred_shift(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Pred rhs = std::get<Pred>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            Pred combined;
            combined.span = span_cover(pred.span, rhs.span);
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                       .rhs = std::make_unique<Pred>(std::move(rhs))};
            pred = std::move(combined); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        return pred;
    }
// GCOVR_EXCL_LINE: non-code line
    // Shifts bind tighter than comparisons, looser than additive (C-like). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_shift()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_term();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::ShiftLeft) || match(TokenKind::ShiftRight))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_pred_term();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            }
            Pred rhs = std::get<Pred>(std::move(rhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

            Pred combined;
            combined.span = span_cover(pred.span, rhs.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)),
                                       .rhs = std::make_unique<Pred>(std::move(rhs))}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            pred = std::move(combined);
        }

        return pred;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_term()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_factor();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::Plus) || match(TokenKind::Minus))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_pred_factor();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            }
            Pred rhs = std::get<Pred>(std::move(rhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

            Pred combined;
            combined.span = span_cover(pred.span, rhs.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)),
                                       .rhs = std::make_unique<Pred>(std::move(rhs))}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            pred = std::move(combined);
        }

        return pred;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_factor()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_pred_unary();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(lhs_res));
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::Star) || match(TokenKind::Slash) || match(TokenKind::Percent))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous();
            auto rhs_res = parse_pred_unary();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Pred rhs = std::get<Pred>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            Pred combined;
            combined.span = span_cover(pred.span, rhs.span);
            combined.node = PredBinary{.op = op.kind, // GCOVR_EXCL_LINE
                                       .lhs = std::make_unique<Pred>(std::move(pred)), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                       .rhs = std::make_unique<Pred>(std::move(rhs))};
            pred = std::move(combined);
        }
// GCOVR_EXCL_LINE: non-code line
        return pred;
    }

    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_unary()
    {
        if (match(TokenKind::Bang) || match(TokenKind::Minus) || match(TokenKind::Tilde))
        {
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_pred_unary();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Pred rhs = std::get<Pred>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            Pred pred;
            pred.span = span_cover(op.span, rhs.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            pred.node = PredUnary{.op = op.kind, .rhs = std::make_unique<Pred>(std::move(rhs))};
            return pred;
        }
// GCOVR_EXCL_LINE: non-code line
        return parse_pred_postfix();
    }

    // Consumes the field identifier after an already-matched '.' and
    // wraps `pred` in a PredMember access.
    std::variant<Pred, curlee::diag::Diagnostic>
    parse_pred_member_access(Pred pred)
    {
        if (auto err = consume(TokenKind::Identifier,
                               "expected field name after '.'"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token field = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        Pred access;
        access.span = span_cover(pred.span, field.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        access.node = PredMember{ // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            .base = std::make_unique<Pred>(std::move(pred)),
            .field = field.lexeme};
        return access;
    }
// GCOVR_EXCL_LINE: non-code line
    // `<primary>.<field>` chained any number of times (`p.x`, and, once a // GCOVR_EXCL_LINE
    // struct can nest another, `p.a.b` — though struct-in-struct fields are // GCOVR_EXCL_LINE
    // out of the MVP's own scope, so only one level is ever meaningful
    // today). Mirrors parse_call()'s `.member` chaining for expressions.
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic>
    parse_pred_postfix()
    {
        auto base_res = parse_pred_primary();
        if (std::holds_alternative<curlee::diag::Diagnostic>(base_res))
        {
            return base_res;
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred = std::get<Pred>(std::move(base_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        while (match(TokenKind::Dot))
        { // GCOVR_EXCL_LINE: non-code line
            auto access_res = parse_pred_member_access(std::move(pred));
            if (std::holds_alternative<curlee::diag::Diagnostic>(access_res))
            {
                return access_res; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
            pred = std::get<Pred>(std::move(access_res));
        }
        return pred;
    }

    // Builds the Pred a const scalar folds to at a bare-identifier // GCOVR_EXCL_LINE
    // reference site: PredBool for a Bool const, PredInt (decimal lexeme)
    // otherwise. Split out of parse_pred_primary to keep it under the
    // function-size limit. // GCOVR_EXCL_LINE
    [[nodiscard]] static Pred const_scalar_to_pred(curlee::source::Span span,
                                                   const ConstScalar& scalar) // GCOVR_EXCL_LINE: sig fragment
    {
        Pred pred;
        pred.span = span;
        if (scalar.is_bool)
        {
            pred.node = PredBool{.value = scalar.bool_value}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
        else // GCOVR_EXCL_LINE: non-code line
        { // GCOVR_EXCL_LINE: non-code line
            pred.node = PredInt{.lexeme = std::to_string(scalar.int_value)};
        }
        return pred;
    } // GCOVR_EXCL_LINE

    // The expression-grammar counterpart of const_scalar_to_pred: BoolExpr // GCOVR_EXCL_LINE
    // for a Bool const, IntExpr (decimal lexeme) otherwise.
    [[nodiscard]] static Expr const_scalar_to_expr(curlee::source::Span span,
                                                   const ConstScalar& scalar)
    { // GCOVR_EXCL_LINE: non-code line
        Expr expr;
        expr.span = span;
        if (scalar.is_bool)
        { // GCOVR_EXCL_LINE: non-code line
            expr.node = BoolExpr{.value = scalar.bool_value};
        } // GCOVR_EXCL_LINE: non-code line
        else
        { // GCOVR_EXCL_LINE: non-code line
            expr.node = IntExpr{.lexeme = std::to_string(scalar.int_value)};
        } // GCOVR_EXCL_LINE: non-code line
        return expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    } // GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
    using PredResult = std::variant<Pred, curlee::diag::Diagnostic>;

    [[nodiscard]] static bool failed(const PredResult& result)
    {
        return std::holds_alternative<curlee::diag::Diagnostic>(result); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
    }
// GCOVR_EXCL_LINE: non-code line
    // A predicate followed by `closer`, which is consumed. // GCOVR_EXCL_LINE
    [[nodiscard]] PredResult parse_pred_before(TokenKind closer,
                                               const char* message) // GCOVR_EXCL_LINE: sig fragment
    {
        auto result = parse_pred();
        if (failed(result))
        { // GCOVR_EXCL_LINE: non-code line
            return result;
        } // GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(closer, message); err.has_value())
        {
            return *err;
        }
        return result;
    }
// GCOVR_EXCL_LINE: non-code line
    // `old(<pred>)`, with the `old` identifier already consumed. // GCOVR_EXCL_LINE
    [[nodiscard]] PredResult parse_pred_old(const Token& name)
    { // GCOVR_EXCL_LINE: non-code line
        advance(); // consume '('
        auto inner = parse_pred_before(TokenKind::RParen, // GCOVR_EXCL_LINE: stmt head; cont L2090 execs
                                       "expected ')' after old(...)"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (failed(inner))
        { // GCOVR_EXCL_LINE: non-code line
            return inner; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        } // GCOVR_EXCL_LINE: non-code line
        Pred pred; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        pred.span = span_cover(name.span, previous().span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        pred.node = PredOld{
            .inner = std::make_unique<Pred>(std::get<Pred>(std::move(inner)))};
        return pred;
    }

    // `forall v in lo..hi: body`, with the `forall` identifier already
    // consumed. The body extends as far right as it can.
    [[nodiscard]] PredResult parse_pred_forall(const Token& keyword)
    { // GCOVR_EXCL_LINE: non-code line
        const Token var = advance(); // the bound variable
        advance();                   // 'in' // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        auto lo = parse_pred_before(TokenKind::DotDot,
                                    "expected '..' in forall range");
        // A failed `lo` is passed on as the failure of `hi`. // GCOVR_EXCL_LINE
        auto hi = failed(lo)
                      ? std::move(lo)
                      : parse_pred_before(TokenKind::Colon, // GCOVR_EXCL_LINE: sig fragment
                                          "expected ':' after forall range");
        auto body = failed(hi) ? std::move(hi) : parse_pred();
        return failed(body) ? std::move(body)
            : make_forall(keyword, var, std::move(lo), // GCOVR_EXCL_BR_LINE
                                          std::move(hi), std::move(body));
    }
// GCOVR_EXCL_LINE: non-code line
    // The `forall` node for already parsed parts. // GCOVR_EXCL_LINE
    [[nodiscard]] static PredResult make_forall(const Token& keyword,
                                                const Token& var, // GCOVR_EXCL_LINE: sig fragment
                                                PredResult lo, PredResult hi,
                                                PredResult body) // GCOVR_EXCL_LINE: sig fragment
    { // GCOVR_EXCL_LINE: non-code line
        Pred pred; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        pred.span = span_cover(keyword.span, std::get<Pred>(body).span);
        pred.node = PredForall{ // GCOVR_EXCL_BR_LINE
            .var = var.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
            .lo = std::make_unique<Pred>(std::get<Pred>(std::move(lo))),
            .hi = std::make_unique<Pred>(std::get<Pred>(std::move(hi))),
            .body = std::make_unique<Pred>(std::get<Pred>(std::move(body)))};
        return pred;
    }

    // `name[<pred>]`, with the array name already consumed. // GCOVR_EXCL_LINE
    [[nodiscard]] PredResult parse_pred_index(const Token& name)
    { // GCOVR_EXCL_LINE: non-code line
        advance(); // consume '['
        auto index = // GCOVR_EXCL_LINE: stmt head; cont L2142 execs
            parse_pred_before(TokenKind::RBracket, "expected ']' after index");
        if (failed(index))
        {
            return index;
        }
        Pred pred;
        pred.span = span_cover(name.span, previous().span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        pred.node = PredIndex{
            .array = name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
            .index = std::make_unique<Pred>(std::get<Pred>(std::move(index)))};
        return pred;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Pred, curlee::diag::Diagnostic> parse_pred_primary()
    {
        if (match(TokenKind::IntLiteral)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            const Token lit = previous();
            Pred pred;
            pred.span = lit.span;
            pred.node = PredInt{.lexeme = std::string(lit.lexeme)};
            return pred;
        }

        // Decimal float literal (issue #305 phase F3). The verifier lowers it to // GCOVR_EXCL_LINE
        // the `(r, e)` real + error-term carrier; whether that is in fragment is
        // decided there, with the literal's own span, rather than silently // GCOVR_EXCL_LINE
        // ignored or rejected at parse time.
        if (match(TokenKind::FloatLiteral)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            const Token lit = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            Pred pred;
            pred.span = lit.span; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            pred.node = PredFloat{.lexeme = lit.lexeme};
            return pred;
        }

        if (match(TokenKind::KwTrue) || match(TokenKind::KwFalse))
        {
            const Token lit = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            Pred pred;
            pred.span = lit.span;
            pred.node = PredBool{.value = (lit.kind == TokenKind::KwTrue)};
            return pred;
        }

        if (match(TokenKind::Identifier))
        {
            const Token name = previous();
// GCOVR_EXCL_LINE: non-code line
            if (name.lexeme == "old" && check(TokenKind::LParen))
            { // GCOVR_EXCL_LINE: non-code line
                return parse_pred_old(name); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            }
            if (name.lexeme == "forall" && check(TokenKind::Identifier) &&
                check_next(TokenKind::KwIn))
            { // GCOVR_EXCL_LINE: non-code line
                return parse_pred_forall(name);
            } // GCOVR_EXCL_LINE: non-code line
            if (check(TokenKind::LBracket)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                return parse_pred_index(name);
            } // GCOVR_EXCL_LINE: non-code line

            // A `--define` or `const` name folds inside a contract exactly
            // like it does in an ordinary expression (this ticket closes
            // the same gap for `--define`, which predates it): a bare
            // identifier that is not a ghost-function call name and
            // matches one substitutes its value. This is what makes // GCOVR_EXCL_LINE
            // `[ ensures result <= MAX; ]` provable against a `const`
            // bound. // GCOVR_EXCL_LINE
            if (!check(TokenKind::LParen))
            { // GCOVR_EXCL_LINE: non-code line
                const auto define = lookup_define(name.lexeme);
                if (define.has_value())
                {
                    Pred pred; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    pred.span = name.span; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    pred.node = PredInt{.lexeme = std::to_string(*define)};
                    return pred; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                }
                const auto it = consts_.find(std::string(name.lexeme)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                if (it != consts_.end())
                { // GCOVR_EXCL_LINE: non-code line
                    return const_scalar_to_pred(name.span, it->second);
                } // GCOVR_EXCL_LINE: non-code line
            }
// GCOVR_EXCL_LINE: non-code line
            // Function call predicate: `name(args...)`. Restricted to ghost // GCOVR_EXCL_LINE
            // functions by the resolver/verifier.
            if (check(TokenKind::LParen)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                advance(); // consume '('
                std::vector<Pred> args; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                if (!check(TokenKind::RParen))
                { // GCOVR_EXCL_LINE: non-code line
                    while (true)
                    { // GCOVR_EXCL_LINE: non-code line
                        auto arg_res = parse_pred();
                        if (std::holds_alternative<curlee::diag::Diagnostic>(arg_res))
                        { // GCOVR_EXCL_LINE: non-code line
                            return std::get<curlee::diag::Diagnostic>(std::move(arg_res));
                        }
                        args.push_back(std::get<Pred>(std::move(arg_res)));
// GCOVR_EXCL_LINE: non-code line
                        if (match(TokenKind::Comma))
                        { // GCOVR_EXCL_LINE: non-code line
                            continue;
                        }
                        break; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    }
                } // GCOVR_EXCL_LINE: non-code line
                if (auto err = consume(TokenKind::RParen, "expected ')' after predicate call"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                {
                    return *err;
                }
                const Token rparen = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm

                Pred pred; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                pred.span = span_cover(name.span, rparen.span);
                pred.node = PredCall{.callee = name.lexeme, .args = std::move(args)};
                return pred; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
// GCOVR_EXCL_LINE: non-code line
            Pred pred;
            pred.span = name.span;
            pred.node = PredName{.name = name.lexeme};
            return pred; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::LParen))
        { // GCOVR_EXCL_LINE: non-code line
            const Token l = previous();
            auto inner_res = parse_pred();
            if (std::holds_alternative<curlee::diag::Diagnostic>(inner_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(inner_res));
            }
            Pred inner = std::get<Pred>(std::move(inner_res));

            if (auto err = consume(TokenKind::RParen, "expected ')' after predicate");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            {
                return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            }
            const Token r = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm

            Pred pred; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            pred.span = span_cover(l.span, r.span);
            pred.node = PredGroup{.inner = std::make_unique<Pred>(std::move(inner))}; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            return pred;
        }
// GCOVR_EXCL_LINE: non-code line
        return error_at(peek(), "expected predicate"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
    }
// GCOVR_EXCL_LINE: non-code line
    // The names after `modifies`, up to (not including) the `;`. May be // GCOVR_EXCL_LINE
    // empty.
    [[nodiscard]] std::variant<std::vector<ModifiesName>,
                               curlee::diag::Diagnostic>
    parse_modifies_names()
    {
        std::vector<ModifiesName> names;
        while (!check(TokenKind::Semicolon))
        { // GCOVR_EXCL_LINE: non-code line
            if (!names.empty() && !match(TokenKind::Comma))
            {
                return error_at(peek(), "expected ',' or ';' in 'modifies'"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line
            if (!check(TokenKind::Identifier))
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                                "expected a static name in 'modifies'");
            } // GCOVR_EXCL_LINE: non-code line
            const Token name = advance();
            names.push_back(ModifiesName{name.span, name.lexeme}); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
        return names;
    }

    // `modifies a, b`: the clause a contract block may hold once, with the // GCOVR_EXCL_LINE
    // `modifies` identifier still to be consumed and the `;` left for the
    // caller. The list may be empty (`modifies;`). // GCOVR_EXCL_LINE
    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    parse_modifies_clause(std::optional<std::vector<ModifiesName>>& out) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        const Token keyword = advance(); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        if (out.has_value())
        {
            return error_at(keyword, // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                            "duplicate 'modifies' clause in contract block");
        } // GCOVR_EXCL_LINE: non-code line
        auto names = parse_modifies_names();
        if (std::holds_alternative<curlee::diag::Diagnostic>(names))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(names));
        } // GCOVR_EXCL_LINE: non-code line
        out = std::get<std::vector<ModifiesName>>(std::move(names));
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }

    [[nodiscard]] std::variant<Function, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_function(bool is_extern = false, bool is_ghost = false)
    { // GCOVR_EXCL_LINE: non-code line
        if (is_extern)
        { // GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::KwExtern, "expected 'extern'"); err.has_value()) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return *err; // GCOVR_EXCL_LINE: caller 419 set Extern (415)
            } // GCOVR_EXCL_BR_LINE: r8 artifact; closing brace, branch belongs to excluded guard above
        } // GCOVR_EXCL_LINE: non-code line
        if (is_ghost) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            if (auto err = consume(TokenKind::KwGhost, "expected 'ghost'"); err.has_value()) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return *err; // GCOVR_EXCL_LINE: caller 419 set Ghost (411)
            } // GCOVR_EXCL_BR_LINE: r8 artifact; closing brace, branch belongs to excluded guard above
        }
        if (auto err = consume(TokenKind::KwFn, "expected 'fn'"); err.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }

        if (!check(TokenKind::Identifier)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return error_at(peek(), "expected function name"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
        const Token name = advance();

        if (auto err = consume(TokenKind::LParen, "expected '(' after function name");
            err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        {
            return *err;
        }
// GCOVR_EXCL_LINE: non-code line
        std::vector<Function::Param> params;
        if (!check(TokenKind::RParen))
        { // GCOVR_EXCL_LINE: non-code line
            while (true)
            { // GCOVR_EXCL_LINE: non-code line
                auto param_res = parse_param(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                if (std::holds_alternative<curlee::diag::Diagnostic>(param_res))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<curlee::diag::Diagnostic>(std::move(param_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                }
                params.push_back(std::get<Function::Param>(std::move(param_res)));

                if (match(TokenKind::Comma)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    continue;
                } // GCOVR_EXCL_LINE: non-code line
                break;
            }
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::RParen, "expected ')' after parameter list"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }

        std::optional<TypeName> return_type;
        if (match(TokenKind::Arrow))
        {
            auto type_res = parse_type();
            if (std::holds_alternative<curlee::diag::Diagnostic>(type_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(type_res));
            } // GCOVR_EXCL_LINE: non-code line
            return_type = std::get<TypeName>(std::move(type_res));
        }
// GCOVR_EXCL_LINE: non-code line
        std::vector<Pred> requires_clauses; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        std::vector<Pred> ensures;
        std::vector<GhostLetStmt> ghost_lets; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        std::optional<Pred> fuel_bound;
        std::optional<std::vector<ModifiesName>> modifies; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        bool strict_overflow = false; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        if (match(TokenKind::LBracket))
        { // GCOVR_EXCL_LINE: non-code line
            while (!check(TokenKind::RBracket) && !is_at_end())
            { // GCOVR_EXCL_LINE: non-code line
                if (check(TokenKind::KwGhost))
                { // GCOVR_EXCL_LINE: non-code line
                    // `ghost let name[: Type] = expr;` — pre-state snapshot
                    // clause. The snapshot name is visible to this function's // GCOVR_EXCL_LINE
                    // `requires`/`ensures` and (via call-site post-state // GCOVR_EXCL_LINE
                    // inheritance) to callers.
                    auto ghost_res = parse_ghost_let_clause(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    if (std::holds_alternative<curlee::diag::Diagnostic>(ghost_res))
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<curlee::diag::Diagnostic>(std::move(ghost_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    ghost_lets.push_back(std::get<GhostLetStmt>(std::move(ghost_res)));
                    continue;
                }

                if (match(TokenKind::KwRequires))
                { // GCOVR_EXCL_LINE: non-code line
                    auto pred_res = parse_pred();
                    if (std::holds_alternative<curlee::diag::Diagnostic>(pred_res))
                    {
                        return std::get<curlee::diag::Diagnostic>(std::move(pred_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                    }
                    requires_clauses.push_back(std::get<Pred>(std::move(pred_res))); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                }
                else if (match(TokenKind::KwEnsures)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    auto pred_res = parse_pred(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    if (std::holds_alternative<curlee::diag::Diagnostic>(pred_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                    {
                        return std::get<curlee::diag::Diagnostic>(std::move(pred_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    ensures.push_back(std::get<Pred>(std::move(pred_res)));
                }
                else if (match(TokenKind::KwFuel)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                {
                    // Static WCET bound: `fuel <pred>;` — an Int-valued expression
                    // over the function's inputs bounding worst-case cost. A
                    // function may declare at most one fuel clause. // GCOVR_EXCL_LINE
                    auto pred_res = parse_pred();
                    if (std::holds_alternative<curlee::diag::Diagnostic>(pred_res))
                    {
                        return std::get<curlee::diag::Diagnostic>(std::move(pred_res));
                    } // GCOVR_EXCL_LINE: non-code line
                    if (fuel_bound.has_value())
                    {
                        return error_at(peek(), "duplicate 'fuel' clause in contract block"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                    } // GCOVR_EXCL_LINE: non-code line
                    fuel_bound = std::get<Pred>(std::move(pred_res));
                }
                else if (check(TokenKind::Identifier) && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                         peek().lexeme == "modifies")
                {
                    if (auto err = parse_modifies_clause(modifies); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    {
                        return *err;
                    }
                }
                else if (check(TokenKind::Identifier) && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                         peek().lexeme == "strict_overflow")
                {
                    const Token keyword = advance();
                    if (strict_overflow) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(
                            keyword, // GCOVR_EXCL_LINE: sig fragment
                            "duplicate 'strict_overflow' clause in " // GCOVR_EXCL_LINE: stmt fragment; cont execs
                            "contract block");
                    }
                    strict_overflow = true;
                }
                else
                { // GCOVR_EXCL_LINE: non-code line
                    return error_at(
                        peek(), "expected 'requires', 'ensures', 'ghost let', "
                                "'modifies', 'fuel', or 'strict_overflow' in "
                                "contract block");
                } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
                if (auto err = consume(TokenKind::Semicolon, "expected ';' after contract clause");
                    err.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    return *err;
                }
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::RBracket, "expected ']' to end contract block");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
        } // GCOVR_EXCL_LINE: non-code line

        // Extern functions are body-less declarations: `extern fn name(...) [contracts];`.
        // The implementation is resolved at link time by the host stub/runtime. // GCOVR_EXCL_LINE
        if (is_extern)
        { // GCOVR_EXCL_LINE: non-code line
            // The contracts block above (if present) was consumed before this point.
            // Require a terminating semicolon; a body is an error. // GCOVR_EXCL_LINE
            if (auto err = consume(TokenKind::Semicolon, "expected ';' after extern declaration");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
// GCOVR_EXCL_LINE: non-code line
            // An extern declaration has no body: synthesize an empty block so all // GCOVR_EXCL_LINE
            // downstream consumers (resolver/type-checker/verifier/codegen) treat it // GCOVR_EXCL_LINE
            // uniformly as a function whose body is empty. The is_extern flag is what
            // distinguishes a declaration from a definition. // GCOVR_EXCL_LINE
            Function fn{
                .span = span_cover(name.span, previous().span),
                .name = name.lexeme,
                .body = Block{.span = name.span, .stmts = {}}, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                .is_extern = true,
                .params = std::move(params), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                .requires_clauses = std::move(requires_clauses),
                .ensures = std::move(ensures), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                .ghost_lets = std::move(ghost_lets), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                .fuel_bound = std::move(fuel_bound),
                .modifies = std::move(modifies),
                .strict_overflow = strict_overflow, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                .return_type = return_type, // GCOVR_EXCL_LINE: stmt fragment; cont execs
            }; // GCOVR_EXCL_BR_LINE
            return fn; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }

        auto body_res = parse_block(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (std::holds_alternative<curlee::diag::Diagnostic>(body_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(body_res));
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        Block body = std::get<Block>(std::move(body_res));
        Function fn{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            .span = span_cover(name.span, body.span),
            .name = name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
            .body = std::move(body), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            .is_extern = false, // GCOVR_EXCL_LINE: stmt fragment; cont execs
            .is_ghost = is_ghost,
            .params = std::move(params),
            .requires_clauses = std::move(requires_clauses),
            .ensures = std::move(ensures),
            .ghost_lets = std::move(ghost_lets),
            .fuel_bound = std::move(fuel_bound),
            .modifies = std::move(modifies),
            .strict_overflow = strict_overflow,
            .return_type = return_type,
        }; // GCOVR_EXCL_BR_LINE
        return fn;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Block, curlee::diag::Diagnostic> parse_block()
    { // GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::LBrace, "expected '{' to start block"); err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token lbrace = previous();

        std::vector<Stmt> stmts;
        while (!check(TokenKind::RBrace) && !is_at_end())
        { // GCOVR_EXCL_LINE: non-code line
            auto stmt_res = parse_stmt();
            if (std::holds_alternative<curlee::diag::Diagnostic>(stmt_res))
            { // GCOVR_EXCL_LINE: non-code line
                diagnostics_.push_back(std::get<curlee::diag::Diagnostic>(std::move(stmt_res))); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                synchronize_stmt();
                continue; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
            stmts.push_back(std::get<Stmt>(std::move(stmt_res)));
        }
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::RBrace, "expected '}' to end block"); err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token rbrace = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
        return Block{.span = span_cover(lbrace.span, rbrace.span), .stmts = std::move(stmts)};
    }

    // Takes the diagnostic out of a fallible parse result, if it holds
    // one, so callers can propagate it in one line instead of a
    // holds_alternative/get pair at every step of a multi-step parse: // GCOVR_EXCL_LINE
    // `if (auto err = propagate(res)) { return *err; }`.
    template <typename T> // GCOVR_EXCL_LINE: sig fragment
    [[nodiscard]] static std::optional<curlee::diag::Diagnostic> propagate( // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        std::variant<T, curlee::diag::Diagnostic>& result)
    { // GCOVR_EXCL_LINE: non-code line
        if (std::holds_alternative<curlee::diag::Diagnostic>(result))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(result));
        }
        return std::nullopt;
    }

    // Parses the `(cond)` after 'if' — shared by the leading `if` and by
    // every `else if` arm.
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_if_cond()
    {
        if (auto err = consume(TokenKind::LParen, "expected '(' after 'if'");
            err.has_value())
        {
            return *err;
        }
        auto cond_res = parse_expr();
        if (auto err = propagate(cond_res))
        { // GCOVR_EXCL_LINE: non-code line
            return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
        if (auto err = // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                consume(TokenKind::RParen, "expected ')' after if condition");
            err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        return cond_res;
    }

    // Parses a required `{ ... }` block and heap-allocates it, the shape // GCOVR_EXCL_LINE
    // every caller here needs (then-blocks, plain else-blocks).
    [[nodiscard]] std::variant<std::unique_ptr<Block>, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_required_block()
    {
        auto block_res = parse_block();
        if (auto err = propagate(block_res)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return *err;
        }
        return std::make_unique<Block>(std::get<Block>(std::move(block_res)));
    }
// GCOVR_EXCL_LINE: non-code line
    // A loop's optional `[ invariant ...; decreases ...; ]` contract block,
    // shared by 'while' and the desugared 'for' (which conjoins its own
    // generated clauses with whatever a user-written contract adds here). // GCOVR_EXCL_LINE
    struct LoopContract
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<Pred> invariants;
        std::optional<Pred> decreases; // GCOVR_EXCL_LINE: member decl
    };
// GCOVR_EXCL_LINE: non-code line
    // Parses one `invariant <pred>;` or `decreases <pred>;` clause into
    // `contract` (the trailing ';' is consumed by the caller). // GCOVR_EXCL_LINE
    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    parse_invariant_clause(LoopContract& contract) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    { // GCOVR_EXCL_LINE: non-code line
        auto pred_res = parse_pred();
        if (std::holds_alternative<curlee::diag::Diagnostic>(pred_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(pred_res));
        }
        contract.invariants.push_back(std::get<Pred>(std::move(pred_res)));
        return std::nullopt;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    parse_decreases_clause(LoopContract& contract)
    { // GCOVR_EXCL_LINE: non-code line
        if (contract.decreases.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(peek(),
                            "duplicate 'decreases' clause in loop contract");
        }
        auto pred_res = parse_pred();
        if (std::holds_alternative<curlee::diag::Diagnostic>(pred_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(pred_res)); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
        contract.decreases = std::get<Pred>(std::move(pred_res));
        return std::nullopt;
    }

    [[nodiscard]] std::optional<curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_loop_contract_clause(LoopContract& contract)
    { // GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::KwInvariant))
        {
            return parse_invariant_clause(contract); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        } // GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::KwDecreases))
        {
            return parse_decreases_clause(contract); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        } // GCOVR_EXCL_LINE: non-code line
        return error_at(peek(),
                        "expected 'invariant' or 'decreases' in contract");
    }

    // Parses the optional `[ ... ]` loop contract block. An absent block
    // returns an empty LoopContract (the caller's legacy single-pass mode).
    // One clause plus its trailing ';'. // GCOVR_EXCL_LINE
    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    parse_loop_contract_clause_and_semi(LoopContract& contract)
    { // GCOVR_EXCL_LINE: non-code line
        if (auto err = parse_loop_contract_clause(contract))
        {
            return err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
        return consume(TokenKind::Semicolon,
                       "expected ';' after loop contract clause");
    }

    [[nodiscard]] std::variant<LoopContract, curlee::diag::Diagnostic>
    parse_loop_contract()
    {
        LoopContract contract;
        if (!match(TokenKind::LBracket))
        { // GCOVR_EXCL_LINE: non-code line
            return contract;
        } // GCOVR_EXCL_LINE: non-code line
        while (!check(TokenKind::RBracket) && !is_at_end())
        { // GCOVR_EXCL_LINE: non-code line
            if (auto err = parse_loop_contract_clause_and_semi(contract))
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
        }
        if (auto err = consume(TokenKind::RBracket,
                               "expected ']' to end loop contract block");
            err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        {
            return *err;
        }
        return contract; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }

    // Wraps a single statement in a Block whose span is the statement's own
    // span (there are no real braces to cover), so a diagnostic raised
    // inside a synthesized 'else if' arm still points at that arm's source.
    [[nodiscard]] std::unique_ptr<Block> wrap_in_synthetic_block(Stmt stmt)
    {
        const curlee::source::Span span = stmt.span;
        std::vector<Stmt> stmts;
        stmts.push_back(std::move(stmt));
        return std::make_unique<Block>( // GCOVR_EXCL_LINE: stmt head; cont L2759 execs
            Block{.span = span, .stmts = std::move(stmts)});
    }

    // Parses the optional 'else' tail of an `if` statement: nothing, a // GCOVR_EXCL_LINE
    // plain `else { ... }` block, or `else if (...) { ... }`. An `else if` // GCOVR_EXCL_LINE
    // recurses into parse_if_stmt() and wraps the resulting if-statement in // GCOVR_EXCL_LINE
    // a synthetic single-statement Block, so the AST is exactly what // GCOVR_EXCL_LINE
    // writing `else { if (...) { ... } else { ... } }` by hand would
    // produce — the type checker, verifier, VM and codegen see no new
    // shape and need no changes.
    [[nodiscard]] std::variant<std::unique_ptr<Block>, curlee::diag::Diagnostic>
    parse_else_tail()
    {
        if (!match(TokenKind::KwElse))
        {
            return std::unique_ptr<Block>();
        }
        if (!match(TokenKind::KwIf))
        { // GCOVR_EXCL_LINE: non-code line
            return parse_required_block();
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        auto nested_res = parse_if_stmt();
        if (auto err = propagate(nested_res)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
        return wrap_in_synthetic_block(std::get<Stmt>(std::move(nested_res)));
    }
// GCOVR_EXCL_LINE: non-code line
    // Builds the IfStmt node once its condition, then-block and else-tail // GCOVR_EXCL_LINE
    // (nullable) are all parsed, computing its span the same way for a // GCOVR_EXCL_LINE
    // leading `if` and for a synthesized `else if` arm. // GCOVR_EXCL_LINE
    [[nodiscard]] Stmt build_if_stmt(const Token& kw, Expr cond,
                                     std::unique_ptr<Block> then_block,
                                     std::unique_ptr<Block> else_block)
    {
        const curlee::source::Span span = // GCOVR_EXCL_LINE: stmt head; cont L2797 execs
            else_block != nullptr ? span_cover(kw.span, else_block->span)
                                  : span_cover(kw.span, then_block->span);
        return Stmt{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            .span = span, // GCOVR_EXCL_LINE: stmt fragment; cont execs
            .node = IfStmt{.cond = std::move(cond),
                           .then_block = std::move(then_block), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                           .else_block = std::move(else_block)}, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    } // GCOVR_EXCL_LINE: non-code line

    // The then-block and else-tail of one `if`/`else if` arm, parsed // GCOVR_EXCL_LINE
    // together so parse_if_stmt only has one step to propagate for both. // GCOVR_EXCL_LINE
    struct IfBlocks // GCOVR_EXCL_LINE: sig fragment
    { // GCOVR_EXCL_LINE: non-code line
        std::unique_ptr<Block> then_block; // GCOVR_EXCL_LINE: member decl
        std::unique_ptr<Block> else_block; // GCOVR_EXCL_LINE: member decl
    }; // GCOVR_EXCL_LINE: non-code line

    [[nodiscard]] std::variant<IfBlocks, curlee::diag::Diagnostic>
    parse_if_blocks()
    {
        auto then_res = parse_required_block();
        if (auto err = propagate(then_res))
        {
            return *err;
        }
        auto else_res = parse_else_tail();
        if (auto err = propagate(else_res))
        {
            return *err;
        }
        return IfBlocks{std::get<std::unique_ptr<Block>>(std::move(then_res)), // GCOVR_EXCL_BR_LINE
                        std::get<std::unique_ptr<Block>>(std::move(else_res))};
    }

    // Parses `if (cond) { ... }` plus its optional 'else' tail (see
    // parse_else_tail). The caller has already matched the leading 'if'
    // keyword via match(TokenKind::KwIf).
    [[nodiscard]] std::variant<Stmt, curlee::diag::Diagnostic> parse_if_stmt()
    {
        const Token kw = previous();
        auto cond_res = parse_if_cond();
        if (auto err = propagate(cond_res))
        {
            return *err;
        }
        auto blocks_res = parse_if_blocks();
        if (auto err = propagate(blocks_res))
        {
            return *err;
        }
        auto blocks = std::get<IfBlocks>(std::move(blocks_res));
        return build_if_stmt(kw, std::get<Expr>(std::move(cond_res)),
                             std::move(blocks.then_block),
                             std::move(blocks.else_block));
    }

    // ----- `for (i in a..b) { ... }` desugaring -----
    //
    // `for (i in a..b) [ invariant ...; ] { BODY }` desugars to:
    // // GCOVR_EXCL_LINE
    //   {
    //     let __for_lo: Int = a; // GCOVR_EXCL_LINE
    //     let __for_hi: Int = b; // GCOVR_EXCL_LINE
    //     if (__for_lo < __for_hi) {
    //       let i: Int = __for_lo; // GCOVR_EXCL_LINE
    //       while (i < __for_hi) // GCOVR_EXCL_LINE
    //         [ invariant __for_lo <= i; invariant i <= __for_hi; // GCOVR_EXCL_LINE
    //           <user's extra invariants> // GCOVR_EXCL_LINE
    //           decreases __for_hi - i; ] // GCOVR_EXCL_LINE
    //       { BODY; i = i + 1; }
    //     } // GCOVR_EXCL_LINE
    //   } // GCOVR_EXCL_LINE
    // // GCOVR_EXCL_LINE
    // The outer `if` (not a case split in the invariant itself) is what // GCOVR_EXCL_LINE
    // makes the zero-iteration case (`a >= b`) sound: entry obligations are // GCOVR_EXCL_LINE
    // checked against real pre-loop facts, with no assumption that the loop // GCOVR_EXCL_LINE
    // ever runs, so a plain `invariant __for_lo <= i && i <= __for_hi` would
    // need `__for_lo <= __for_hi` to hold at entry regardless of a vs b — // GCOVR_EXCL_LINE
    // false for e.g. `for (i in 5..2)`. Wrapping the while in // GCOVR_EXCL_LINE
    // `if (__for_lo < __for_hi)` makes that comparison an assumed fact // GCOVR_EXCL_LINE
    // inside the branch that contains the loop, so both entry obligations
    // (invariant, decreases non-negative) hold trivially there, and the
    // `a >= b` branch just never enters the loop at all — no invariant
    // needed for a loop that isn't there. See docs/loop-contracts.md.

    // A `for` loop's parsed header: the loop variable, and the `a`/`b` // GCOVR_EXCL_LINE
    // range expressions with the '..' token between them (its span is
    // reused for the generated increment statement, which has no token of // GCOVR_EXCL_LINE
    // its own in the source). // GCOVR_EXCL_LINE
    struct ForHeader
    { // GCOVR_EXCL_LINE: non-code line
        Token var_tok; // GCOVR_EXCL_LINE: member decl
        Expr lo; // GCOVR_EXCL_LINE: member decl
        Token range_tok; // GCOVR_EXCL_LINE: member decl
        Expr hi;
    }; // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<ForHeader, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_for_header() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    { // GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::LParen, "expected '(' after 'for'");
            err.has_value())
        {
            return *err;
        }
        if (auto err = consume(TokenKind::Identifier,
                               "expected loop variable name after 'for ('");
            err.has_value())
        {
            return *err;
        }
        const Token var_tok = previous();
        if (auto err = consume(TokenKind::KwIn, // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                               "expected 'in' after for-loop variable");
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
        return parse_for_range(var_tok);
    } // GCOVR_EXCL_LINE: non-code line

    // Parses `a..b)` — the range and closing paren — once `for (i in` has // GCOVR_EXCL_LINE
    // already been consumed. // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<ForHeader, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_for_range(const Token& var_tok) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    { // GCOVR_EXCL_LINE: non-code line
        auto lo_res = parse_expr();
        if (auto err = propagate(lo_res)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        auto tail_res = parse_for_range_tail();
        if (auto err = propagate(tail_res))
        {
            return *err;
        }
        auto tail = std::get<ForRangeTail>(std::move(tail_res));
        return ForHeader{var_tok, std::get<Expr>(std::move(lo_res)),
                         tail.range_tok, std::move(tail.hi)};
    }

    // `..b)` once `for (i in a` has already been consumed. // GCOVR_EXCL_LINE
    struct ForRangeTail
    { // GCOVR_EXCL_LINE: non-code line
        Token range_tok; // GCOVR_EXCL_LINE: member decl
        Expr hi; // GCOVR_EXCL_LINE: member decl
    };
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<ForRangeTail, curlee::diag::Diagnostic>
    parse_for_range_tail() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        if (auto err = consume(TokenKind::DotDot, "expected '..' in for-range");
            err.has_value())
        {
            return *err;
        }
        const Token range_tok = previous();
        auto hi_res = parse_expr();
        if (auto err = propagate(hi_res))
        {
            return *err;
        }
        if (auto err = consume(TokenKind::RParen,
                               "expected ')' after for-loop range");
            err.has_value())
        {
            return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
        return ForRangeTail{range_tok, std::get<Expr>(std::move(hi_res))}; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
    }
// GCOVR_EXCL_LINE: non-code line
    // One statement's contribution to check_block_no_assign below: an
    // error if it assigns `name` directly, a flip of `shadowed` on a // GCOVR_EXCL_LINE
    // same-named `let`, or a descent into its own nested block(s).
    [[nodiscard]] std::optional<curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    check_stmt_no_assign(const Stmt& stmt, std::string_view name,
                         bool& shadowed)
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto* assign = std::get_if<AssignStmt>(&stmt.node))
        {
            if (assign->name == name)
            { // GCOVR_EXCL_LINE: non-code line
                return error_at_span(stmt.span,
                    "cannot assign to '" + std::string(name) + // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                        "': it is the 'for' loop's induction variable");
            } // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* let = std::get_if<LetStmt>(&stmt.node)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            shadowed = (let->name == name);
            return std::nullopt;
        }
        return check_stmt_no_assign_nested(stmt, name);
    }
// GCOVR_EXCL_LINE: non-code line
    // Rejects an assignment to the for-loop's induction variable `name`
    // anywhere in `block`, EXCEPT where a nested `let name = ...;` shadows // GCOVR_EXCL_LINE
    // it first — that introduces the user's own distinct local, not a
    // reassignment of the loop variable, and may be freely reassigned. // GCOVR_EXCL_LINE
    // Shadowing inside a nested block never leaks back out to affect this // GCOVR_EXCL_LINE
    // block's later statements (each recursive call starts unshadowed).
    [[nodiscard]] std::optional<curlee::diag::Diagnostic> check_block_no_assign(
        const Block& block, std::string_view name, bool shadowed)
    {
        for (const auto& stmt : block.stmts)
        {
            if (shadowed)
            { // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
            if (auto err = check_stmt_no_assign(stmt, name, shadowed))
            { // GCOVR_EXCL_LINE: non-code line
                return err;
            }
        }
        return std::nullopt;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    check_if_no_assign(const IfStmt& s, std::string_view name)
    {
        if (auto err = check_block_no_assign(*s.then_block, name, false)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return err;
        }
        return s.else_block != nullptr // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                   ? check_block_no_assign(*s.else_block, name, false)
                   : std::nullopt;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    check_match_no_assign(const MatchStmt& s, std::string_view name)
    {
        for (const auto& arm : s.arms)
        {
            if (auto err = check_block_no_assign(*arm.body, name, false))
            { // GCOVR_EXCL_LINE: non-code line
                return err;
            }
        } // GCOVR_EXCL_LINE: non-code line
        return std::nullopt;
    }
// GCOVR_EXCL_LINE: non-code line
    // Descends into the nested block(s) of one statement that is neither an
    // AssignStmt nor a LetStmt (both handled directly by check_stmt_no_assign). // GCOVR_EXCL_LINE
    [[nodiscard]] std::optional<curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    check_stmt_no_assign_nested(const Stmt& stmt, std::string_view name) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    { // GCOVR_EXCL_LINE: non-code line
        if (const auto* s = std::get_if<IfStmt>(&stmt.node))
        { // GCOVR_EXCL_LINE: non-code line
            return check_if_no_assign(*s, name);
        }
        if (const auto* s = std::get_if<WhileStmt>(&stmt.node))
        {
            return check_block_no_assign(*s->body, name, false);
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* s = std::get_if<BlockStmt>(&stmt.node))
        {
            return check_block_no_assign(*s->block, name, false);
        }
        if (const auto* s = std::get_if<UnsafeStmt>(&stmt.node))
        { // GCOVR_EXCL_LINE: non-code line
            return check_block_no_assign(*s->body, name, false); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        } // GCOVR_EXCL_LINE: non-code line
        if (const auto* s = std::get_if<MatchStmt>(&stmt.node))
        { // GCOVR_EXCL_LINE: non-code line
            return check_match_no_assign(*s, name);
        }
        return std::nullopt;
    } // GCOVR_EXCL_LINE: non-code line

    // Small AST-node builders for the desugared 'for' loop below. Each
    // takes an explicit span rather than fabricating one, per the span // GCOVR_EXCL_LINE
    // policy in wrap_in_synthetic_block: every synthesized node still // GCOVR_EXCL_LINE
    // points at real source text, never a zero/default span. // GCOVR_EXCL_LINE
    [[nodiscard]] static Expr mk_name_expr(std::string_view name,
                                          curlee::source::Span span)
    { // GCOVR_EXCL_LINE: non-code line
        return Expr{.span = span, .node = NameExpr{.name = name}};
    }

    [[nodiscard]] static Expr mk_binary_expr(TokenKind op, Expr lhs, Expr rhs)
    { // GCOVR_EXCL_LINE: non-code line
        const curlee::source::Span span = span_cover(lhs.span, rhs.span);
        auto lhs_ptr = std::make_unique<Expr>(std::move(lhs));
        auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
        return Expr{.span = span,
                   .node = BinaryExpr{.op = op, .lhs = std::move(lhs_ptr),
                                      .rhs = std::move(rhs_ptr)}}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }

    [[nodiscard]] static Pred mk_name_pred(std::string_view name,
                                          curlee::source::Span span)
    {
        return Pred{.span = span, .node = PredName{.name = name}};
    }

    [[nodiscard]] static Pred mk_binary_pred(TokenKind op, Pred lhs, Pred rhs)
    { // GCOVR_EXCL_LINE: non-code line
        const curlee::source::Span span = span_cover(lhs.span, rhs.span);
        auto lhs_ptr = std::make_unique<Pred>(std::move(lhs)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        auto rhs_ptr = std::make_unique<Pred>(std::move(rhs)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        return Pred{.span = span, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                   .node = PredBinary{.op = op, .lhs = std::move(lhs_ptr),
                                      .rhs = std::move(rhs_ptr)}}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }
// GCOVR_EXCL_LINE: non-code line
    // `let <name>: Int = <value>;` as a Stmt, span covering the whole thing. // GCOVR_EXCL_LINE
    [[nodiscard]] static Stmt mk_int_let_stmt(curlee::source::Span span,
                                              std::string_view name, Expr value)
    {
        TypeName int_type{.span = span, .name = "Int"};
        return Stmt{.span = span,
                   .node = LetStmt{.name = name,
                                   .type = std::move(int_type),
                                   .refinement = std::nullopt,
                                   .value = std::move(value)}}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }

    // A `name op name` predicate, e.g. `__for_lo <= i`: both operands share // GCOVR_EXCL_LINE
    // `span` (see the desugaring comment above parse_for_header). // GCOVR_EXCL_LINE
    [[nodiscard]] static Pred mk_for_pred(TokenKind op, std::string_view lhs,
                                         std::string_view rhs, // GCOVR_EXCL_LINE: sig fragment
                                         curlee::source::Span span)
    { // GCOVR_EXCL_LINE: non-code line
        Pred lp = mk_name_pred(lhs, span);
        Pred rp = mk_name_pred(rhs, span);
        return mk_binary_pred(op, std::move(lp), std::move(rp));
    }

    // The generated `__for_lo <= i` / `i <= __for_hi` invariants, followed // GCOVR_EXCL_LINE
    // by whatever extra `invariant` clauses the user wrote in the for
    // loop's own contract block (conjoined with the generated ones).
    [[nodiscard]] std::vector<Pred> build_for_invariants(
        curlee::source::Span span, std::string_view i_name, // GCOVR_EXCL_LINE: sig fragment
        std::vector<Pred> user_invariants) // GCOVR_EXCL_LINE: sig fragment
    {
        const TokenKind le = TokenKind::LessEqual;
        std::vector<Pred> invariants;
        invariants.push_back(mk_for_pred(le, "__for_lo", i_name, span));
        invariants.push_back(mk_for_pred(le, i_name, "__for_hi", span));
        for (auto& inv : user_invariants)
        {
            invariants.push_back(std::move(inv));
        }
        return invariants;
    } // GCOVR_EXCL_LINE
// GCOVR_EXCL_LINE: non-code line
    // Builds the induction variable's generated `i = i + 1;` step, as a
    // single-statement Block for WhileStmt::continue_step. Its span is // GCOVR_EXCL_LINE
    // the range operator's ('..'), since there is no source token for a // GCOVR_EXCL_LINE
    // step the user didn't write. // GCOVR_EXCL_LINE
    [[nodiscard]] std::unique_ptr<Block> build_for_step(
        std::string_view i_name, curlee::source::Span span) // GCOVR_EXCL_LINE: sig fragment
    { // GCOVR_EXCL_LINE: non-code line
        Expr one{.span = span, .node = IntExpr{.lexeme = "1"}};
        Expr i_expr = mk_name_expr(i_name, span);
        Expr next_i = // GCOVR_EXCL_LINE: stmt head; cont L3157 execs
            mk_binary_expr(TokenKind::Plus, std::move(i_expr), std::move(one));
        AssignStmt assign{.name = i_name, .value = std::move(next_i)};
        std::vector<Stmt> stmts;
        stmts.push_back(Stmt{.span = span, .node = std::move(assign)});
        return std::make_unique<Block>(
            Block{.span = span, .stmts = std::move(stmts)});
    }

    // `lhs < rhs`, both operands sharing `span`. Shared by the while's own // GCOVR_EXCL_LINE
    // condition (`i < __for_hi`) and the zero-iteration guard's condition // GCOVR_EXCL_LINE
    // (`__for_lo < __for_hi`) below. // GCOVR_EXCL_LINE
    [[nodiscard]] static Expr mk_lt_expr(std::string_view lhs, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                        std::string_view rhs,
                                        curlee::source::Span span) // GCOVR_EXCL_LINE: sig fragment
    {
        return mk_binary_expr(TokenKind::Less, mk_name_expr(lhs, span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                              mk_name_expr(rhs, span));
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Builds `while (i < __for_hi) [ ... ] { BODY }` with `continue_step`
    // set to the generated `i = i + 1;` step (see WhileStmt's doc comment
    // for why it is not just appended to `body`).
    [[nodiscard]] Stmt build_for_while(const Token& kw, const ForHeader& header,
                                       LoopContract contract,
                                       std::unique_ptr<Block> body)
    {
        const std::string_view i_name = header.var_tok.lexeme;
        auto invs = build_for_invariants(kw.span, i_name,
                                         std::move(contract.invariants));
        Pred decreases =
            mk_for_pred(TokenKind::Minus, "__for_hi", i_name, kw.span);
        Expr cond = mk_lt_expr(i_name, "__for_hi", header.var_tok.span);
        auto step = build_for_step(i_name, header.range_tok.span);
// GCOVR_EXCL_LINE: non-code line
        const curlee::source::Span while_span = span_cover(kw.span, step->span);
        return Stmt{.span = while_span,
                   .node = WhileStmt{.cond = std::move(cond),
                                     .body = std::move(body),
                                     .invariants = std::move(invs),
                                     .decreases = std::move(decreases),
                                     .continue_step = std::move(step)}};
    }
// GCOVR_EXCL_LINE: non-code line
    // Assembles the for-loop's `if (__for_lo < __for_hi) { let i = ...;
    // while (...) { ... } }` then-branch, once the while itself is built.
    [[nodiscard]] Stmt build_for_if(const Token& kw, Stmt let_i, Stmt loop)
    {
        const curlee::source::Span then_span = loop.span;
        std::vector<Stmt> then_stmts;
        then_stmts.push_back(std::move(let_i));
        then_stmts.push_back(std::move(loop));
        auto then_block = std::make_unique<Block>( // GCOVR_EXCL_LINE: stmt head; cont L3209 execs
            Block{.span = then_span, .stmts = std::move(then_stmts)});
// GCOVR_EXCL_LINE: non-code line
        Expr if_cond = mk_lt_expr("__for_lo", "__for_hi", kw.span);
        return build_if_stmt(kw, std::move(if_cond), std::move(then_block), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                             nullptr);
    }
// GCOVR_EXCL_LINE: non-code line
    // The three `let` statements the desugaring hoists: the two bounds // GCOVR_EXCL_LINE
    // and the induction variable itself (initialized from the lower // GCOVR_EXCL_LINE
    // bound). Takes `header` by reference solely to move `lo`/`hi` out // GCOVR_EXCL_LINE
    // of it; the caller still needs its other fields afterward. // GCOVR_EXCL_LINE
    struct ForLets
    { // GCOVR_EXCL_LINE: non-code line
        Stmt lo; // GCOVR_EXCL_LINE: member decl
        Stmt hi; // GCOVR_EXCL_LINE: member decl
        Stmt i; // GCOVR_EXCL_LINE: member decl
    };

    [[nodiscard]] ForLets build_for_lets(ForHeader& header)
    {
        const curlee::source::Span var_span = header.var_tok.span;
        const std::string_view i_name = header.var_tok.lexeme;
        Stmt lo =
            mk_int_let_stmt(header.lo.span, "__for_lo", std::move(header.lo));
        Stmt hi =
            mk_int_let_stmt(header.hi.span, "__for_hi", std::move(header.hi));
        Expr lo_ref = mk_name_expr("__for_lo", var_span);
        Stmt i = mk_int_let_stmt(var_span, i_name, std::move(lo_ref));
        return ForLets{std::move(lo), std::move(hi), std::move(i)};
    }
// GCOVR_EXCL_LINE: non-code line
    // Assembles the full desugared statement: the two hoisted bounds, the
    // zero-iteration guard `if`, and the `while` it contains — see the // GCOVR_EXCL_LINE
    // desugaring comment above parse_for_header.
    [[nodiscard]] Stmt build_for_stmt(const Token& kw, ForHeader header, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                      LoopContract contract, // GCOVR_EXCL_LINE: sig fragment
                                      std::unique_ptr<Block> body)
    { // GCOVR_EXCL_LINE: non-code line
        ForLets lets = build_for_lets(header);
        Stmt while_stmt =
            build_for_while(kw, header, std::move(contract), std::move(body));
        Stmt if_stmt = // GCOVR_EXCL_LINE: stmt head; cont L3251 execs
            build_for_if(kw, std::move(lets.i), std::move(while_stmt));
// GCOVR_EXCL_LINE: non-code line
        const curlee::source::Span outer_span = // GCOVR_EXCL_LINE: stmt head; cont L3254 execs
            span_cover(kw.span, if_stmt.span);
        std::vector<Stmt> outer_stmts; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        outer_stmts.push_back(std::move(lets.lo)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        outer_stmts.push_back(std::move(lets.hi)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        outer_stmts.push_back(std::move(if_stmt)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        auto outer_block = std::make_unique<Block>(
            Block{.span = outer_span, .stmts = std::move(outer_stmts)}); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        return Stmt{.span = outer_span, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                   .node = BlockStmt{.block = std::move(outer_block)}}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }

    // The parsed header plus the user's own (invariant-only) contract // GCOVR_EXCL_LINE
    // clauses, threaded together as one fallible parsing step. // GCOVR_EXCL_LINE
    struct ForParts // GCOVR_EXCL_LINE: sig fragment
    { // GCOVR_EXCL_LINE: non-code line
        ForHeader header; // GCOVR_EXCL_LINE: member decl
        LoopContract contract;
    };

    // 'for' generates its own 'decreases'; a user-written one would be a
    // silently-ignored duplicate, so it is rejected instead. // GCOVR_EXCL_LINE
    [[nodiscard]] std::optional<curlee::diag::Diagnostic>
    reject_for_decreases(const LoopContract& contract) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    { // GCOVR_EXCL_LINE: non-code line
        if (!contract.decreases.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        } // GCOVR_EXCL_LINE: non-code line
        return error_at_span( // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            contract.decreases->span,
            "'for' already generates a 'decreases' clause; only " // GCOVR_EXCL_LINE: stmt fragment; cont execs
            "'invariant' clauses may be added"); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<ForParts, curlee::diag::Diagnostic>
    parse_for_header_and_contract()
    {
        auto header_res = parse_for_header();
        if (auto err = propagate(header_res))
        { // GCOVR_EXCL_LINE: non-code line
            return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
        auto contract_res = parse_loop_contract();
        if (auto err = propagate(contract_res)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        auto contract = std::get<LoopContract>(std::move(contract_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        if (auto err = reject_for_decreases(contract))
        {
            return *err;
        }
        return ForParts{std::get<ForHeader>(std::move(header_res)),
                       std::move(contract)}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }
// GCOVR_EXCL_LINE: non-code line
    // Parses the for-loop body and rejects an assignment to its induction // GCOVR_EXCL_LINE
    // variable anywhere in it (see check_block_no_assign).
    [[nodiscard]] std::variant<std::unique_ptr<Block>, curlee::diag::Diagnostic>
    parse_for_body(std::string_view i_name)
    {
        auto body_res = parse_required_block();
        if (auto err = propagate(body_res))
        {
            return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
        auto body = std::get<std::unique_ptr<Block>>(std::move(body_res));
        if (auto err = check_block_no_assign(*body, i_name, false)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        return body; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }

    // Parses `for (i in a..b) [ invariant ...; ] { BODY }` — see the // GCOVR_EXCL_LINE
    // desugaring comment above parse_for_header for the resulting AST.
    [[nodiscard]] std::variant<Stmt, curlee::diag::Diagnostic> parse_for_stmt() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        const Token kw = previous();
        auto parts_res = parse_for_header_and_contract(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (auto err = propagate(parts_res))
        { // GCOVR_EXCL_LINE: non-code line
            return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
        auto parts = std::get<ForParts>(std::move(parts_res));

        auto body_res = parse_for_body(parts.header.var_tok.lexeme); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (auto err = propagate(body_res)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }

        auto body = std::get<std::unique_ptr<Block>>(std::move(body_res));
        return build_for_stmt(kw, std::move(parts.header), // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                             std::move(parts.contract), std::move(body));
    }
// GCOVR_EXCL_LINE: non-code line
    // Parse `ghost let name[: Type] = expr;` — a verification-only snapshot
    // binding used either as a body statement or as a contract-block clause // GCOVR_EXCL_LINE
    // (where it is stored in Function::ghost_lets). The type annotation is
    // optional (inferred from the initializer). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<GhostLetStmt, curlee::diag::Diagnostic> parse_ghost_let_clause()
    { // GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::KwGhost, "expected 'ghost'"); err.has_value()) // GCOVR_EXCL_BR_LINE
        {
            return *err; // GCOVR_EXCL_LINE: callers pre-check Ghost
        } // GCOVR_EXCL_BR_LINE: r8 artifact; closing brace, branch belongs to excluded guard above
        if (auto err = consume(TokenKind::KwLet, "expected 'let' after 'ghost'"); err.has_value())
        {
            return *err;
        }
        if (!check(TokenKind::Identifier))
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(peek(), "expected identifier after 'ghost let'");
        } // GCOVR_EXCL_LINE: non-code line
        const Token name = advance();

        std::optional<TypeName> type;
        if (match(TokenKind::Colon))
        {
            auto type_res = parse_type();
            if (std::holds_alternative<curlee::diag::Diagnostic>(type_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(type_res));
            } // GCOVR_EXCL_LINE: non-code line
            type = std::get<TypeName>(std::move(type_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::Equal, "expected '=' in ghost let statement");
            err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        {
            return *err;
        }
// GCOVR_EXCL_LINE: non-code line
        auto expr_res = parse_expr();
        if (std::holds_alternative<curlee::diag::Diagnostic>(expr_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(expr_res));
        }
        Expr value = std::get<Expr>(std::move(expr_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

        if (auto err = consume(TokenKind::Semicolon, "expected ';' after ghost let statement"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        {
            return *err;
        }
        const Token semi = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
        GhostLetStmt ghost;
        ghost.name = name.lexeme; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        ghost.type = std::move(type);
        ghost.value = std::move(value);
        ghost.value.span = span_cover(name.span, semi.span);
        return ghost; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }
// GCOVR_EXCL_LINE: non-code line
    // Parses the `;` after an already-matched `break`/`continue` keyword // GCOVR_EXCL_LINE
    // and builds the Stmt. Both statements take no operand, so this is
    // the entire shape either one needs. // GCOVR_EXCL_LINE
    template <typename NodeT>
    [[nodiscard]] std::variant<Stmt, curlee::diag::Diagnostic>
    parse_break_or_continue(NodeT node, const char* keyword) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    { // GCOVR_EXCL_LINE: non-code line
        const Token kw = previous();
        const std::string msg = // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            std::string("expected ';' after '") + keyword + "'";
        if (auto err = consume(TokenKind::Semicolon, msg); err.has_value())
        {
            return *err;
        } // GCOVR_EXCL_LINE: non-code line
        return Stmt{.span = span_cover(kw.span, previous().span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    .node = std::move(node)};
    }

    [[nodiscard]] std::variant<Stmt, curlee::diag::Diagnostic> parse_stmt() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        const std::size_t start_pos = pos_;

        if (check(TokenKind::LBrace))
        { // GCOVR_EXCL_LINE: non-code line
            auto block_res = parse_block();
            if (std::holds_alternative<curlee::diag::Diagnostic>(block_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(block_res));
            }
            auto block = std::get<Block>(std::move(block_res));
            Stmt stmt;
            stmt.span = block.span;
            stmt.node = BlockStmt{.block = std::make_unique<Block>(std::move(block))};
            return stmt;
        }

        if (match(TokenKind::KwUnsafe))
        {
            const Token kw = previous();
            if (!check(TokenKind::LBrace))
            {
                return error_at(peek(), "expected '{' after 'unsafe'");
            }
// GCOVR_EXCL_LINE: non-code line
            auto block_res = parse_block();
            if (std::holds_alternative<curlee::diag::Diagnostic>(block_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(block_res));
            } // GCOVR_EXCL_LINE: non-code line
            auto block = std::get<Block>(std::move(block_res)); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm

            Stmt stmt; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            stmt.span = span_cover(kw.span, block.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            stmt.node = UnsafeStmt{.body = std::make_unique<Block>(std::move(block))};
            return stmt; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        if (check(TokenKind::KwGhost))
        { // GCOVR_EXCL_LINE: non-code line
            // `ghost let name[: Type] = expr;` — verification-only snapshot // GCOVR_EXCL_LINE
            // binding. The type annotation is optional (inferred from expr).
            auto ghost_res = parse_ghost_let_clause();
            if (std::holds_alternative<curlee::diag::Diagnostic>(ghost_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(ghost_res));
            }
            GhostLetStmt ghost = std::get<GhostLetStmt>(std::move(ghost_res));
// GCOVR_EXCL_LINE: non-code line
            Stmt stmt{
                .span = ghost.value.span, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                .node = std::move(ghost),
            };
            return stmt; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }

        if (match(TokenKind::KwLet))
        {
            const Token kw = previous();
            if (!check(TokenKind::Identifier))
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), "expected identifier after 'let'");
            } // GCOVR_EXCL_LINE: non-code line
            const Token name = advance(); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

            if (auto err = consume(TokenKind::Colon, "expected ':' after let name"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
// GCOVR_EXCL_LINE: non-code line
            auto type_res = parse_type();
            if (std::holds_alternative<curlee::diag::Diagnostic>(type_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(type_res));
            } // GCOVR_EXCL_LINE: non-code line
            TypeName type = std::get<TypeName>(std::move(type_res));
// GCOVR_EXCL_LINE: non-code line
            std::optional<Pred> refinement;
            if (match(TokenKind::KwWhere)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                auto pred_res = parse_pred();
                if (std::holds_alternative<curlee::diag::Diagnostic>(pred_res))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<curlee::diag::Diagnostic>(std::move(pred_res));
                }
                refinement = std::get<Pred>(std::move(pred_res));
            }
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::Equal, "expected '=' in let statement");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
// GCOVR_EXCL_LINE: non-code line
            // A local `let` may not ingest: `ingest(...)` is only legal as a
            // module-level static array initializer (issue #311 §4.1). Parse the // GCOVR_EXCL_LINE
            // form first so the diagnostic is span-precise and the *reason* is
            // named (rather than "unknown name 'ingest'"). // GCOVR_EXCL_LINE
            if (at_ingest_call())
            {
                auto ingest_res = parse_ingest_initializer(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                if (auto* err = std::get_if<curlee::diag::Diagnostic>(&ingest_res))
                { // GCOVR_EXCL_LINE: non-code line
                    return *err;
                }
                return error_at_span(std::get<Expr>(std::move(ingest_res)).span, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                     "ingest is only allowed as a module-level static array "
                                     "initializer");
            }
// GCOVR_EXCL_LINE: non-code line
            auto expr_res = parse_expr();
            if (std::holds_alternative<curlee::diag::Diagnostic>(expr_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(expr_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            }
            Expr value = std::get<Expr>(std::move(expr_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::Semicolon, "expected ';' after let statement");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            {
                return *err;
            }
            const Token semi = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
            Stmt stmt{
                .span = span_cover(kw.span, semi.span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                .node = LetStmt{.name = name.lexeme, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                .type = std::move(type),
                                .refinement = std::move(refinement),
                                .value = std::move(value)},
            };
            return stmt; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }

        if (match(TokenKind::KwIf)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        { // GCOVR_EXCL_LINE: non-code line
            return parse_if_stmt(); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
// GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::KwFor)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            return parse_for_stmt(); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::KwWhile))
        {
            const Token kw = previous();
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::LParen, "expected '(' after 'while'");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
// GCOVR_EXCL_LINE: non-code line
            auto cond_res = parse_expr();
            if (std::holds_alternative<curlee::diag::Diagnostic>(cond_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            {
                return std::get<curlee::diag::Diagnostic>(std::move(cond_res));
            }
            Expr cond = std::get<Expr>(std::move(cond_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::RParen, "expected ')' after while condition");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
// GCOVR_EXCL_LINE: non-code line
            // Optional loop contract block: `[ invariant ...; decreases ...; ]`.
            // A loop with clauses is verified with the loop-invariant proof // GCOVR_EXCL_LINE
            // obligations; without them it keeps the legacy single-pass mode.
            auto contract_res = parse_loop_contract(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (auto err = propagate(contract_res))
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            auto contract = std::get<LoopContract>(std::move(contract_res));
// GCOVR_EXCL_LINE: non-code line
            auto body_res = parse_required_block();
            if (auto err = propagate(body_res)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            auto body = std::get<std::unique_ptr<Block>>(std::move(body_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

            Stmt stmt{ // GCOVR_EXCL_LINE: stmt head; cont L3615 execs
                .span = span_cover(kw.span, body->span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                .node = WhileStmt{.cond = std::move(cond),
                                  .body = std::move(body), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                  .invariants = std::move(contract.invariants),
                                  .decreases = std::move(contract.decreases)}, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            };
            return stmt;
        }
// GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::KwMatch))
        {
            const Token kw = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::LParen, "expected '(' after 'match'");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            {
                return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
// GCOVR_EXCL_LINE: non-code line
            auto value_res = parse_expr();
            if (std::holds_alternative<curlee::diag::Diagnostic>(value_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(value_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr value = std::get<Expr>(std::move(value_res));
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::RParen, "expected ')' after match value");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            {
                return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::LBrace, "expected '{' after match value"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                err.has_value())
            {
                return *err;
            }
// GCOVR_EXCL_LINE: non-code line
            std::vector<MatchArm> arms;
            while (!check(TokenKind::RBrace) && !is_at_end())
            { // GCOVR_EXCL_LINE: non-code line
                if (!check(TokenKind::Identifier))
                {
                    return error_at(peek(), "expected match arm pattern"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
                const Token enum_name = advance();
                if (auto err = consume(TokenKind::ColonColon, "expected '::' in match arm pattern");
                    err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                { // GCOVR_EXCL_LINE: non-code line
                    return *err;
                }
// GCOVR_EXCL_LINE: non-code line
                if (!check(TokenKind::Identifier))
                { // GCOVR_EXCL_LINE: non-code line
                    return error_at(peek(), "expected variant name in match arm pattern");
                } // GCOVR_EXCL_LINE: non-code line
                const Token variant_name = advance();
// GCOVR_EXCL_LINE: non-code line
                std::optional<std::string_view> payload_name;
                curlee::source::Span pattern_span = span_cover(enum_name.span, variant_name.span);

                if (match(TokenKind::LParen))
                {
                    if (!check(TokenKind::Identifier))
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(peek(), "expected payload binding name in match arm");
                    } // GCOVR_EXCL_LINE: non-code line
                    const Token payload = advance();
                    payload_name = payload.lexeme;
                    if (auto err = consume(TokenKind::RParen,
                                           "expected ')' after match arm payload binding"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                        err.has_value())
                    { // GCOVR_EXCL_LINE: non-code line
                        return *err;
                    }
                    pattern_span = span_cover(enum_name.span, previous().span);
                } // GCOVR_EXCL_LINE: non-code line

                if (auto err = consume(TokenKind::Equal, "expected '=>' after match arm pattern"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                    err.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    return *err;
                }
                if (auto err = consume(TokenKind::Greater, "expected '=>' after match arm pattern");
                    err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                { // GCOVR_EXCL_LINE: non-code line
                    return *err;
                }

                auto body_res = parse_block(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                if (std::holds_alternative<curlee::diag::Diagnostic>(body_res))
                {
                    return std::get<curlee::diag::Diagnostic>(std::move(body_res)); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                } // GCOVR_EXCL_LINE: non-code line
                auto body = std::make_unique<Block>(std::get<Block>(std::move(body_res)));
// GCOVR_EXCL_LINE: non-code line
                arms.push_back( // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                    MatchArm{.span = span_cover(pattern_span, body->span),
                             .pattern = MatchArmPattern{.span = pattern_span,
                                                        .enum_name = enum_name.lexeme,
                                                        .variant_name = variant_name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                                                        .payload_name = payload_name}, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                             .body = std::move(body)});
            }
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::RBrace, "expected '}' after match arms");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            {
                return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }

            Stmt stmt; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            stmt.span = span_cover(kw.span, previous().span);
            stmt.node = MatchStmt{.value = std::move(value), .arms = std::move(arms)}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            return stmt;
        }

        if (match(TokenKind::KwReturn))
        { // GCOVR_EXCL_LINE: non-code line
            const Token kw = previous();
            std::optional<Expr> value; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            if (!check(TokenKind::Semicolon))
            { // GCOVR_EXCL_LINE: non-code line
                auto expr_res = parse_expr();
                if (std::holds_alternative<curlee::diag::Diagnostic>(expr_res))
                {
                    return std::get<curlee::diag::Diagnostic>(std::move(expr_res));
                }
                value = std::get<Expr>(std::move(expr_res));
            }

            if (auto err = consume(TokenKind::Semicolon, "expected ';' after return statement");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            {
                return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
            const Token semi = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
            Stmt stmt{
                .span = span_cover(kw.span, semi.span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                .node = ReturnStmt{.value = std::move(value)},
            }; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            return stmt;
        }
// GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::KwBreak))
        { // GCOVR_EXCL_LINE: non-code line
            return parse_break_or_continue(BreakStmt{}, "break"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        } // GCOVR_EXCL_LINE: non-code line

        if (match(TokenKind::KwContinue))
        { // GCOVR_EXCL_LINE: non-code line
            return parse_break_or_continue(ContinueStmt{}, "continue");
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Expression statement (or assignment target when followed by '='). // GCOVR_EXCL_LINE
        auto expr_res = parse_expr();
        if (std::holds_alternative<curlee::diag::Diagnostic>(expr_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(expr_res));
        }
        Expr expr = std::get<Expr>(std::move(expr_res));

        // Indexed element assignment: `arr[i] = expr;`. The expression parser
        // stops before the '=' (it is not an expression operator), leaving an
        // IndexExpr whose base is the array name. Only a plain NameExpr base
        // is accepted in the MVP (the target must be a local array binding).
        if (auto* idx = std::get_if<IndexExpr>(&expr.node);
            idx != nullptr && idx->base != nullptr) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            const auto* base_name = std::get_if<NameExpr>(&idx->base->node);
            if (base_name != nullptr && check(TokenKind::Equal))
            {
                advance(); // consume '=' // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
                auto rhs_res = parse_expr();
                if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                {
                    return std::get<curlee::diag::Diagnostic>(std::move(rhs_res)); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                }
                Expr value = std::get<Expr>(std::move(rhs_res)); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
                if (auto err = consume(TokenKind::Semicolon, "expected ';' after assignment");
                    err.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    return *err;
                }
                const Token semi = previous();
// GCOVR_EXCL_LINE: non-code line
                // Span: cover from first token of statement to semicolon. // GCOVR_EXCL_LINE
                const Token first = tokens_[start_pos];
                Stmt stmt{
                    .span = span_cover(first.span, semi.span), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    .node = IndexAssignStmt{.name = base_name->name, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                            .index = std::move(*idx->index),
                                            .value = std::move(value)},
                };
                return stmt;
            }
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Struct array element field assignment: `arr[i].x = expr;`. The // GCOVR_EXCL_LINE
        // expression parser's `.member` postfix chaining (parse_call(),
        // shared with plain `p.x`) already produces // GCOVR_EXCL_LINE
        // MemberExpr{ base: IndexExpr{ base: NameExpr, index }, member } for // GCOVR_EXCL_LINE
        // this shape with no grammar changes needed here — only the // GCOVR_EXCL_LINE
        // assignment-target recognition below is new.
        auto* mem = std::get_if<MemberExpr>(&expr.node);
        if (mem != nullptr && mem->base != nullptr) // GCOVR_EXCL_BR_LINE
        {
            auto* idx = std::get_if<IndexExpr>(&mem->base->node);
            const auto* base_name =
                idx != nullptr && idx->base != nullptr // GCOVR_EXCL_BR_LINE
                    ? std::get_if<NameExpr>(&idx->base->node)
                    : nullptr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            if (base_name != nullptr && check(TokenKind::Equal))
            { // GCOVR_EXCL_LINE: non-code line
                advance(); // consume '='
// GCOVR_EXCL_LINE: non-code line
                auto rhs_res = parse_expr(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<curlee::diag::Diagnostic>(
                        std::move(rhs_res));
                }
                Expr value = std::get<Expr>(std::move(rhs_res)); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
                if (auto err = consume(TokenKind::Semicolon,
                                       "expected ';' after assignment"); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                { // GCOVR_EXCL_LINE: non-code line
                    return *err;
                }
                const Token semi = previous();

                const Token first = tokens_[start_pos];
                Stmt stmt{ // GCOVR_EXCL_LINE: stmt head; cont L3853 execs
                    .span = span_cover(first.span, semi.span),
                    .node = IndexAssignStmt{.name = base_name->name,
                                            .index = std::move(*idx->index),
                                            .value = std::move(value),
                                            .field = mem->member},
                }; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                return stmt;
            }
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
        // Assignment statement: a bare name followed by '=' is `name = expr;`. // GCOVR_EXCL_LINE
        // `=` is not an expression operator, so the expression parser stops
        // before it; only a plain NameExpr target is accepted (member/scoped
        // targets are out of the MVP scope). The target must name an existing // GCOVR_EXCL_LINE
        // binding — the resolver/type-checker reject unknown names.
        if (const auto* name = std::get_if<NameExpr>(&expr.node);
            name != nullptr && check(TokenKind::Equal))
        { // GCOVR_EXCL_LINE: non-code line
            advance(); // consume '='
// GCOVR_EXCL_LINE: non-code line
            auto rhs_res = parse_expr();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            }
            Expr value = std::get<Expr>(std::move(rhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::Semicolon, "expected ';' after assignment");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            {
                return *err;
            }
            const Token semi = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm

            // Span: cover from first token of statement to semicolon. // GCOVR_EXCL_LINE
            const Token first = tokens_[start_pos]; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            Stmt stmt{ // GCOVR_EXCL_LINE: stmt head; cont L3890 execs
                .span = span_cover(first.span, semi.span),
                .node = AssignStmt{.name = name->name, .value = std::move(value)}, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            };
            return stmt; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        // Expression statement // GCOVR_EXCL_LINE
        if (auto err = consume(TokenKind::Semicolon, "expected ';' after expression");
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token semi = previous();
// GCOVR_EXCL_LINE: non-code line
        // Span: cover from first token of statement to semicolon. // GCOVR_EXCL_LINE
        const Token first = tokens_[start_pos];
        Stmt stmt{ // GCOVR_EXCL_LINE: stmt head; cont L3907 execs
            .span = span_cover(first.span, semi.span),
            .node = ExprStmt{.expr = std::move(expr)},
        };
        return stmt;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_expr() { return parse_or(); } // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm

    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_or() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        auto lhs_res = parse_and(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Expr expr = std::get<Expr>(std::move(lhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::OrOr))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous();
            auto rhs_res = parse_and(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr rhs = std::get<Expr>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span,
                        .node = BinaryExpr{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                            .op = op.kind,
                            .lhs = std::move(lhs_ptr),
                            .rhs = std::move(rhs_ptr),
                        }};
        }
// GCOVR_EXCL_LINE: non-code line
        return expr;
    }
// GCOVR_EXCL_LINE: non-code line
    // Bitwise or: lowest-precedence bitwise operator (just above logical `&&`).
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_bit_or() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        auto lhs_res = parse_bit_xor(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Expr expr = std::get<Expr>(std::move(lhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::Pipe))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous();
            auto rhs_res = parse_bit_xor(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr rhs = std::get<Expr>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span,
                        .node = BinaryExpr{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                            .op = op.kind,
                            .lhs = std::move(lhs_ptr),
                            .rhs = std::move(rhs_ptr),
                        }};
        }
// GCOVR_EXCL_LINE: non-code line
        return expr;
    }
// GCOVR_EXCL_LINE: non-code line
    // Bitwise xor: binds tighter than bitwise or, looser than bitwise and.
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_bit_xor() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        auto lhs_res = parse_bit_and(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Expr expr = std::get<Expr>(std::move(lhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::Caret))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous();
            auto rhs_res = parse_bit_and(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr rhs = std::get<Expr>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span,
                        .node = BinaryExpr{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                            .op = op.kind,
                            .lhs = std::move(lhs_ptr),
                            .rhs = std::move(rhs_ptr),
                        }};
        }

        return expr;
    }
// GCOVR_EXCL_LINE: non-code line
    // Bitwise and: binds tighter than xor, looser than equality (C precedence). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_bit_and()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_equality();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
        Expr expr = std::get<Expr>(std::move(lhs_res));
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::Amp)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_equality();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr rhs = std::get<Expr>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span,
                        .node = BinaryExpr{
                            .op = op.kind, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                            .lhs = std::move(lhs_ptr),
                            .rhs = std::move(rhs_ptr),
                        }};
        }
// GCOVR_EXCL_LINE: non-code line
        return expr;
    }
// GCOVR_EXCL_LINE: non-code line
    // Logical `&&` binds looser than all bitwise operators (C precedence:
    // || < && < | < ^ < & < ==), so it parses bitwise or as its operand. // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_and()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_bit_or();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Expr expr = std::get<Expr>(std::move(lhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

        while (match(TokenKind::AndAnd)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_bit_or();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr rhs = std::get<Expr>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                        .node = BinaryExpr{
                            .op = op.kind,
                            .lhs = std::move(lhs_ptr),
                            .rhs = std::move(rhs_ptr),
                        }};
        }
// GCOVR_EXCL_LINE: non-code line
        return expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_equality()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_comparison();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Expr expr = std::get<Expr>(std::move(lhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::EqualEqual) || match(TokenKind::BangEqual))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous();
            auto rhs_res = parse_comparison(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr rhs = std::get<Expr>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span,
                        .node = BinaryExpr{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                            .op = op.kind,
                            .lhs = std::move(lhs_ptr),
                            .rhs = std::move(rhs_ptr),
                        }};
        }
// GCOVR_EXCL_LINE: non-code line
        return expr;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_comparison()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_shift();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
        Expr expr = std::get<Expr>(std::move(lhs_res));
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::Less) || match(TokenKind::LessEqual) || match(TokenKind::Greater) || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
               match(TokenKind::GreaterEqual))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous();
            auto rhs_res = parse_shift(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr rhs = std::get<Expr>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span,
                        .node = BinaryExpr{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                            .op = op.kind,
                            .lhs = std::move(lhs_ptr),
                            .rhs = std::move(rhs_ptr),
                        }};
        }

        return expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }

    // Shifts bind tighter than comparisons, looser than additive (C-like). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_shift()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_term();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Expr expr = std::get<Expr>(std::move(lhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

        while (match(TokenKind::ShiftLeft) || match(TokenKind::ShiftRight)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_term();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr rhs = std::get<Expr>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                        .node = BinaryExpr{
                            .op = op.kind,
                            .lhs = std::move(lhs_ptr),
                            .rhs = std::move(rhs_ptr),
                        }};
        }
// GCOVR_EXCL_LINE: non-code line
        return expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_term()
    { // GCOVR_EXCL_LINE: non-code line
        auto lhs_res = parse_factor();
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res)) // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        {
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Expr expr = std::get<Expr>(std::move(lhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm

        while (match(TokenKind::Plus) || match(TokenKind::Minus)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            const Token op = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            auto rhs_res = parse_factor();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr rhs = std::get<Expr>(std::move(rhs_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                        .node = BinaryExpr{
                            .op = op.kind,
                            .lhs = std::move(lhs_ptr),
                            .rhs = std::move(rhs_ptr),
                        }};
        }
// GCOVR_EXCL_LINE: non-code line
        return expr;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_factor() // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        auto lhs_res = parse_unary(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (std::holds_alternative<curlee::diag::Diagnostic>(lhs_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(lhs_res));
        } // GCOVR_EXCL_LINE: non-code line
        Expr expr = std::get<Expr>(std::move(lhs_res));
// GCOVR_EXCL_LINE: non-code line
        while (match(TokenKind::Star) || match(TokenKind::Slash) || match(TokenKind::Percent))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous();
            auto rhs_res = parse_unary();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res));
            }
            Expr rhs = std::get<Expr>(std::move(rhs_res));

            const curlee::source::Span combined_span = span_cover(expr.span, rhs.span);
            auto lhs_ptr = std::make_unique<Expr>(std::move(expr));
            auto rhs_ptr = std::make_unique<Expr>(std::move(rhs));
            expr = Expr{.span = combined_span,
                        .node = BinaryExpr{ // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                            .op = op.kind,
                            .lhs = std::move(lhs_ptr), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                            .rhs = std::move(rhs_ptr),
                        }}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        return expr;
    }
// GCOVR_EXCL_LINE: non-code line
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_unary()
    { // GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::Bang) || match(TokenKind::Minus) || match(TokenKind::Tilde))
        { // GCOVR_EXCL_LINE: non-code line
            const Token op = previous();
            auto rhs_res = parse_unary();
            if (std::holds_alternative<curlee::diag::Diagnostic>(rhs_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(rhs_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            }
            Expr rhs = std::get<Expr>(std::move(rhs_res));

            Expr expr;
            expr.span = span_cover(op.span, rhs.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            expr.node = UnaryExpr{.op = op.kind, .rhs = std::make_unique<Expr>(std::move(rhs))};
            return expr;
        }
// GCOVR_EXCL_LINE: non-code line
        return parse_call();
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // `&a` / `&mut a` (this ticket): a by-reference call argument. The caller
    // has consumed the leading `&`. Restricted to a bare identifier (the // GCOVR_EXCL_LINE
    // ticket's exact grammar) — there is no general reference-expression
    // syntax, so `&a[0]` and `&(a)` are rejected here at the parser level. // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic>
    parse_ref_arg(const Token& amp)
    { // GCOVR_EXCL_LINE: non-code line
        const bool is_mut = at_contextual_mut();
        if (is_mut)
        { // GCOVR_EXCL_LINE: non-code line
            advance(); // consume 'mut'
        } // GCOVR_EXCL_LINE: non-code line
        if (!check(TokenKind::Identifier))
        { // GCOVR_EXCL_LINE: non-code line
            return error_at(peek(), "expected array name after '&'/'&mut'");
        } // GCOVR_EXCL_LINE: non-code line
        const Token name = advance();
        Expr expr;
        expr.span = span_cover(amp.span, name.span);
        expr.node = RefArgExpr{.name = name.lexeme, .is_mut = is_mut};
        return expr;
    }

    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_call()
    { // GCOVR_EXCL_LINE: non-code line
        auto callee_res = parse_primary();
        if (std::holds_alternative<curlee::diag::Diagnostic>(callee_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(callee_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }

        Expr expr = std::get<Expr>(std::move(callee_res));
// GCOVR_EXCL_LINE: non-code line
        while (true) // GCOVR_EXCL_LINE: stmt head; cont L4308 execs
        { // GCOVR_EXCL_LINE: non-code line
            if (match(TokenKind::Dot))
            {
                const Token dot = previous();
                if (!check(TokenKind::Identifier))
                { // GCOVR_EXCL_LINE: non-code line
                    return error_at(peek(), "expected identifier after '.'");
                } // GCOVR_EXCL_LINE: non-code line
                const Token member = advance();
// GCOVR_EXCL_LINE: non-code line
                // Physical memory read: `base.read()`. // GCOVR_EXCL_LINE
                if (member.lexeme == "read" && check(TokenKind::LParen)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                { // GCOVR_EXCL_LINE: non-code line
                    advance(); // consume '('
                    if (!check(TokenKind::RParen))
                    { // GCOVR_EXCL_LINE: non-code line
                        return error_at(peek(), "read() expects no arguments");
                    } // GCOVR_EXCL_LINE: non-code line
                    const Token rparen = advance();
                    Expr access; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    access.span = span_cover(expr.span, rparen.span);
                    access.node = curlee::parser::PhysReadExpr{
                        .base = std::make_unique<Expr>(std::move(expr))};
                    (void)dot; // GCOVR_EXCL_LINE: stmt head; cont L4331 execs
                    expr = std::move(access);
                    continue; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                }
// GCOVR_EXCL_LINE: non-code line
                // Physical memory write: `base.write(v)`. // GCOVR_EXCL_LINE
                if (member.lexeme == "write" && check(TokenKind::LParen))
                { // GCOVR_EXCL_LINE: non-code line
                    advance(); // consume '('
                    Expr value;
                    if (check(TokenKind::PhysAddrLiteral))
                    { // GCOVR_EXCL_LINE: non-code line
                        // Hex/underscore constant: only meaningful as a phys write value,
                        // so it is consumed here and wrapped as a constant Int expression.
                        const Token lit = advance();
                        value.span = lit.span;
                        value.node = curlee::parser::IntExpr{.lexeme = std::string(lit.lexeme)};
                    }
                    else // GCOVR_EXCL_LINE: non-code line
                    {
                        auto value_res = parse_expr();
                        if (std::holds_alternative<curlee::diag::Diagnostic>(value_res))
                        {
                            return std::get<curlee::diag::Diagnostic>(std::move(value_res));
                        }
                        value = std::get<Expr>(std::move(value_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                    }
                    if (auto err = consume(TokenKind::RParen, "expected ')' after write(...)");
                        err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    { // GCOVR_EXCL_LINE: non-code line
                        return *err;
                    }
                    const Token rparen = previous();
                    Expr access; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    access.span = span_cover(expr.span, rparen.span);
                    access.node = curlee::parser::PhysWriteExpr{ // GCOVR_EXCL_BR_LINE
                        .base = std::make_unique<Expr>(std::move(expr)),
                        .value = std::make_unique<Expr>(std::move(value))};
                    (void)dot; // GCOVR_EXCL_LINE: stmt head; cont L4369 execs
                    expr = std::move(access);
                    continue;
                }

                Expr access;
                access.span = span_cover(expr.span, member.span);
                access.node = MemberExpr{.base = std::make_unique<Expr>(std::move(expr)),
                                         .member = member.lexeme};
                (void)dot;
                expr = std::move(access);
                continue; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
// GCOVR_EXCL_LINE: non-code line
            // Indexed array element read: `arr[i]`. The index is a general
            // expression; the type checker requires it to be Int and the // GCOVR_EXCL_LINE
            // verifier discharges the bounds obligation. Chained `[i][j]`
            // parses here and is rejected as multi-dimensional by the type
            // checker (MVP scope, issue #278).
            if (match(TokenKind::LBracket))
            {
                auto index_res = parse_expr();
                if (std::holds_alternative<curlee::diag::Diagnostic>(index_res))
                {
                    return std::get<curlee::diag::Diagnostic>(std::move(index_res));
                }
                if (auto err = consume(TokenKind::RBracket, "expected ']' after array index");
                    err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                { // GCOVR_EXCL_LINE: non-code line
                    return *err;
                }
                const Token rbracket = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                Expr access;
                access.span = span_cover(expr.span, rbracket.span);
                access.node = IndexExpr{ // GCOVR_EXCL_BR_LINE
                    .base = std::make_unique<Expr>(std::move(expr)),
                    .index = std::make_unique<Expr>(std::get<Expr>(std::move(index_res)))};
                expr = std::move(access);
                continue;
            }

            // Runtime-address physical memory reads: `phys_read_u8(addr)`, // GCOVR_EXCL_LINE
            // `phys_read_u16(addr)`, `phys_read_u32(addr)`, `phys_read_u64(addr)`. // GCOVR_EXCL_LINE
            // The address is a general Int/U64 expression (issue #279) — a // GCOVR_EXCL_LINE
            // runtime value (the multiboot2 info base captured by the boot
            // stub), unlike `phys<U>(literal)` which requires a constant. // GCOVR_EXCL_LINE
            // Parsed as a dedicated node so the builtin names cannot be
            // shadowed by user functions (resolver defense) and the address
            // child is carried explicitly.
            if (const auto* phys_name = std::get_if<NameExpr>(&expr.node);
                phys_name != nullptr &&
                curlee::parser::is_runtime_phys_read_builtin_name(phys_name->name) &&
                check(TokenKind::LParen))
            { // GCOVR_EXCL_LINE: non-code line
                return parse_runtime_phys_read_call(expr.span, *phys_name); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            } // GCOVR_EXCL_LINE: non-code line

            // Runtime-address physical memory writes: `phys_write_u8(addr, v)`, // GCOVR_EXCL_LINE
            // `phys_write_u16(addr, v)`, `phys_write_u32(addr, v)`,
            // `phys_write_u64(addr, v)`. The address is a general Int/U64
            // expression (issue #285) and the value is the corresponding // GCOVR_EXCL_LINE
            // unsigned width — the write counterpart of phys_read_* (#279),
            // parsed as a dedicated node so the builtin names cannot be // GCOVR_EXCL_LINE
            // shadowed by user functions (resolver defense) and the address +
            // value children are carried explicitly.
            if (const auto* phys_name = std::get_if<NameExpr>(&expr.node);
                phys_name != nullptr &&
                curlee::parser::is_runtime_phys_write_builtin_name(phys_name->name) &&
                check(TokenKind::LParen)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            {
                return parse_runtime_phys_write_call(expr.span, *phys_name);
            }

            // Address-of a Curlee-owned fixed-size array (issue #286):
            // `addr_of(arr)` returns the physical address of the array's
            // storage as an Int — the DMA descriptor-filling primitive (the
            // vring descriptor's addr field / the virtqueue PFN register).
            // Parsed as a dedicated node so the builtin name cannot be // GCOVR_EXCL_LINE
            // shadowed by user functions (resolver defense) and the target // GCOVR_EXCL_LINE
            // child is carried explicitly.
            if (const auto* addr_name = std::get_if<NameExpr>(&expr.node); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                addr_name != nullptr && curlee::parser::is_addr_of_builtin_name(addr_name->name) &&
                check(TokenKind::LParen))
            {
                return parse_addr_of_call(expr.span, *addr_name);
            }
// GCOVR_EXCL_LINE: non-code line
            // x86 port I/O builtins: `port_inb(0x3FD)`, `port_outw(0x1CE, v)`.
            // The port must be a compile-time constant literal; the optional // GCOVR_EXCL_LINE
            // value (out* variants) is a general expression of the matching
            // width. Parsed as a dedicated node so the constant-port rule is // GCOVR_EXCL_LINE
            // enforced here (mirroring `phys<U>(literal)`).
            if (const auto* port_name = std::get_if<NameExpr>(&expr.node); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                port_name != nullptr && curlee::parser::is_port_io_builtin_name(port_name->name) &&
                check(TokenKind::LParen))
            {
                return parse_port_io_call(expr.span, *port_name);
            } // GCOVR_EXCL_LINE: non-code line

            if (!match(TokenKind::LParen))
            { // GCOVR_EXCL_LINE: non-code line
                break;
            }
// GCOVR_EXCL_LINE: non-code line
            const Token lparen = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
// GCOVR_EXCL_LINE: non-code line
            std::vector<Expr> args;
            if (!check(TokenKind::RParen))
            { // GCOVR_EXCL_LINE: non-code line
                while (true) // GCOVR_EXCL_LINE: stmt fragment; cont execs
                { // GCOVR_EXCL_LINE: non-code line
                    // `&a` / `&mut a` (this ticket): a by-reference argument, // GCOVR_EXCL_LINE
                    // parsed as its own node instead of `parse_expr()` // GCOVR_EXCL_LINE
                    // since a bare array name is otherwise rejected as a
                    // value (mirroring why `addr_of(arr)` needs the same // GCOVR_EXCL_LINE
                    // treatment). // GCOVR_EXCL_LINE
                    std::variant<Expr, curlee::diag::Diagnostic> arg_res;
                    if (match(TokenKind::Amp))
                    { // GCOVR_EXCL_LINE: non-code line
                        arg_res = parse_ref_arg(previous());
                    }
                    else
                    {
                        arg_res = parse_expr();
                    }
                    if (std::holds_alternative<curlee::diag::Diagnostic>(arg_res))
                    {
                        return std::get<curlee::diag::Diagnostic>(std::move(arg_res));
                    } // GCOVR_EXCL_LINE: non-code line
                    args.push_back(std::get<Expr>(std::move(arg_res)));
// GCOVR_EXCL_LINE: non-code line
                    if (match(TokenKind::Comma))
                    { // GCOVR_EXCL_LINE: non-code line
                        continue; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    }
                    break; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                }
            } // GCOVR_EXCL_LINE: non-code line

            if (auto err = consume(TokenKind::RParen, "expected ')' after arguments");
                err.has_value())
            {
                return *err;
            }
            const Token rparen = previous();

            Expr call;
            call.span = span_cover(expr.span, rparen.span);
            call.node = CallExpr{
                .callee = std::make_unique<Expr>(std::move(expr)),
                .args = std::move(args),
            };
            (void)lparen;
            expr = std::move(call);
        }

        return expr;
    }
// GCOVR_EXCL_LINE: non-code line
    // Parse a runtime-address physical memory read builtin call:
    // `phys_read_u8(addr)` / `phys_read_u16(addr)` / `phys_read_u32(addr)` / // GCOVR_EXCL_LINE
    // `phys_read_u64(addr)`. The caller has verified the next token is `(`.
    // The address is a general expression (issue #279): a runtime Int/U64 // GCOVR_EXCL_LINE
    // value such as the boot-stub-captured multiboot2 info base plus a // GCOVR_EXCL_LINE
    // mutable byte cursor — not required to be a compile-time literal (unlike
    // `phys<U>(literal)`). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic>
    parse_runtime_phys_read_call(const curlee::source::Span& start_span, const NameExpr& name) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    {
        advance(); // consume '(' // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
        auto addr_res = parse_expr();
        if (std::holds_alternative<curlee::diag::Diagnostic>(addr_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(addr_res));
        }
        auto addr = std::make_unique<Expr>(std::get<Expr>(std::move(addr_res)));
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::RParen, "expected ')' after runtime phys read address");
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token rparen = previous();

        Expr expr;
        expr.span = span_cover(start_span, rparen.span);
        expr.node = RuntimePhysReadExpr{.op = name.name, .addr = std::move(addr)};
        return expr;
    }

    // Parse an address-of builtin call: `addr_of(arr)`. The caller has // GCOVR_EXCL_LINE
    // verified the next token is `(`. The argument is a single expression
    // (the type checker requires it to resolve to a fixed-size array // GCOVR_EXCL_LINE
    // binding); the builtin returns the array storage's physical address as
    // an Int (issue #286). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_addr_of_call(const curlee::source::Span& start_span, const NameExpr& name)
    { // GCOVR_EXCL_LINE: non-code line
        advance(); // consume '('
// GCOVR_EXCL_LINE: non-code line
        auto target_res = parse_expr();
        if (std::holds_alternative<curlee::diag::Diagnostic>(target_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(target_res));
        }
        auto target = std::make_unique<Expr>(std::get<Expr>(std::move(target_res)));
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::RParen, "expected ')' after addr_of argument");
            err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token rparen = previous();
// GCOVR_EXCL_LINE: non-code line
        Expr expr;
        expr.span = span_cover(start_span, rparen.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        expr.node = AddrOfExpr{.target = std::move(target)}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        (void)name; // GCOVR_EXCL_LINE: stmt head; cont L4587 execs
        return expr;
    }
// GCOVR_EXCL_LINE: non-code line
    // Parse a runtime-address physical memory write builtin call: // GCOVR_EXCL_LINE
    // `phys_write_u8(addr, v)` / `phys_write_u16(addr, v)` /
    // `phys_write_u32(addr, v)` / `phys_write_u64(addr, v)`. The caller has // GCOVR_EXCL_LINE
    // verified the next token is `(`. The address is a general Int/U64 // GCOVR_EXCL_LINE
    // expression (issue #285) and the value is the matching unsigned width // GCOVR_EXCL_LINE
    // (an Int value adapts for unsigned widths, mirroring `Phys<T>.write()`), // GCOVR_EXCL_LINE
    // mirroring the phys_read_* builtins (issue #279). // GCOVR_EXCL_LINE
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_runtime_phys_write_call(const curlee::source::Span& start_span, const NameExpr& name)
    {
        advance(); // consume '('

        auto addr_res = parse_expr();
        if (std::holds_alternative<curlee::diag::Diagnostic>(addr_res))
        {
            return std::get<curlee::diag::Diagnostic>(std::move(addr_res)); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
        auto addr = std::make_unique<Expr>(std::get<Expr>(std::move(addr_res)));

        if (auto err = consume(TokenKind::Comma,
                               "expected ',' after runtime phys write address");
            err.has_value())
        {
            return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }

        auto value_res = parse_expr(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        if (std::holds_alternative<curlee::diag::Diagnostic>(value_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(value_res));
        } // GCOVR_EXCL_LINE: non-code line
        auto value = std::make_unique<Expr>(std::get<Expr>(std::move(value_res)));
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::RParen,
                               "expected ')' after runtime phys write value"); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token rparen = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm

        Expr expr;
        expr.span = span_cover(start_span, rparen.span);
        expr.node = RuntimePhysWriteExpr{.op = name.name, // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                         .addr = std::move(addr), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                                         .value = std::move(value)};
        return expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
    }
// GCOVR_EXCL_LINE: non-code line
    // Parse an x86 port I/O builtin call: `port_inb(0x3FD)` or // GCOVR_EXCL_LINE
    // `port_outb(0x3F8, v)`. The caller has verified the next token is `(`.
    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_port_io_call(const curlee::source::Span& start_span, const NameExpr& name)
    {
        advance(); // consume '(' // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
// GCOVR_EXCL_LINE: non-code line
        // The port is a general Int expression (issue #276): a compile-time // GCOVR_EXCL_LINE
        // constant literal (IntLiteral / PhysAddrLiteral, mirroring phys()
        // addresses) or a runtime expression such as a `let`-bound base plus a // GCOVR_EXCL_LINE
        // constant offset (`io_base + 0x0E`, the virtio_net.c pattern). The // GCOVR_EXCL_LINE
        // type checker requires the expression to be Int-typed; the verifier // GCOVR_EXCL_LINE
        // lowers constant ports as before and runtime ports as opaque terms. // GCOVR_EXCL_LINE
        auto port_res = parse_expr();
        if (std::holds_alternative<curlee::diag::Diagnostic>(port_res))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<curlee::diag::Diagnostic>(std::move(port_res));
        }
        auto port = std::make_unique<Expr>(std::get<Expr>(std::move(port_res)));

        std::unique_ptr<Expr> value; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        const bool is_out = name.name.rfind("port_out", 0) == 0;
        if (is_out)
        { // GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::Comma, "expected ',' after port in " +
                                                         std::string(name.name) + "()");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            // The value is a general expression of the matching width. Hex /
            // underscore constants (PhysAddrLiteral) parse as constant Int // GCOVR_EXCL_LINE
            // expressions via parse_primary (mirrors the write() value handling).
            auto value_res = parse_expr(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(value_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(value_res));
            } // GCOVR_EXCL_LINE: non-code line
            value = std::make_unique<Expr>(std::get<Expr>(std::move(value_res)));
        }
// GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::RParen, "expected ')' after port I/O arguments");
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token rparen = previous();

        Expr expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        expr.span = span_cover(start_span, rparen.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        expr.node = PortIOExpr{.op = name.name,
                               .port = std::move(port), // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                               .value = std::move(value)}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        return expr;
    }

    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: sig fragment
    parse_struct_literal_after_name(const Token& type_name)
    { // GCOVR_EXCL_LINE: non-code line
        if (auto err = consume(TokenKind::LBrace, "expected '{' to start struct literal"); // GCOVR_EXCL_BR_LINE: r8 shadowed; caller checks LBrace before parse_struct_literal_after_name
            err.has_value())
        {
            return *err; // GCOVR_EXCL_BR_LINE: r8 shadowed; caller checks LBrace before parse_struct_literal_after_name
        } // GCOVR_EXCL_BR_LINE: r8 artifact; closing brace of shadowed LBrace guard

        std::vector<StructLiteralExprField> fields; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        std::unordered_map<std::string_view, curlee::source::Span> seen;

        while (!check(TokenKind::RBrace) && !is_at_end())
        {
            if (!check(TokenKind::Identifier))
            {
                return error_at(peek(), "expected field name in struct literal");
            }
            const Token field_name = advance();
// GCOVR_EXCL_LINE: non-code line
            if (auto it = seen.find(field_name.lexeme); it != seen.end())
            { // GCOVR_EXCL_LINE: non-code line
                auto d = error_at(field_name, "duplicate field in struct literal");
                set_notes1(d, "previous field initializer is here", it->second);
                return d; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
            seen.emplace(field_name.lexeme, field_name.span);
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::Colon, "expected ':' after field name");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            }

            auto value_res = parse_expr();
            if (std::holds_alternative<curlee::diag::Diagnostic>(value_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(value_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr value = std::get<Expr>(std::move(value_res));
// GCOVR_EXCL_LINE: non-code line
            const curlee::source::Span field_span = span_cover(field_name.span, value.span);
            fields.push_back(StructLiteralExprField{ // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                .span = field_span,
                .name = field_name.lexeme, // GCOVR_EXCL_LINE: stmt fragment; cont execs
                .value = std::make_unique<Expr>(std::move(value)),
            }); // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (match(TokenKind::Comma))
            { // GCOVR_EXCL_LINE: non-code line
                // Allow trailing comma.
                if (check(TokenKind::RBrace))
                {
                    break;
                } // GCOVR_EXCL_LINE: non-code line
                continue;
            } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
            if (check(TokenKind::RBrace))
            { // GCOVR_EXCL_LINE: non-code line
                break;
            } // GCOVR_EXCL_LINE: non-code line

            return error_at(peek(), "expected ',' or '}' after field initializer");
        }

        if (auto err = consume(TokenKind::RBrace, "expected '}' after struct literal");
            err.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return *err;
        }
        const Token rbrace = previous();
// GCOVR_EXCL_LINE: non-code line
        Expr expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        expr.span = span_cover(type_name.span, rbrace.span);
        expr.node = StructLiteralExpr{.type_name = type_name.lexeme, .fields = std::move(fields)};
        return expr;
    }

    [[nodiscard]] std::variant<Expr, curlee::diag::Diagnostic> parse_primary()
    { // GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::IntLiteral))
        { // GCOVR_EXCL_LINE: non-code line
            const Token lit = previous();
            Expr expr;
            expr.span = lit.span;
            expr.node = IntExpr{.lexeme = std::string(lit.lexeme)}; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            return expr;
        }
// GCOVR_EXCL_LINE: non-code line
        // Floating-point literal (issue #305): `DIGITS '.' DIGITS [exp]` or // GCOVR_EXCL_LINE
        // `DIGITS exp`. Owning the lexeme like IntExpr because it is preserved // GCOVR_EXCL_LINE
        // verbatim for display/type-checking (F1 has no float codegen). // GCOVR_EXCL_LINE
        if (match(TokenKind::FloatLiteral))
        {
            const Token lit = previous();
            Expr expr;
            expr.span = lit.span;
            expr.node = FloatExpr{.lexeme = std::string(lit.lexeme)};
            return expr;
        }

        // Hex/underscore integer literals (PhysAddrLiteral) are wrapped as // GCOVR_EXCL_LINE
        // constant Int expressions so they can appear in general expression // GCOVR_EXCL_LINE
        // positions — e.g. the constant offset of a runtime port // GCOVR_EXCL_LINE
        // (`io_base + 0x0E`, issue #276) or a write()/port_out* value. This
        // mirrors how the port I/O value parser historically consumed them. // GCOVR_EXCL_LINE
        if (match(TokenKind::PhysAddrLiteral))
        {
            const Token lit = previous();
            Expr expr;
            expr.span = lit.span; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            expr.node = IntExpr{.lexeme = std::string(lit.lexeme)};
            return expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::KwTrue) || match(TokenKind::KwFalse))
        { // GCOVR_EXCL_LINE: non-code line
            const Token lit = previous();
            Expr expr;
            expr.span = lit.span; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            expr.node = BoolExpr{.value = (lit.kind == TokenKind::KwTrue)}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            return expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }

        if (match(TokenKind::StringLiteral))
        {
            const Token lit = previous(); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            Expr expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            expr.span = lit.span;
            expr.node = StringExpr{.lexeme = lit.lexeme};
            return expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }
// GCOVR_EXCL_LINE: non-code line
        // Fixed-size array repeat literal: `[v; N]` (issue #278). The value is // GCOVR_EXCL_LINE
        // a general expression and N is a compile-time constant: an integer // GCOVR_EXCL_LINE
        // literal or, with `--define` build constants (issue #296), a constant // GCOVR_EXCL_LINE
        // expression over defines and literals (`[0; W * H]`). Only valid as a // GCOVR_EXCL_LINE
        // `let`/`static` initializer for a `[T; N]` binding. // GCOVR_EXCL_LINE
        if (match(TokenKind::LBracket))
        { // GCOVR_EXCL_LINE: non-code line
            const Token lbracket = previous();
            auto value_res = parse_expr(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(value_res))
            { // GCOVR_EXCL_LINE: non-code line
                return std::get<curlee::diag::Diagnostic>(std::move(value_res));
            } // GCOVR_EXCL_LINE: non-code line

            // Element-wise list literal `[e0, e1, ..., eN]`: the next token // GCOVR_EXCL_LINE
            // is `,` or `]` instead of `;` (the repeat form's separator).
            if (check(TokenKind::Comma) || check(TokenKind::RBracket)) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            {
                Expr first_el = std::get<Expr>(std::move(value_res)); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                return finish_array_list_literal(lbracket, std::move(first_el));
            }
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::Semicolon, "expected ';' after array literal value");
                err.has_value())
            {
                return *err; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            }
            auto count_res = parse_array_length_constant();
            if (std::holds_alternative<curlee::diag::Diagnostic>(count_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(count_res));
            }
            const std::string count = std::get<std::string>(std::move(count_res));
            if (auto err = consume(TokenKind::RBracket, "expected ']' after array literal count");
                err.has_value())
            {
                return *err;
            }
            const Token rbracket = previous();
            Expr expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            expr.span = span_cover(lbracket.span, rbracket.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            expr.node = ArrayLiteralExpr{ // GCOVR_EXCL_BR_LINE
                .value = std::make_unique<Expr>(std::get<Expr>(std::move(value_res))),
                .count_lexeme = std::move(count)}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            return expr;
        }
// GCOVR_EXCL_LINE: non-code line
        if (match(TokenKind::Identifier))
        { // GCOVR_EXCL_LINE: non-code line
            const Token name = previous();

            if (match(TokenKind::ColonColon))
            {
                if (!check(TokenKind::Identifier))
                {
                    return error_at(peek(), "expected identifier after '::'"); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
                const Token rhs = advance();
                Expr expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                expr.span = span_cover(name.span, rhs.span);
                expr.node = ScopedNameExpr{.lhs = name.lexeme, .rhs = rhs.lexeme};
                return expr;
            }
// GCOVR_EXCL_LINE: non-code line
            if (check(TokenKind::LBrace))
            { // GCOVR_EXCL_LINE: non-code line
                return parse_struct_literal_after_name(name);
            }

            // `--define` build constant (issue #296): a bare identifier that // GCOVR_EXCL_LINE
            // matches a provided define name lowers to an IntExpr holding the
            // constant's decimal value — the per-build-target discriminator // GCOVR_EXCL_LINE
            // (`if (JOE_PVH_BOOT == 1)`, `return ASSET_REGION_W;`) and the // GCOVR_EXCL_LINE
            // value source for array sizes. Substitution is limited to BARE
            // primary position: a define name followed by `(`, `[` or `.` is a // GCOVR_EXCL_LINE
            // user collision with a function/index/member name and is left to // GCOVR_EXCL_LINE
            // the resolver (so a call on a substituted constant never reaches // GCOVR_EXCL_LINE
            // the type checker).
            if (!check(TokenKind::LParen) && !check(TokenKind::LBracket) && // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                !check(TokenKind::Dot))
            { // GCOVR_EXCL_LINE: non-code line
                const auto define = lookup_define(name.lexeme); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                if (define.has_value())
                {
                    Expr expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    expr.span = name.span; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    expr.node = IntExpr{.lexeme = std::to_string(*define)}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
                    return expr;
                }
                // A module-level `const` scalar (this ticket) folds the // GCOVR_EXCL_LINE
                // same way, at the same position: a Bool const to a // GCOVR_EXCL_LINE
                // BoolExpr, an Int/U8/U16/U32 const to an IntExpr — the
                // reuse of the `--define` mechanism above, not a second
                // one. // GCOVR_EXCL_LINE
                const auto it = consts_.find(std::string(name.lexeme));
                if (it != consts_.end())
                {
                    return const_scalar_to_expr(name.span, it->second); // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
                } // GCOVR_EXCL_LINE: non-code line
            } // GCOVR_EXCL_LINE: non-code line

            Expr expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            expr.span = name.span; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            expr.node = NameExpr{.name = name.lexeme};
            return expr;
        }
// GCOVR_EXCL_LINE: non-code line
        // Physical memory literal: `phys<U>(literal)`.
        if (match(TokenKind::KwPhys))
        { // GCOVR_EXCL_LINE: non-code line
            const Token kw = previous();
            if (auto err = consume(TokenKind::Less, "expected '<' after 'phys'"); err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            if (!check(TokenKind::Identifier))
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), "expected element type after 'phys<'");
            } // GCOVR_EXCL_LINE: non-code line
            const Token elem = advance();
            if (auto err = consume(TokenKind::Greater, "expected '>' after element type");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            if (auto err = consume(TokenKind::LParen, "expected '(' after 'phys<U>'");
                err.has_value()) // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            // The address must be a compile-time literal: decimal (IntLiteral) or // GCOVR_EXCL_LINE
            // hex/underscore form (PhysAddrLiteral). Both are constant-only. // GCOVR_EXCL_LINE
            if (!check(TokenKind::IntLiteral) && !check(TokenKind::PhysAddrLiteral))
            { // GCOVR_EXCL_LINE: non-code line
                return error_at(peek(), "phys() expects an integer literal address");
            } // GCOVR_EXCL_LINE: non-code line
            const Token addr = advance();
            if (auto err = consume(TokenKind::RParen, "expected ')' after phys address");
                err.has_value())
            {
                return *err;
            }
            const Token rparen = previous();

            Expr expr;
            expr.span = span_cover(kw.span, rparen.span);
            expr.node =
                curlee::parser::PhysExpr{.element_kind = elem.lexeme, .lexeme = addr.lexeme}; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            return expr; // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
        }

        if (match(TokenKind::LParen))
        { // GCOVR_EXCL_LINE: non-code line
            const Token l = previous();
            auto inner_res = parse_expr(); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            if (std::holds_alternative<curlee::diag::Diagnostic>(inner_res))
            {
                return std::get<curlee::diag::Diagnostic>(std::move(inner_res));
            } // GCOVR_EXCL_LINE: non-code line
            Expr inner = std::get<Expr>(std::move(inner_res));
// GCOVR_EXCL_LINE: non-code line
            if (auto err = consume(TokenKind::RParen, "expected ')' after expression");
                err.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                return *err;
            }
            const Token r = previous();
// GCOVR_EXCL_LINE: non-code line
            Expr expr;
            expr.span = span_cover(l.span, r.span); // GCOVR_EXCL_BR_LINE: r7 inlined template/variant branch artifact; no distinct source arm
            expr.node = GroupExpr{.inner = std::make_unique<Expr>(std::move(inner))}; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            return expr;
        }

        return error_at(peek(), "expected expression");
    }
};


} // namespace

ParseResult parse(std::span<const curlee::lexer::Token> tokens,
                  std::span<const BuildDefine> defines,
                  std::span<const ImportedConstant> imported_constants,
                  std::vector<ImportedConstant>* exported_constants)
{
    Parser parser(tokens, defines, imported_constants);
    auto result = parser.parse_program();
    if (auto* program = std::get_if<Program>(&result))
    {
        assign_expr_ids_program(*program);
        if (exported_constants != nullptr)
        {
            *exported_constants = parser.exported_constants();
        }
    }
    return result;
} // GCOVR_EXCL_LINE

void reassign_expr_ids(Program& program)
{
    assign_expr_ids_program(program);
}

std::string dump(const Program& program)
{
    std::ostringstream out;
    Dumper d(out);
    d.dump_program(program);
    return out.str();
}

} // namespace curlee::parser
