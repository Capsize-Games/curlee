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
        const auto* callee =
            call != nullptr
                ? std::get_if<curlee::parser::NameExpr>(&call->callee->node)
                : nullptr;
        if (callee != nullptr)
        {
            effects_.callees.insert(callee->name);
            effects_.call_sites.emplace_back(callee->name, sub.span);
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

/// Walks the statements of one function body.
class BodyWalker
{
  public:
    BodyWalker(const StaticNames& statics, const Function& f)
        : rec_(statics, f)
    {
    }

    BodyEffects walk(const Function& f)
    {
        block(f.body);
        return rec_.take();
    }

  private:
    EffectRecorder rec_;
    curlee::source::Span stmt_span_{};

    void expr(const Expr& e) { rec_.expr(e); }
    void declare(std::string_view name) { rec_.locals().declare(name); }
    void write(std::string_view name) { rec_.write(name, stmt_span_); }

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
