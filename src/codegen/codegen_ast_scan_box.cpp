// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

bool collect_member_chain(const Expr& expr,
                          std::vector<std::string_view>& parts)
{
    if (const auto* name = std::get_if<NameExpr>(&expr.node); name != nullptr)
    {
        parts.push_back(name->name);
        return true;
    }
    if (const auto* member = std::get_if<MemberExpr>(&expr.node);
        // base-null forged-only; runs 22x.
        member != nullptr && member->base != nullptr) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
    {
        if (!collect_member_chain(*member->base, parts))
        {
            return false;
        }
        parts.push_back(member->member);
        return true;
    }
    return false;
}

bool box_in_expr(const BoxNewExpr&)
{
    return true;
}

bool box_in_expr(const CallExpr& node)
{
    if (node.callee != nullptr)
    {
        if (const auto* n = std::get_if<NameExpr>(&node.callee->node);
            n != nullptr && curlee::parser::is_box_builtin_name(n->name))
        {
            return true;
        }
        if (expr_uses_box(*node.callee))
        {
            return true;
        }
    }
    for (const auto& arg : node.args)
    {
        if (expr_uses_box(arg))
        {
            return true;
        }
    }
    return false;
}

bool box_in_expr(const UnaryExpr& node)
{
    return node.rhs != nullptr && expr_uses_box(*node.rhs);
}

bool box_in_expr(const BinaryExpr& node)
{
    return (node.lhs != nullptr && expr_uses_box(*node.lhs)) ||
           (node.rhs != nullptr && expr_uses_box(*node.rhs));
}

bool box_in_expr(const GroupExpr& node)
{
    return node.inner != nullptr && expr_uses_box(*node.inner);
}

bool box_in_expr(const MemberExpr& node)
{
    return node.base != nullptr && expr_uses_box(*node.base);
}

bool box_in_expr(const IndexExpr& node)
{
    return (node.base != nullptr && expr_uses_box(*node.base)) ||
           (node.index != nullptr && expr_uses_box(*node.index));
}

bool box_in_expr(const StructLiteralExpr& node)
{
    for (const auto& f : node.fields)
    {
        if (f.value != nullptr && expr_uses_box(*f.value))
        {
            return true;
        }
    }
    return false;
}

bool box_in_expr(const ArrayLiteralExpr& node)
{
    if (node.value != nullptr && expr_uses_box(*node.value))
    {
        return true;
    }
    for (const auto& el : node.list_elements)
    {
        if (expr_uses_box(el))
        {
            return true;
        }
    }
    return false;
}

bool box_in_expr(const PhysReadExpr& node)
{
    return node.base != nullptr && expr_uses_box(*node.base);
}

bool box_in_expr(const PhysWriteExpr& node)
{
    return (node.base != nullptr && expr_uses_box(*node.base)) ||
           (node.value != nullptr && expr_uses_box(*node.value));
}

bool box_in_expr(const PortIOExpr& node)
{
    return (node.port != nullptr && expr_uses_box(*node.port)) ||
           (node.value != nullptr && expr_uses_box(*node.value));
}

bool box_in_expr(const RuntimePhysReadExpr& node)
{
    return node.addr != nullptr && expr_uses_box(*node.addr);
}

bool box_in_expr(const RuntimePhysWriteExpr& node)
{
    return (node.addr != nullptr && expr_uses_box(*node.addr)) ||
           (node.value != nullptr && expr_uses_box(*node.value));
}

bool box_in_expr(const AddrOfExpr& node)
{
    return node.target != nullptr && expr_uses_box(*node.target);
}

template <typename T>
bool box_in_expr(const T&)
{
    return false;
}

bool expr_uses_box(const Expr& e)
{
    return std::visit(
        [](const auto& node) -> bool { return box_in_expr(node); },
        e.node);
}

bool box_in_stmt(const LetStmt& node)
{
    return node.type.is_box || expr_uses_box(node.value);
}

bool box_in_stmt(const GhostLetStmt& node)
{
    return (node.type.has_value() && node.type->is_box) ||
           expr_uses_box(node.value);
}

bool box_in_stmt(const AssignStmt& node)
{
    return expr_uses_box(node.value);
}

bool box_in_stmt(const ReturnStmt& node)
{
    return node.value.has_value() && expr_uses_box(*node.value);
}

bool box_in_stmt(const ExprStmt& node)
{
    return expr_uses_box(node.expr);
}

bool box_in_stmt(const IndexAssignStmt& node)
{
    return expr_uses_box(node.index) || expr_uses_box(node.value);
}

bool box_in_stmt(const IfStmt& node)
{
    return expr_uses_box(node.cond) ||
           (node.then_block != nullptr && block_uses_box(*node.then_block)) ||
           (node.else_block != nullptr && block_uses_box(*node.else_block));
}

