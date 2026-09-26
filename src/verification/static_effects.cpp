// SPDX-License-Identifier: MIT
#include <curlee/parser/ast_walk.h>
#include <curlee/verification/contract_static_mentions.h>
#include <curlee/verification/static_effects.h>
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

/// What one function body does to statics and which functions it calls.
struct BodyEffects
{
    StaticNames direct;
    StaticNames callees;
    StaticNames mentioned;
    bool is_extern = false;
};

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

    void write(std::string_view name)
    {
        if (statics_.contains(name) && !is_local(name))
        {
            effects_.direct.insert(name);
            effects_.mentioned.insert(name);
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
                }
            }
            if (const auto* ref =
                    std::get_if<curlee::parser::RefArgExpr>(&sub.node))
            {
                ref->is_mut ? write(ref->name) : mention(ref->name);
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

StaticNames static_names(const curlee::parser::Program& program,
                         bool only_extern)
{
    StaticNames names;
    for (const auto& s : program.statics)
    {
        if (!s.is_const && (!only_extern || s.is_extern))
        {
            names.insert(s.name);
        }
    }
    return names;
}

/// Adds what every callee of a function has to that function's own set;
/// true if anything was new.
bool absorb_callees(const BodyEffects& body,
                    std::unordered_map<std::string_view, StaticNames>& sets,
                    StaticNames& mine)
{
    bool changed = false;
    for (const auto callee : body.callees)
    {
        const auto it = sets.find(callee);
        if (it == sets.end() || &it->second == &mine)
        {
            continue;
        }
        for (const auto name : it->second)
        {
            changed = mine.insert(name).second || changed;
        }
    }
    return changed;
}

/// Follows the call graph until no function's set grows.
void close_over_calls(
    const std::unordered_map<std::string_view, BodyEffects>& bodies,
    std::unordered_map<std::string_view, StaticNames>& sets)
{
    bool changed = true;
    while (changed)
    {
        changed = false;
        for (const auto& [name, body] : bodies)
        {
            changed = absorb_callees(body, sets, sets[name]) || changed;
        }
    }
}

} // namespace

const StaticNames& StaticEffects::writes_of(std::string_view callee) const
{
    static const StaticNames none;
    const auto it = writes.find(callee);
    return it == writes.end() ? none : it->second;
}

const StaticNames& StaticEffects::touches_of(std::string_view callee) const
{
    static const StaticNames none;
    const auto it = touches.find(callee);
    return it == touches.end() ? none : it->second;
}

StaticEffects compute_static_effects(const curlee::parser::Program& program)
{
    const StaticNames statics = static_names(program, false);
    const StaticNames externs = static_names(program, true);
    StaticEffects out;
    std::unordered_map<std::string_view, BodyEffects> bodies;
    std::unordered_map<std::string_view, StaticNames> contracts;
    for (const auto& f : program.functions)
    {
        auto body = BodyWalker(statics, f).walk(f);
        body.is_extern = f.is_extern;
        out.writes[f.name] = f.is_extern ? externs : body.direct;
        contracts[f.name] = contract_static_mentions(f, statics);
        bodies.emplace(f.name, std::move(body));
    }
    close_over_calls(bodies, out.writes);
    for (const auto& [name, body] : bodies)
    {
        StaticNames& mine = out.touches[name];
        if (body.is_extern)
        {
            continue;
        }
        mine = body.mentioned;
        mine.insert(contracts[name].begin(), contracts[name].end());
        mine.insert(out.writes[name].begin(), out.writes[name].end());
        for (const auto callee : body.callees)
        {
            const auto it = contracts.find(callee);
            if (it != contracts.end())
            {
                mine.insert(it->second.begin(), it->second.end());
            }
        }
    }
    close_over_calls(bodies, out.touches);
    return out;
}

} // namespace curlee::verification
