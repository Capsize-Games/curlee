// SPDX-License-Identifier: MIT
#include <curlee/types/type.h>
#include <curlee/verification/ghost_unfold.h>
#include <curlee/verification/total_expr_pred.h>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace curlee::verification
{
namespace
{

using curlee::parser::Expr;
using curlee::parser::Function;
using curlee::parser::Pred;
using curlee::parser::Program;
using curlee::types::TypeKind;

using Names = NameSet;

bool scalar_type(const curlee::parser::TypeName& type)
{
    if (type.is_array() || type.is_ref)
    {
        return false;
    }
    const auto core = curlee::types::core_type_from_name(type.name);
    return core.has_value() &&
           (core->kind == TypeKind::Int || core->kind == TypeKind::Bool ||
            curlee::types::is_phys_element_kind(core->kind));
}

const Expr* single_return_value(const Function& f)
{
    if (f.body.stmts.size() != 1)
    {
        return nullptr;
    }
    const auto* ret =
        std::get_if<curlee::parser::ReturnStmt>(&f.body.stmts[0].node);
    return ret != nullptr && ret->value.has_value() ? &*ret->value : nullptr;
}

bool has_scalar_signature(const Function& f)
{
    if (!f.return_type.has_value() || !scalar_type(*f.return_type))
    {
        return false;
    }
    for (const auto& p : f.params)
    {
        if (!scalar_type(p.type) || p.refinement.has_value())
        {
            return false;
        }
    }
    return true;
}

bool qualifies(const Function& f)
{
    return f.is_ghost && !f.is_extern && f.requires_clauses.empty() &&
           f.ghost_lets.empty() && has_scalar_signature(f) &&
           single_return_value(f) != nullptr;
}

void collect_callees(const Pred& pred, Names& out);

void collect_callees_of(const std::vector<Pred>& args, Names& out)
{
    for (const auto& arg : args)
    {
        collect_callees(arg, out);
    }
}

void collect_callees(const Pred& pred, Names& out)
{
    if (const auto* call = std::get_if<curlee::parser::PredCall>(&pred.node))
    {
        out.insert(call->callee);
        collect_callees_of(call->args, out);
    }
    else if (const auto* u =
                 std::get_if<curlee::parser::PredUnary>(&pred.node))
    {
        collect_callees(*u->rhs, out);
    }
    else if (const auto* b =
                 std::get_if<curlee::parser::PredBinary>(&pred.node))
    {
        collect_callees(*b->lhs, out);
        collect_callees(*b->rhs, out);
    }
    else if (const auto* g =
                 std::get_if<curlee::parser::PredGroup>(&pred.node))
    {
        collect_callees(*g->inner, out);
    }
}

using Bodies = std::unordered_map<std::string_view, Pred>;

bool reaches(std::string_view from, std::string_view target,
             const std::unordered_map<std::string_view, Names>& calls,
             Names& seen)
{
    const auto it = calls.find(from);
    if (it == calls.end())
    {
        return false;
    }
    for (const auto callee : it->second)
    {
        if (callee == target)
        {
            return true;
        }
        if (seen.insert(callee).second && reaches(callee, target, calls, seen))
        {
            return true;
        }
    }
    return false;
}

Names ghost_function_names(const Program& program)
{
    Names names;
    for (const auto& f : program.functions)
    {
        if (f.is_ghost)
        {
            names.insert(f.name);
        }
    }
    return names;
}

} // namespace

GhostBodyTable unfoldable_ghost_bodies(const Program& program)
{
    const Names ghosts = ghost_function_names(program);
    Bodies bodies;
    std::unordered_map<std::string_view, Names> calls;
    for (const auto& f : program.functions)
    {
        if (!qualifies(f))
        {
            continue;
        }
        Names params;
        for (const auto& p : f.params)
        {
            params.insert(p.name);
        }
        auto body =
            total_expr_to_pred(*single_return_value(f), params, ghosts);
        if (body.has_value())
        {
            collect_callees(*body, calls[f.name]);
            bodies.emplace(f.name, std::move(*body));
        }
    }
    GhostBodyTable table;
    for (auto& [name, body] : bodies)
    {
        Names seen;
        if (!reaches(name, name, calls, seen))
        {
            table.emplace(name, std::make_shared<const Pred>(std::move(body)));
        }
    }
    return table;
}

} // namespace curlee::verification
