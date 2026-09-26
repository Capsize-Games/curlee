// SPDX-License-Identifier: MIT
#include <curlee/parser/ast_walk.h>
#include <curlee/verification/body_effects.h>
#include <memory>
#include <string_view>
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

class BodyWalker
{
  public:
    BodyWalker(const StaticNames& statics, const Function& f)
        : statics_(statics)
    {
        scopes_.emplace_back();
        for (const auto& p : f.params)
        {
            scopes_.back().insert(p.name);
        }
    }

    BodyEffects walk(const Function& f)
    {
        block(f.body);
        return std::move(effects_);
    }

  private:
    const StaticNames& statics_;
    std::vector<StaticNames> scopes_;
    BodyEffects effects_;
    curlee::source::Span stmt_span_{};

    bool is_local(std::string_view name) const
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

    void mention(std::string_view name)
    {
        if (statics_.contains(name) && !is_local(name))
        {
            effects_.mentioned.insert(name);
        }
    }

    void write(std::string_view name, curlee::source::Span at)
    {
        if (statics_.contains(name) && !is_local(name))
        {
            effects_.direct.insert(name);
            effects_.mentioned.insert(name);
            effects_.write_sites.emplace(name, at);
        }
    }

    void declare(std::string_view name) { scopes_.back().insert(name); }

    void expr(const Expr& e)
    {
        const auto visit = [&](const Expr& sub)
        {
            if (const auto* call =
                    std::get_if<curlee::parser::CallExpr>(&sub.node))
            {
                if (const auto* callee = std::get_if<curlee::parser::NameExpr>(
                        &call->callee->node))
                {
                    effects_.callees.insert(callee->name);
                    effects_.call_sites.emplace_back(callee->name, sub.span);
                }
            }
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
        };
        curlee::parser::for_each_subexpr(e, visit);
    }

    void block(const Block& b)
    {
        scopes_.emplace_back();
        for (const auto& s : b.stmts)
        {
            stmt(s);
        }
        scopes_.pop_back();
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
    }

    void node_effects(const curlee::parser::GhostLetStmt& s)
    {
        expr(s.value);
        declare(s.name);
    }

    void node_effects(const curlee::parser::AssignStmt& s)
    {
        expr(s.value);
        write(s.name, stmt_span_);
    }

    void node_effects(const curlee::parser::IndexAssignStmt& s)
    {
        expr(s.index);
        expr(s.value);
        write(s.name, stmt_span_);
    }

    void node_effects(const curlee::parser::ReturnStmt& s)
    {
        if (s.value.has_value())
        {
            expr(*s.value);
        }
    }

    void node_effects(const curlee::parser::ExprStmt& s) { expr(s.expr); }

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
            scopes_.emplace_back();
            if (arm.pattern.payload_name.has_value())
            {
                declare(*arm.pattern.payload_name);
            }
            block_if(arm.body);
            scopes_.pop_back();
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
