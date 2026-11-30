// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <curlee/parser/ast.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/verification/body_effects.h>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <utility>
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
using curlee::source::Span;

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

/// Records what the expressions of one function do to statics and to
/// physical memory (issue #341). `phys_handles` maps a `let`-bound name to
/// the `(address, width)` of the `phys<T>(literal)` handle it holds, so
/// `handle.write(v)` through the name resolves to a constant range; it is
/// owned by the body walker, which keeps it conservative on rebinding.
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

    void set_phys_handles(
        const std::unordered_map<std::string_view,
                                 std::pair<std::uint64_t, std::uint64_t>>*
            handles)
    {
        phys_handles_ = handles;
    }

    LocalNames& locals() { return locals_; }

    BodyEffects take() { return std::move(effects_); }

    void write(std::string_view name, Span at)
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
            note_phys_write(sub);
        };
        curlee::parser::for_each_subexpr(e, visit);
    }

    /// Records one physical write: a constant range when the address is a
    /// literal (or a `let`-bound `phys<T>(literal)` handle), otherwise an
    /// unknown write (fail closed). Reads need nothing: values stay opaque.
    void note_phys_write(const Expr& sub)
    {
        if (const auto* w =
                std::get_if<curlee::parser::PhysWriteExpr>(&sub.node))
        {
            note_typed_phys_write(*w, sub.span);
            return;
        }
        if (const auto* w =
                std::get_if<curlee::parser::RuntimePhysWriteExpr>(&sub.node))
        {
            note_runtime_phys_write(*w, sub.span);
        }
    }

  private:
    const StaticNames& statics_;
    LocalNames locals_;
    BodyEffects effects_;
    const std::unordered_map<std::string_view,
                             std::pair<std::uint64_t, std::uint64_t>>*
        phys_handles_ = nullptr;

    void record_phys_write(std::uint64_t addr, std::uint64_t width, Span at)
    {
        // Widths are 1/2/4/8, so only a top-of-space address can wrap.
        if (addr > std::numeric_limits<std::uint64_t>::max() - width)
        {
            effects_.phys_unknown_sites.push_back(at);
            return;
        }
        effects_.phys_writes.push_back(
            PhysWriteSite{.addr = addr, .width = width, .at = at});
    }

    void record_phys_unknown(Span at)
    {
        effects_.phys_unknown_sites.push_back(at);
    }

    /// `p.write(v)`: a `phys<T>(literal)` base is constant; a `let`-bound
    /// handle resolves through the walker's map; anything else is unknown.
    void note_typed_phys_write(const curlee::parser::PhysWriteExpr& w,
                               Span at)
    {
        if (w.base == nullptr)
        {
            record_phys_unknown(at);
            return;
        }
        if (const auto* phys =
                std::get_if<curlee::parser::PhysExpr>(&w.base->node))
        {
            const auto addr = parse_phys_address_lexeme(phys->lexeme);
            if (!addr.has_value())
            {
                record_phys_unknown(at);
                return;
            }
            record_phys_write(*addr, phys_element_width(phys->element_kind),
                              at);
            return;
        }
        if (const auto* name =
                std::get_if<curlee::parser::NameExpr>(&w.base->node))
        {
            if (phys_handles_ != nullptr)
            {
                if (const auto it = phys_handles_->find(name->name);
                    it != phys_handles_->end())
                {
                    record_phys_write(it->second.first, it->second.second,
                                      at);
                    return;
                }
            }
        }
        record_phys_unknown(at);
    }

    /// `phys_write_u8(addr, v)`: a literal address is constant, anything
    /// else (a runtime base, a cursor, arithmetic) is unknown.
    void note_runtime_phys_write(
        const curlee::parser::RuntimePhysWriteExpr& w,
        Span at)
    {
        if (w.addr == nullptr)
        {
            record_phys_unknown(at);
            return;
        }
        if (const auto* lit =
                std::get_if<curlee::parser::IntExpr>(&w.addr->node))
        {
            const auto addr = parse_phys_address_lexeme(lit->lexeme);
            if (!addr.has_value())
            {
                record_phys_unknown(at);
                return;
            }
            record_phys_write(*addr, runtime_phys_write_width(w.op), at);
            return;
        }
        record_phys_unknown(at);
    }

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
        if (call == nullptr || // GCOVR_EXCL_BR_LINE: defensive null-callee arm (same edge counted under both lines): the parser always sets a call callee and subexprs_of dereferences it unconditionally, so a null callee cannot survive a walk; non-call and call outcomes both driven
             call->callee == nullptr) // GCOVR_EXCL_BR_LINE: r10 inlined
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
