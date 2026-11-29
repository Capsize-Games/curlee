// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

// The x86 port I/O helpers are emitted into the prologue only when the
// program actually uses port I/O, keeping unrelated golden output
// byte-identical. These walkers detect that usage before the prologue
// is written.
bool expr_uses_port_io(const Expr& e);
bool stmt_uses_port_io(const Stmt& s);
bool block_uses_port_io(const curlee::parser::Block& b)
{
    for (const auto& stmt : b.stmts)
    {
        if (stmt_uses_port_io(stmt))
        {
            return true;
        }
    }
    return false;
}

bool stmt_node_uses_port_io(const LetStmt& node)
{
    return expr_uses_port_io(node.value);
}

bool stmt_node_uses_port_io(const curlee::parser::GhostLetStmt& node)
{
    return expr_uses_port_io(node.value);
}

bool stmt_node_uses_port_io(const IndexAssignStmt& node)
{
    // verifier
    return expr_uses_port_io(node.index) || // GCOVR_EXCL_BR_LINE: u/s
           expr_uses_port_io(node.value); // GCOVR_EXCL_BR_LINE: u/s
}

bool stmt_node_uses_port_io(const ReturnStmt& node)
{
    return node.value.has_value() && expr_uses_port_io(*node.value);
}

bool stmt_node_uses_port_io(const ExprStmt& node)
{
    return expr_uses_port_io(node.expr);
}

bool stmt_node_uses_port_io(const curlee::parser::BlockStmt& node)
{
    // parser-built
    return node.block != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
           block_uses_port_io(*node.block); // GCOVR_EXCL_BR_LINE: u/s
}

bool stmt_node_uses_port_io(const curlee::parser::UnsafeStmt& node)
{
    // parser-built
    return node.body != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
           block_uses_port_io(*node.body); // GCOVR_EXCL_BR_LINE: u/s
}

bool stmt_node_uses_port_io(const IfStmt& node)
{
    if (expr_uses_port_io(node.cond))
    {
        return true;
    }
    // parser
    if (node.then_block != nullptr && // GCOVR_EXCL_BR_LINE: u/s
        block_uses_port_io(*node.then_block)) // GCOVR_EXCL_BR_LINE: u/s
    {
        return true;
    }
    return node.else_block != nullptr && block_uses_port_io(*node.else_block);
}

bool stmt_node_uses_port_io(const WhileStmt& node)
{
    if (expr_uses_port_io(node.cond))
    {
        return true;
    }
    // parser-built
    return node.body != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
           block_uses_port_io(*node.body); // GCOVR_EXCL_BR_LINE: u/s
}

bool stmt_node_uses_port_io(const curlee::parser::MatchStmt& node)
{
    if (expr_uses_port_io(node.value))
    {
        return true;
    }
    for (const auto& arm : node.arms)
    {
        if (arm.body != nullptr && block_uses_port_io(*arm.body))
        {
            return true;
        }
    }
    return false;
}

template <typename T>
bool stmt_node_uses_port_io(const T&)
{
    return false;
}

bool stmt_uses_port_io(const Stmt& s)
{
    return std::visit(
        [](const auto& node) -> bool { return stmt_node_uses_port_io(node); },
        s.node);
}

bool expr_node_uses_port_io(const PortIOExpr&)
{
    return true;
}

bool expr_node_uses_port_io(const curlee::parser::UnaryExpr& node)
{
    // parser-built
    return node.rhs != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
           expr_uses_port_io(*node.rhs); // GCOVR_EXCL_BR_LINE: u/s
}

bool expr_node_uses_port_io(const curlee::parser::BinaryExpr& node)
{
    // parser-built
    return (node.lhs != nullptr &&
            expr_uses_port_io(*node.lhs)) || // GCOVR_EXCL_BR_LINE: u/s
           // parser-built
           (node.rhs != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            expr_uses_port_io(*node.rhs)); // GCOVR_EXCL_BR_LINE: u/s
}

bool expr_node_uses_port_io(const CallExpr& node)
{
    // parser-built
    if (node.callee != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        expr_uses_port_io(*node.callee)) // GCOVR_EXCL_BR_LINE: u/s
    {
        return true;
    }
    for (const auto& arg : node.args)
    {
        if (expr_uses_port_io(arg))
        {
            return true;
        }
    }
    return false;
}

