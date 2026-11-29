// SPDX-License-Identifier: Apache-2.0
#include "effect_recorder.h"

#include <cstdint>
#include <curlee/verification/body_effects.h>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace curlee::verification
{
namespace
{

using curlee::parser::Block;
using curlee::parser::Expr;
using curlee::parser::Function;
using curlee::parser::Stmt;
using detail::EffectRecorder;

/// Walks the statements of one function body.
class BodyWalker
{
  public:
    BodyWalker(const StaticNames& statics, const Function& f)
        : rec_(statics, f)
    {
        rec_.set_phys_handles(&phys_handles_);
    }

    BodyEffects walk(const Function& f)
    {
        block(f.body);
        return rec_.take();
    }

  private:
    EffectRecorder rec_;
    curlee::source::Span stmt_span_{};
    // `let`-bound `phys<T>(literal)` handles by name: (address, width).
    // Rebinding or `&mut` borrowing the name drops the entry, so later
    // `name.write(v)` resolves to a constant range only while the binding
    // provably still holds the literal handle.
    std::unordered_map<std::string_view, std::pair<std::uint64_t,
         std::uint64_t>> phys_handles_;

    void expr(const Expr& e) { rec_.expr(e); }
    void declare(std::string_view name)
    {
        phys_handles_.erase(name);
        rec_.locals().declare(name);
    }
    void write(std::string_view name)
    {
        phys_handles_.erase(name);
        rec_.write(name, stmt_span_);
    }

    void block(const Block& b)
    {
        rec_.locals().open();
        for (const auto& s : b.stmts)
        {
            stmt(s);
        }
        rec_.locals().close();
    }

    void block_if(const std::unique_ptr<Block>& b)
    {
        if (b != nullptr)
        {
            block(*b);
        }
    }

    void stmt(const Stmt& s)
    {
        stmt_span_ = s.span;
        std::visit([&](const auto& node) { node_effects(node); }, s.node);
    }

    void node_effects(const curlee::parser::LetStmt& s)
    {
        expr(s.value);
        declare(s.name);
        note_phys_handle(s.name, s.value);
    }

    void node_effects(const curlee::parser::GhostLetStmt& s)
    {
        expr(s.value);
        declare(s.name);
    }

    void node_effects(const curlee::parser::AssignStmt& s)
    {
        expr(s.value);
        write(s.name);
    }

    void node_effects(const curlee::parser::IndexAssignStmt& s)
    {
        expr(s.index);
        expr(s.value);
        write(s.name);
    }

    void node_effects(const curlee::parser::ReturnStmt& s)
    {
        if (s.value.has_value())
        {
            expr(*s.value);
        }
    }

    void node_effects(const curlee::parser::ExprStmt& s) { expr(s.expr); }

    // `let p = phys<T>(literal)`: remember the handle so `p.write(v)`
    // resolves to a constant range. Anything else leaves the (already
    // erased) map alone: later writes through the name stay unknown.
    void note_phys_handle(std::string_view name, const Expr& value)
    {
        const auto* phys = std::get_if<curlee::parser::PhysExpr>(&value.node);
        if (phys == nullptr)
        {
            return;
        }
        const auto addr = parse_phys_address_lexeme(phys->lexeme);
        if (!addr.has_value())
        {
            return;
        }
        phys_handles_.
            emplace(name,
             std::make_pair(*addr, phys_element_width(phys->element_kind)));
    }

    void node_effects(const curlee::parser::BlockStmt& s)
    {
        block_if(s.block);
    }

    void node_effects(const curlee::parser::UnsafeStmt& s)
    {
        block_if(s.body);
    }

    void node_effects(const curlee::parser::IfStmt& s)
    {
        expr(s.cond);
        block_if(s.then_block);
        block_if(s.else_block);
    }

    void node_effects(const curlee::parser::WhileStmt& s)
    {
        expr(s.cond);
        block_if(s.body);
        block_if(s.continue_step);
    }

    void node_effects(const curlee::parser::MatchStmt& s)
    {
        expr(s.value);
        for (const auto& arm : s.arms)
        {
            rec_.locals().open();
            if (arm.pattern.payload_name.has_value())
            {
                declare(*arm.pattern.payload_name);
            }
            block_if(arm.body);
            rec_.locals().close();
        }
    }

    void node_effects(const curlee::parser::BreakStmt&) {}
    void node_effects(const curlee::parser::ContinueStmt&) {}
};

} // namespace

BodyEffects walk_body_effects(const StaticNames& statics,
                              const curlee::parser::Function& f)
{
    BodyEffects effects = BodyWalker(statics, f).walk(f);
    effects.is_extern = f.is_extern;
    return effects;
}

} // namespace curlee::verification
