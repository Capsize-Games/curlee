// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/parser/ast.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/verification/body_effects.h>
#include <string_view>
#include <variant>
#include <vector>

/**
 * @file effect_recorder.h
 * @brief The expression-level half of walk_body_effects.
 */

namespace curlee::verification::detail
{

using curlee::parser::Expr;
using curlee::parser::Function;

/// The names bound by the function's parameters and the blocks around the
/// statement being walked.
class LocalNames
{
  public:
    LocalNames() { open(); }

    void open() { scopes_.emplace_back(); }
    void close() { scopes_.pop_back(); }
    void declare(std::string_view name) { scopes_.back().insert(name); }

    bool contains(std::string_view name) const
    {
        for (const auto& scope : scopes_)
        {
            if (scope.contains(name))
            {
                return true;
            }
        }
        return false;
    }

  private:
    std::vector<StaticNames> scopes_;
};

/// Records what the expressions of one function do to statics.
class EffectRecorder
{
  public:
    EffectRecorder(const StaticNames& statics, const Function& f)
        : statics_(statics)
    {
        for (const auto& p : f.params)
        {
            locals_.declare(p.name);
        }
    }

    LocalNames& locals() { return locals_; }

    BodyEffects take() { return std::move(effects_); }

    void write(std::string_view name, curlee::source::Span at)
    {
        if (statics_.contains(name) && !locals_.contains(name))
        {
            effects_.direct.insert(name);
            effects_.mentioned.insert(name);
            effects_.write_sites.emplace(name, at);
        }
    }

    void expr(const Expr& e)
    {
        const auto visit = [&](const Expr& sub)
        {
            note_call(sub);
            note_reference(sub);
        };
        curlee::parser::for_each_subexpr(e, visit);
    }

  private:
    const StaticNames& statics_;
    LocalNames locals_;
    BodyEffects effects_;

    void mention(std::string_view name)
    {
        if (statics_.contains(name) && !locals_.contains(name))
        {
            effects_.mentioned.insert(name);
        }
    }

    void note_call(const Expr& sub)
    {
        const auto* call = std::get_if<curlee::parser::CallExpr>(&sub.node);
        if (call == nullptr || call->callee == nullptr) // GCOVR_EXCL_BR_LINE: r10 inlined get_if; driven via verify programs with calls
        {
            return;
        }
        std::string_view callee;
        if (const auto* name =
                std::get_if<curlee::parser::NameExpr>(&call->callee->node))
        {
            callee = name->name;
        }
        else if (const auto* member =
                     std::get_if<curlee::parser::MemberExpr>(
                         &call->callee->node))
        {
            callee = member->member;
        }
        if (!callee.empty())
        {
            effects_.callees.insert(callee);
            effects_.call_sites.emplace_back(callee, sub.span);
        }
    }

    void note_reference(const Expr& sub)
    {
        if (const auto* ref =
                std::get_if<curlee::parser::RefArgExpr>(&sub.node))
        {
            ref->is_mut ? write(ref->name, sub.span) : mention(ref->name);
        }
        if (const auto* name =
                std::get_if<curlee::parser::NameExpr>(&sub.node))
        {
            mention(name->name);
        }
    }
};

} // namespace curlee::verification::detail