bool expr_node_uses_port_io(const MemberExpr& node)
{
    // verifier-dom
    return node.base != nullptr &&
           expr_uses_port_io(*node.base); // GCOVR_EXCL_BR_LINE: u/s
}

bool expr_node_uses_port_io(const IndexExpr& node)
{
    // verifier-dom
    return node.index != nullptr &&
           expr_uses_port_io(*node.index); // GCOVR_EXCL_BR_LINE: u/s
}

bool expr_node_uses_port_io(const ArrayLiteralExpr& node)
{
    if (node.value != nullptr && expr_uses_port_io(*node.value))
    {
        return true;
    }
    return std::any_of(
        node.list_elements.begin(), node.list_elements.end(),
        [&](const Expr& el) { return expr_uses_port_io(el); });
}

bool expr_node_uses_port_io(const AddrOfExpr& node)
{
    // `addr_of(arr)` (issue #286) is not itself port I/O, but its
    // target is a general expression position; scan it so the
    // prologue helpers are still emitted if the target nests port
    // I/O (defense in depth — the type checker requires a plain
    // array binding name).
    // checker-dom
    return node.target != nullptr &&
           expr_uses_port_io(*node.target); // GCOVR_EXCL_BR_LINE: u/s
}

bool expr_node_uses_port_io(const curlee::parser::GroupExpr& node)
{
    // parser-built
    return node.inner != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
           expr_uses_port_io(*node.inner); // GCOVR_EXCL_BR_LINE: u/s
}

bool expr_node_uses_port_io(const curlee::parser::StructLiteralExpr& node)
{
    for (const auto& f : node.fields)
    {
        // parser-built
        if (f.value != nullptr && // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            expr_uses_port_io(*f.value)) // GCOVR_EXCL_BR_LINE: u/s
        {
            return true;
        }
    }
    return false;
}

bool expr_node_uses_port_io(const curlee::parser::PhysReadExpr& node)
{
    // checker-dom
    return node.base != nullptr &&
           expr_uses_port_io(*node.base); // GCOVR_EXCL_BR_LINE: u/s
}

bool expr_node_uses_port_io(const curlee::parser::PhysWriteExpr& node)
{
    // parser-dom
    return (node.base != nullptr &&
            expr_uses_port_io(*node.base)) || // GCOVR_EXCL_BR_LINE: u/s
           // present; 44x
           (node.value != nullptr &&
            expr_uses_port_io(*node.value)); // GCOVR_EXCL_BR_LINE: u/s
}

bool expr_node_uses_port_io(const RuntimePhysReadExpr& node)
{
    // A runtime phys read is not itself port I/O, but its address
    // expression is general (issue #279) and could nest port I/O;
    // scan it so the prologue helpers are still emitted.
    return node.addr != nullptr && expr_uses_port_io(*node.addr);
}

bool expr_node_uses_port_io(const RuntimePhysWriteExpr& node)
{
    // A runtime phys write is not itself port I/O, but its address
    // and value expressions are general (issue #285) and could nest
    // port I/O; scan them so the prologue helpers are still emitted.
    // present; 52x
    return (node.addr != nullptr &&
            expr_uses_port_io(*node.addr)) || // GCOVR_EXCL_BR_LINE: u/s
           // present; 52x
           (node.value != nullptr &&
            expr_uses_port_io(*node.value)); // GCOVR_EXCL_BR_LINE: u/s
}

template <typename T>
bool expr_node_uses_port_io(const T&)
{
    return false;
}

bool expr_uses_port_io(const Expr& e)
{
    return std::visit(
        [](const auto& node) -> bool { return expr_node_uses_port_io(node); },
        e.node);
}

bool program_uses_port_io(const curlee::parser::Program& program)
{
    for (const auto& f : program.functions)
    {
        if (block_uses_port_io(f.body))
        {
            return true;
        }
        for (const auto& g : f.ghost_lets)
        {
            if (expr_uses_port_io(g.value)) // GCOVR_EXCL_BR_LINE: u/s
            {
                return true;
            }
        }
    }
    return false;
}

bool program_uses_slice_params(const curlee::parser::Program& program)
{
    for (const auto& function : program.functions)
    {
        for (const auto& param : function.params)
        {
            if (param.type.is_slice)
            {
                return true;
            }
        }
    }
    return false;
}


} // namespace curlee::codegen