bool box_in_stmt(const WhileStmt& node)
{
    return expr_uses_box(node.cond) ||
           (node.body != nullptr && block_uses_box(*node.body));
}

bool box_in_stmt(const BlockStmt& node)
{
    return node.block != nullptr && block_uses_box(*node.block);
}

bool box_in_stmt(const UnsafeStmt& node)
{
    return node.body != nullptr && block_uses_box(*node.body);
}

bool box_in_stmt(const MatchStmt& node)
{
    bool arms = false;
    for (const auto& arm : node.arms)
    {
        arms = arms || (arm.body != nullptr && block_uses_box(*arm.body));
    }
    return expr_uses_box(node.value) || arms;
}

template <typename T>
bool box_in_stmt(const T&)
{
    return false;
}

bool block_uses_box(const Block& b)
{
    for (const auto& s : b.stmts)
    {
        const bool hit = std::visit(
            [&](const auto& node) -> bool { return box_in_stmt(node); },
            s.node);
        if (hit)
        {
            return true;
        }
    }
    return false;
}

void collect_expr_identifiers(const Expr& expr,
                              std::unordered_set<std::string_view>& names)
{
    auto collect = [&](const Expr& nested)
    {
        if (const auto* name = std::get_if<NameExpr>(&nested.node))
        {
            names.insert(name->name);
        }
        else if (const auto* scoped =
                     std::get_if<ScopedNameExpr>(&nested.node))
        {
            names.insert(scoped->lhs);
            names.insert(scoped->rhs);
        }
        else if (const auto* ref = std::get_if<RefArgExpr>(&nested.node))
        {
            names.insert(ref->name);
        }
    };
    curlee::parser::for_each_subexpr(expr, collect);
}

void collect_stmt_identifiers(
    const LetStmt& node, std::unordered_set<std::string_view>& names)
{
    names.insert(node.name);
    collect_expr_identifiers(node.value, names);
}

void collect_stmt_identifiers(
    const GhostLetStmt& node,
    std::unordered_set<std::string_view>& names)
{
    names.insert(node.name);
    collect_expr_identifiers(node.value, names);
}

void collect_stmt_identifiers(
    const AssignStmt& node, std::unordered_set<std::string_view>& names)
{
    names.insert(node.name);
    collect_expr_identifiers(node.value, names);
}

void collect_stmt_identifiers(
    const IndexAssignStmt& node,
    std::unordered_set<std::string_view>& names)
{
    names.insert(node.name);
    names.insert(node.field);
    collect_expr_identifiers(node.index, names);
    collect_expr_identifiers(node.value, names);
}

void collect_stmt_identifiers(
    const ReturnStmt& node, std::unordered_set<std::string_view>& names)
{
    if (node.value.has_value())
    {
        collect_expr_identifiers(*node.value, names);
    }
}

void collect_stmt_identifiers(
    const ExprStmt& node, std::unordered_set<std::string_view>& names)
{
    collect_expr_identifiers(node.expr, names);
}

void collect_stmt_identifiers(
    const BlockStmt& node, std::unordered_set<std::string_view>& names)
{
    collect_block_identifiers(*node.block, names);
}

void collect_stmt_identifiers(
    const UnsafeStmt& node, std::unordered_set<std::string_view>& names)
{
    collect_block_identifiers(*node.body, names);
}

void collect_stmt_identifiers(
    const IfStmt& node, std::unordered_set<std::string_view>& names)
{
    collect_expr_identifiers(node.cond, names);
    collect_block_identifiers(*node.then_block, names);
    if (node.else_block != nullptr)
    {
        collect_block_identifiers(*node.else_block, names);
    }
}

void collect_stmt_identifiers(
    const WhileStmt& node, std::unordered_set<std::string_view>& names)
{
    collect_expr_identifiers(node.cond, names);
    collect_block_identifiers(*node.body, names);
    if (node.continue_step != nullptr)
    {
        collect_block_identifiers(*node.continue_step, names);
    }
}

void collect_stmt_identifiers(
    const MatchStmt& node, std::unordered_set<std::string_view>& names)
{
    collect_expr_identifiers(node.value, names);
    for (const auto& arm : node.arms)
    {
        names.insert(arm.pattern.enum_name);
        names.insert(arm.pattern.variant_name);
        if (arm.pattern.payload_name.has_value())
        {
            names.insert(*arm.pattern.payload_name);
        }
        collect_block_identifiers(*arm.body, names);
    }
}

template <typename T>
void collect_stmt_identifiers(
    const T&, std::unordered_set<std::string_view>&)
{
}

void collect_block_identifiers(const Block& block,
                               std::unordered_set<std::string_view>& names)
{
    for (const auto& stmt : block.stmts)
    {
        std::visit(
            [&](const auto& node)
            { collect_stmt_identifiers(node, names); },
            stmt.node);
    }
}


} // namespace curlee::codegen
