// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/parser/ast.h>
#include <variant>

namespace curlee::codegen::codegen_detail
{
using curlee::parser::BlockStmt;
using curlee::parser::IfStmt;
using curlee::parser::MatchStmt;
using curlee::parser::ReturnStmt;
using curlee::parser::Stmt;
using curlee::parser::UnsafeStmt;

inline bool stmt_terminates_in_return(const Stmt& stmt);

// True if control cannot reach the end of the block: the final statement
// terminates in a return (or an if/else/match where every path returns).
// Earlier statements are sequential and fall through to the last one, so
// only the final statement matters for deciding whether a trailing fallback
// return is dead code. This mirrors the reachability the verifier proves.
inline bool body_terminates_in_return(const curlee::parser::Block& block)
{
    if (block.stmts.empty())
    {
        return false;
    }
    return stmt_terminates_in_return(block.stmts.back());
}

inline bool stmt_terminates_in_return(const Stmt& stmt)
{
    if (const auto* ret = std::get_if<ReturnStmt>(&stmt.node))
    {
        (void)ret;
        return true;
    }
    if (const auto* ifs = std::get_if<IfStmt>(&stmt.node))
    {
        if (ifs->else_block == nullptr)
        {
            return false;
        }
        return body_terminates_in_return(
            *ifs->then_block
        ) && // GCOVR_EXCL_BR_LINE
            body_terminates_in_return(
                *ifs->else_block
            ); // GCOVR_EXCL_BR_LINE
    }
    if (const auto* match = std::get_if<MatchStmt>(&stmt.node))
    {
        if (match->arms.empty())
        {
            return false;
        }
        for (const auto& arm : match->arms)
        {
            if (arm.body == nullptr || !body_terminates_in_return(*arm.body))
            {
                return false;
            }
        }
        return true;
    }
    if (const auto* block = std::get_if<BlockStmt>(&stmt.node))
    {
        return body_terminates_in_return(*block->block);
    }
    if (const auto* uns = std::get_if<UnsafeStmt>(&stmt.node))
    {
        return body_terminates_in_return(*uns->body);
    }
    return false;
}

} // namespace curlee::codegen::codegen_detail
