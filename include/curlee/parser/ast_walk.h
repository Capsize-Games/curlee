// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/parser/ast.h>
#include <variant>

/**
 * @file ast_walk.h
 * @brief Visit an expression and every expression nested inside it.
 *
 * `subexprs_of` has one overload per AST node that owns sub-expressions;
 * every other node falls through to the empty template. A new expression
 * node that can contain another expression needs an overload here, or the
 * expressions inside it are not visited.
 */

namespace curlee::parser
{

template <class F> void for_each_subexpr(const Expr& e, F& visit);

template <class N, class F> void subexprs_of(const N&, F&) {} // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation, all variants walked in coverage_r10/r6)

template <class F> void subexprs_of(const UnaryExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    for_each_subexpr(*n.rhs, visit);
}

template <class F> void subexprs_of(const BinaryExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    for_each_subexpr(*n.lhs, visit);
    for_each_subexpr(*n.rhs, visit);
}

template <class F> void subexprs_of(const CallExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    for_each_subexpr(*n.callee, visit);
    for (const auto& arg : n.args)
    {
        for_each_subexpr(arg, visit);
    }
}

template <class F> void subexprs_of(const MemberExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    // A null base is invalid AST (the type checker reports "invalid member
    // access"); skipping it here keeps robustness probes diagnostic-only
    // instead of crashing the walk.
    if (n.base != nullptr)
    {
        for_each_subexpr(*n.base, visit);
    }
}

template <class F> void subexprs_of(const GroupExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    for_each_subexpr(*n.inner, visit);
}

template <class F> void subexprs_of(const PhysReadExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    // A null base is invalid AST (the type checker reports "missing Phys
    // base in read()"); skipping it here keeps robustness probes
    // diagnostic-only instead of crashing the walk.
    if (n.base != nullptr)
    {
        for_each_subexpr(*n.base, visit);
    }
}

template <class F> void subexprs_of(const PhysWriteExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    // Null sides are invalid AST; skipping them keeps robustness probes
    // diagnostic-only instead of crashing the walk.
    if (n.base != nullptr)
    {
        for_each_subexpr(*n.base, visit);
    }
    if (n.value != nullptr)
    {
        for_each_subexpr(*n.value, visit);
    }
}

template <class F> void subexprs_of(const PortIOExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    for_each_subexpr(*n.port, visit);
    if (n.value != nullptr)
    {
        for_each_subexpr(*n.value, visit);
    }
}

template <class F> void subexprs_of(const RuntimePhysReadExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    // A null address is invalid AST; skipping it keeps robustness probes
    // diagnostic-only instead of crashing the walk.
    if (n.addr != nullptr)
    {
        for_each_subexpr(*n.addr, visit);
    }
}

template <class F> void subexprs_of(const RuntimePhysWriteExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    // Null sides are invalid AST; skipping them keeps robustness probes
    // diagnostic-only instead of crashing the walk.
    if (n.addr != nullptr)
    {
        for_each_subexpr(*n.addr, visit);
    }
    if (n.value != nullptr)
    {
        for_each_subexpr(*n.value, visit);
    }
}

template <class F> void subexprs_of(const AddrOfExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    if (n.target != nullptr) // GCOVR_EXCL_BR_LINE: set (parse_addr_of_call)
    {
        for_each_subexpr(*n.target, visit);
    }
}

template <class F> void subexprs_of(const StructLiteralExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    for (const auto& field : n.fields)
    {
        if (field.value != nullptr) // GCOVR_EXCL_BR_LINE: set or rejected
        {
            for_each_subexpr(*field.value, visit);
        }
    }
}

template <class F> void subexprs_of(const IndexExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    // Null sides are invalid AST (the type checker reports "invalid
    // array index expression"); skipping them here keeps robustness
    // probes diagnostic-only instead of crashing the walk.
    if (n.base != nullptr)
    {
        for_each_subexpr(*n.base, visit);
    }
    if (n.index != nullptr)
    {
        for_each_subexpr(*n.index, visit);
    }
}

template <class F> void subexprs_of(const BoxNewExpr& n, F& visit)
{
    if (n.length != nullptr)
    {
        for_each_subexpr(*n.length, visit);
    }
    if (n.initial != nullptr)
    {
        for_each_subexpr(*n.initial, visit);
    }
}

template <class F> void subexprs_of(const ArrayLiteralExpr& n, F& visit) // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
{
    if (n.value != nullptr)
    {
        for_each_subexpr(*n.value, visit);
    }
    for (const auto& element : n.list_elements)
    {
        for_each_subexpr(element, visit);
    }
}

/** Call `visit(const Expr&)` for `e` and every expression inside it. */
template <class F> void for_each_subexpr(const Expr& e, F& visit)
{
    visit(e);
    std::visit([&](const auto& node) { subexprs_of(node, visit); }, e.node); // GCOVR_EXCL_LINE: r10 visit artifact (per-lambda instantiation)
}

} // namespace curlee::parser
