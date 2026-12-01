// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

#include <cstdio>

namespace curlee::codegen
{

void CEmitter::set_hosted_mode(bool hosted)
{
    hosted_ = hosted;
}

void CEmitter::set_baked_caps(const std::set<std::string>& caps)
{
    baked_caps_ = caps;
}

void CEmitter::set_baked_seed(std::optional<std::uint64_t> seed)
{
    baked_seed_ = seed;
}

std::string_view CEmitter::target_label() const
{
    return hosted_ ? "hosted target" : "freestanding target";
}

bool CEmitter::baked_cap_granted(std::string_view cap) const
{
    return baked_caps_.count(std::string(cap)) > 0;
}

bool CEmitter::require_baked_cap(std::string_view cap, Span span)
{
    if (baked_cap_granted(cap))
    {
        return true;
    }
    push_error(span, "capability not granted: " + std::string(cap));
    return false;
}

std::optional<std::string> CEmitter::try_emit_enum_ctor_call(
    const CallExpr& expr, Span span)
{
    // Enum constructor: `Enum::Variant(payload)` or bare
    // `Enum::Variant`.
    const auto* callee_scoped =
        std::get_if<ScopedNameExpr>(&expr.callee->node);
    if (callee_scoped == nullptr)
    {
        return std::nullopt;
    }
    if (expr.args.size() > 1)
    {
        push_error(span, "enum constructors in " +
                             std::string(target_label()) +
                             " accept at most one payload argument");
        return "0";
    }
    const Expr* payload = expr.args.empty() ? nullptr : &expr.args[0];
    return emit_enum_constructor(*callee_scoped, payload, span);
}

bool CEmitter::is_string_expr(const Expr& expr) const
{
    if (type_info_ == nullptr)
    {
        return false;
    }
    const auto typed = type_info_->type_of(expr.id);
    if (!typed.has_value())
    {
        return false;
    }
    return typed->kind == curlee::types::TypeKind::String;
}

std::optional<std::string> CEmitter::try_emit_hosted_string_add(
    const Expr& expr)
{
    const auto* plus = std::get_if<BinaryExpr>(&expr.node);
    if (plus == nullptr || plus->op != curlee::lexer::TokenKind::Plus)
    {
        return std::nullopt;
    }
    // The type checker types `String + String` itself as String, so
    // one check on the result suffices (a mixed shape never reaches
    // codegen; without type information the plain operator applies).
    if (!is_string_expr(expr))
    {
        return std::nullopt;
    }
    const std::string lhs = emit_expr_as_text(*plus->lhs);
    if (!diags_.empty())
    {
        return "0";
    }
    const std::string rhs = emit_expr_as_text(*plus->rhs);
    if (!diags_.empty())
    {
        return "0";
    }
    return "curlee_str_concat(" + lhs + ", " + rhs + ")";
}

bool CEmitter::check_hosted_arity(const CallExpr& expr, Span span,
                                  const std::string& name, std::size_t want)
{
    if (expr.args.size() == want)
    {
        return true;
    }
    push_error(span, name + " expects exactly " + std::to_string(want) +
                         " argument(s)");
    return false;
}

std::optional<std::string> CEmitter::emit_hosted_print(
    const CallExpr& expr, Span span)
{
    if (!check_hosted_arity(expr, span, "print", 1))
    {
        return "0";
    }
    const std::string arg = emit_expr_as_text(expr.args[0]);
    if (!diags_.empty())
    {
        return "0";
    }
    // The type checker admits only Int, Bool and String here; without
    // type information the call cannot be typed, so fail closed.
    std::string suffix;
    if (type_info_ != nullptr)
    {
        const auto typed = type_info_->type_of(expr.args[0].id);
        if (typed.has_value())
        {
            if (typed->kind == curlee::types::TypeKind::Int)
            {
                suffix = "int";
            }
            else if (typed->kind == curlee::types::TypeKind::Bool)
            {
                suffix = "bool";
            }
            else if (typed->kind == curlee::types::TypeKind::String)
            {
                suffix = "str";
            }
        }
    }
    if (suffix.empty())
    {
        push_error(span, "cannot emit print without Int, Bool, or "
                         "String type information in hosted target");
        return "0";
    }
    return "curlee_print_" + suffix + "(" + arg + ")";
}

std::optional<std::string> CEmitter::emit_hosted_read_line(
    const CallExpr& expr, Span span)
{
    if (!check_hosted_arity(expr, span, "__read_line", 1))
    {
        return "0";
    }
    return "curlee_read_line()";
}

std::optional<std::string> CEmitter::emit_hosted_fs_read(
    const CallExpr& expr, Span span)
{
    if (!check_hosted_arity(expr, span, "__fs_read_text", 2))
    {
        return "0";
    }
    const std::string path = emit_expr_as_text(expr.args[0]);
    if (!diags_.empty())
    {
        return "0";
    }
    return "curlee_fs_read_text(" + path + ")";
}

std::optional<std::string> CEmitter::emit_hosted_fs_write(
    const CallExpr& expr, Span span)
{
    if (!check_hosted_arity(expr, span, "__fs_write_text", 3))
    {
        return "0";
    }
    const std::string path = emit_expr_as_text(expr.args[0]);
    if (!diags_.empty())
    {
        return "0";
    }
    const std::string content = emit_expr_as_text(expr.args[1]);
    if (!diags_.empty())
    {
        return "0";
    }
    return "curlee_fs_write_text(" + path + ", " + content + ")";
}

std::optional<std::string> CEmitter::emit_hosted_tty(
    const CallExpr& expr, Span span, const NameExpr& callee_name)
{
    const std::string name(callee_name.name);
    if (name == "__tty_clear")
    {
        if (!check_hosted_arity(expr, span, name, 1))
        {
            return "0";
        }
        return "curlee_tty_clear()";
    }
    if (name == "__tty_flush")
    {
        if (!check_hosted_arity(expr, span, name, 1))
        {
            return "0";
        }
        return "curlee_tty_flush()";
    }
    if (!check_hosted_arity(expr, span, name, 4))
    {
        return "0";
    }
    const std::string row = emit_expr_as_text(expr.args[0]);
    if (!diags_.empty())
    {
        return "0";
    }
    const std::string col = emit_expr_as_text(expr.args[1]);
    if (!diags_.empty())
    {
        return "0";
    }
    const std::string text = emit_expr_as_text(expr.args[2]);
    if (!diags_.empty())
    {
        return "0";
    }
    return "curlee_tty_write_at(" + row + ", " + col + ", " + text + ")";
}

std::optional<std::string> CEmitter::emit_hosted_rng(
    const CallExpr& expr, Span span)
{
    if (!check_hosted_arity(expr, span, "__rng_next_int", 2))
    {
        return "0";
    }
    const std::string bound = emit_expr_as_text(expr.args[0]);
    if (!diags_.empty())
    {
        return "0";
    }
    return "curlee_rng_next_int(" + bound + ")";
}

std::optional<std::string> CEmitter::emit_hosted_builtin_call(
    const CallExpr& expr, Span span, const NameExpr& callee_name)
{
    const std::string name(callee_name.name);
    if (!curlee::resolver::is_builtin_call_name(name))
    {
        // An ordinary function call: resolved below like any other.
        return std::nullopt;
    }
    const auto need = hosted_capability_for_builtin(name);
    if (!need.has_value())
    {
        // Shared builtins lower exactly as on the freestanding target.
        // variant_is/variant_unwrap fall through to the caller below.
        if (name == "len")
        {
            return emit_len_call(expr, span).value();
        }
        if (name == "box_ok" || name == "box_free")
        {
            return emit_box_builtin_call(callee_name, expr, span);
        }
        if (name == "f32" || name == "f64")
        {
            return emit_float_conv_call(callee_name, expr, span).value();
        }
        if (name == "variant_is" || name == "variant_unwrap")
        {
            return std::nullopt;
        }
        push_error(span,
                   "builtin " + name + " is not supported in hosted target");
        return "0";
    }
    if (!require_baked_cap(*need, span))
    {
        return "0";
    }
    if (name == "print")
    {
        return emit_hosted_print(expr, span);
    }
    if (name == "__read_line")
    {
        return emit_hosted_read_line(expr, span);
    }
    if (name == "__fs_read_text")
    {
        return emit_hosted_fs_read(expr, span);
    }
    if (name == "__fs_write_text")
    {
        return emit_hosted_fs_write(expr, span);
    }
    if (name == "__tty_clear" || name == "__tty_write_at" ||
        name == "__tty_flush")
    {
        return emit_hosted_tty(expr, span, callee_name);
    }
    return emit_hosted_rng(expr, span);
}

namespace
{

const Function* find_hosted_main(const Program& program)
{
    for (const auto& f : program.functions)
    {
        if (f.name == "main" && !f.is_ghost && !f.is_extern)
        {
            return &f;
        }
    }
    return nullptr;
}

bool is_plain_cap_name(const std::string& cap)
{
    if (cap.empty())
    {
        return false;
    }
    for (const char c : cap)
    {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                        c == '-';
        if (!ok)
        {
            return false;
        }
    }
    return true;
}

} // namespace

std::optional<std::vector<Diagnostic>> check_hosted_bake(
    const Program& program, const std::set<std::string>& baked_caps,
    std::optional<std::uint64_t> baked_seed)
{
    // Diagnostics attach to `main` so the CLI renders them against the
    // entry file (spans from imported files would collide there).
    const Function* entry = find_hosted_main(program);
    const Span span = entry != nullptr ? entry->span : Span{};
    // The seed gate mirrors the `run` gate; the CLI reports the same
    // diagnostic with file context before codegen runs. The manual loop
    // (rather than set::count) keeps every branch covered: empty,
    // mismatching, and matching baked sets all occur.
    bool rng_baked = false;
    for (const auto& cap : baked_caps)
    {
        if (cap == "rng.seeded")
        {
            rng_baked = true;
            break;
        }
    }
    if (rng_baked && !baked_seed.has_value())
    {
        std::vector<Diagnostic> diags;
        diags.push_back(error_at_function(
            "main", span, "missing RNG seed; pass --seed <n>"));
        return diags;
    }
    for (const auto& cap : baked_caps)
    {
        if (!is_plain_cap_name(cap))
        {
            std::vector<Diagnostic> diags;
            diags.push_back(error_at_function(
                "main", span,
                "invalid capability name in hosted build: '" + cap + "'"));
            return diags;
        }
    }
    // The wrapper reports an Int exit code, or 0 for Unit; anything
    // else has no exit-code representation.
    if (entry != nullptr && entry->return_type.has_value() &&
        entry->return_type->name != "Int" &&
        entry->return_type->name != "Unit")
    {
        std::vector<Diagnostic> diags;
        diags.push_back(error_at_function(
            "main", span, "'main' must return Int or Unit in hosted target"));
        return diags;
    }
    return std::nullopt;
}

std::string build_hosted_main(const Program& program,
                              const std::set<std::string>& baked_caps,
                              std::optional<std::uint64_t> baked_seed)
{
    const Function* entry = find_hosted_main(program);
    if (entry == nullptr)
    {
        return "";
    }
    std::string caps;
    for (const auto& cap : baked_caps)
    {
        if (!caps.empty())
        {
            caps += " ";
        }
        caps += cap;
    }
    const std::string has_seed = baked_seed.has_value() ? "1" : "0";
    // Full-width decimal plus the ULL suffix and terminator always fit.
    char seed_text[24] = "0ULL";
    if (baked_seed.has_value())
    {
        std::snprintf(seed_text, sizeof seed_text, "%lluULL",
                      static_cast<unsigned long long>(*baked_seed));
    }
    const std::string seed = seed_text;
    const bool returns_void = !entry->return_type.has_value() ||
                              entry->return_type->name == "Unit";
    std::string out = "\nint main(void)\n{\n";
    out += "    curlee_hosted_init(\"" + caps + "\", " + has_seed + ", " +
           seed + ");\n";
    if (returns_void)
    {
        out += "    curlee_main();\n    return 0;\n}\n";
    }
    else
    {
        out += "    int64_t curlee_exit_code = curlee_main();\n";
        out += "    return (int)(curlee_exit_code & 0xff);\n}\n";
    }
    return out;
}

} // namespace curlee::codegen
