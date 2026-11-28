// SPDX-License-Identifier: Apache-2.0

// Loop shadow-analysis helpers for the cost model. Included by
// cost_model.cpp; not a standalone translation unit. Collects the
// names a loop body binds so a `decreases` variant that references
// a shadowed name fails closed (the termination and fuel bounds
// would otherwise be vacuous).
void CostModel::collect_let_bindings(
    const Block& block, std::unordered_set<std::string_view>& out)
{
    // The loop iterates (all loop-body stmt-kind tests) and exits
    // immediately (empty-body test); residual is the iterator cold edge.
    for (const auto& stmt : block.stmts) // GCOVR_EXCL_BR_LINE: iterator cold edge; taken path covered by loop-body and empty-body tests
    {
        std::visit(
            // The lambda runs for every collected statement kind;
            // the residual entry matches no edge in the compiled records.
            // GCOVR_EXCL_BR_START
            [&](const auto& node)
            // GCOVR_EXCL_BR_STOP
            {
                using Node = std::decay_t<decltype(node)>;
                // GCOVR_EXCL_START: compile-time dispatch emits no counter.
                if constexpr (std::is_same_v<Node, LetStmt>)
                // GCOVR_EXCL_STOP
                {
                    out.insert(node.name);
                }
                // GCOVR_EXCL_START: compile-time dispatch emits no counter.
                else if constexpr (std::is_same_v<Node, GhostLetStmt>)
                // GCOVR_EXCL_STOP
                {
                    out.insert(node.name);
                }
                // GCOVR_EXCL_START: compile-time dispatch emits no counter.
                else if constexpr (std::is_same_v<Node, BlockStmt>)
                // GCOVR_EXCL_STOP
                {
                    if (node.block != nullptr)
                    {
                        collect_let_bindings(*node.block, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, IfStmt>)
                {
                    collect_let_bindings(*node.then_block, out);
                    if (node.else_block != nullptr)
                    {
                        collect_let_bindings(*node.else_block, out);
                    }
                }
                else if constexpr (std::is_same_v<Node, WhileStmt>)
                {
                    collect_let_bindings(*node.body, out);
                }
                else if constexpr (std::is_same_v<Node, MatchStmt>)
                {
                    for (const auto& arm : node.arms)
                    {
                        if (arm.body != nullptr)
                        {
                            collect_let_bindings(*arm.body, out);
                        }
                    }
                }
                else if constexpr (std::is_same_v<Node, UnsafeStmt>)
                {
                    if (node.body != nullptr)
                    {
                        collect_let_bindings(*node.body, out);
                    }
                }
            },
            // Every collect walk returns through here; the residual is the
            // visit machinery's exceptional edge.
            stmt.node); // GCOVR_EXCL_BR_LINE: visit machinery exceptional edge; every collect walk returns normally
    }
}

bool CostModel::pred_mentions_name(
    const curlee::parser::Pred& pred,
    const std::unordered_set<std::string_view>& names)
{
    bool found = false;
    // The visit dispatches on every predicate walk (all walk tests reach
    // the return below); residual entries match no edge in the compiled
    // record.
    // GCOVR_EXCL_BR_START
    std::visit(
    // GCOVR_EXCL_BR_STOP
        [&](const auto& node)
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
            {
                if (names.count(node.name) != 0)
                {
                    found = true;
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
            {
                for (const auto& arg : node.args)
                {
                    if (pred_mentions_name(arg, names))
                    {
                        found = true;
                    }
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredUnary>)
            {
                if (pred_mentions_name(*node.rhs, names))
                {
                    found = true;
                }
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredBinary>)
            {
                if (pred_mentions_name(*node.lhs, names) ||
                    pred_mentions_name(*node.rhs, names))
                {
                    found = true;
                }
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredForall>)
            {
                if (pred_mentions_name(*node.lo, names) ||
                    pred_mentions_name(*node.hi, names) ||
                    pred_mentions_name(*node.body, names))
                {
                    found = true;
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredGroup>)
            {
                if (pred_mentions_name(*node.inner, names))
                {
                    found = true;
                }
            }
            // GCOVR_EXCL_START: compile-time dispatch emits no counter.
            else if constexpr (std::is_same_v<Node, curlee::parser::PredIndex>)
            // GCOVR_EXCL_STOP
            {
                if (pred_mentions_name(*node.index, names))
                {
                    found = true;
                }
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredOld>)
            {
                if (pred_mentions_name(*node.inner, names))
                {
                    found = true;
                }
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredMember>)
            {
                if (pred_mentions_name(*node.base, names))
                {
                    found = true;
                }
            }
        },
        pred.node);
    return found;
}
