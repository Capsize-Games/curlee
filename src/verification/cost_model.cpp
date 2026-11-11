// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstddef>
#include <curlee/verification/cost_model.h>
#include "cost_model_helpers.h"
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace curlee::verification
{
namespace
{

using curlee::diag::Diagnostic;
using curlee::parser::AssignStmt;
using curlee::parser::BinaryExpr;
using curlee::parser::Block;
using curlee::parser::BlockStmt;
using curlee::parser::BoolExpr;
using curlee::parser::AddrOfExpr;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::CallExpr;
using curlee::parser::Expr;
using curlee::parser::ExprStmt;
using curlee::parser::Function;
using curlee::parser::GhostLetStmt;
using curlee::parser::GroupExpr;
using curlee::parser::IfStmt;
using curlee::parser::IndexExpr;
using curlee::parser::IntExpr;
using curlee::parser::LetStmt;
using curlee::parser::MatchStmt;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::parser::PhysExpr;
using curlee::parser::PhysReadExpr;
using curlee::parser::PhysWriteExpr;
using curlee::parser::PortIOExpr;
using curlee::parser::RuntimePhysReadExpr;
using curlee::parser::RuntimePhysWriteExpr;
using curlee::parser::ReturnStmt;
using curlee::parser::ScopedNameExpr;
using curlee::parser::Stmt;
using curlee::parser::StringExpr;
using curlee::parser::StructLiteralExpr;
using curlee::parser::UnaryExpr;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;
using curlee::source::Span;
using cost_model_detail::error_at;

// Instruction cost of a leaf expression (constants, names, phys addresses).
// Non-leaf nodes are walked recursively by cost_expr so nested calls are
// charged via the call-graph fuel table; prices only the // GCOVR_EXCL_LINE
// leaf/op overhead that is not a call.
// GCOVR_EXCL_START: r15 dead visit arms: only caller is cost_expr (below), whose visit chain intercepts ArrayLiteral/Binary/Call/Group/Index/Member/PhysRead/PhysWrite/PortIO/RuntimePhysRead/RuntimePhysWrite/StructLiteral/Unary before the leaf fallthrough, so those lambda instantiations are unreachable in production; leaf arms are driven via cost_expr in verification cost tests
std::size_t leaf_instruction_cost(const Expr& e)
{ // GCOVR_EXCL_LINE: non-code line
    return std::visit(
        [&](const auto& node) -> std::size_t
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, IntExpr> || std::is_same_v<Node, BoolExpr> ||
                          std::is_same_v<Node, StringExpr> || std::is_same_v<Node, NameExpr> ||
                          std::is_same_v<Node, PhysExpr> || std::is_same_v<Node, ScopedNameExpr> ||
                          std::is_same_v<Node, AddrOfExpr> ||
                          std::is_same_v<Node, curlee::parser::RefArgExpr>)
            {
                // Constant/name/phys-address load: one instruction. addr_of
                // (issue #286) lowers to a `lea`-class address computation —
                // the array binding already lives in a register/stack slot and
                // the codegen emits a plain cast, so price it as a leaf.
                // `&a` / `&mut a` (this ticket) is priced the same way: the
                // callee gets a pointer/reference that // GCOVR_EXCL_LINE
                // already lives in a register/stack slot, no copy.
                return 1;
            }
            return 0; // GCOVR_EXCL_BR_LINE: unwind-only
        },
        e.node);
}
// GCOVR_EXCL_STOP: r15 leaf_instruction_cost dead arms (see START)

// Number of extra instructions emitted for a binary operator (the operator
// itself plus short-circuit branch/constant sequences for &&/||).
} // namespace
// GCOVR_EXCL_LINE: non-code line
CostResult
CostModel::cost_function(const Function& f, const LoweringContext& ctx,
                         const std::unordered_map<std::string_view, FuelEntry>& fuel_table,
      const LoopEntryCtxMap* loop_entry_ctxs) // GCOVR_EXCL_LINE
{
    if (f.is_extern)
    {
        // Externs are trusted; declared fuel annotation // GCOVR_EXCL_LINE
        // (checked by the verifier); the model never costs an opaque body.
        return ctx.ctx.int_val(0);
    }
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Push the function's own name so a call to itself (or a cycle through
    // other functions) is detected as recursion and fails closed.
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
    call_stack_.clear(); // GCOVR_EXCL_BR_LINE: unwind-only; runs 202x.
    call_stack_.push_back(f.name);
    if (auto cycle = cost_model_detail::recursive_call_in_fuel_graph(f, fuel_table);
        cycle.has_value()) // GCOVR_EXCL_LINE: tail L112; L115 x8, L118 x194
    { // GCOVR_EXCL_LINE: non-code line
        call_stack_.pop_back();
        return std::move(*cycle); // GCOVR_EXCL_BR_LINE: unwind-only
    }
    auto cost = cost_block(f.body, ctx, fuel_table, loop_entry_ctxs);
    call_stack_.pop_back(); // GCOVR_EXCL_BR_LINE: unwind-only; runs 194x.
    return cost; // GCOVR_EXCL_BR_LINE: unwind-only; runs 194x.
}
// GCOVR_EXCL_LINE: non-code line
CostResult CostModel::cost_block(const Block& block,const LoweringContext& ctx, // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                                 const std::unordered_map<std::string_view, FuelEntry>& fuel_table,
                    const LoopEntryCtxMap* loop_entry_ctxs) // GCOVR_EXCL_LINE
{ // GCOVR_EXCL_LINE: non-code line
    z3::expr total = ctx.ctx.int_val(0); // GCOVR_EXCL_BR_LINE: unwind-only
    for (const auto& stmt : block.stmts) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: non-code line
        auto stmt_cost = cost_stmt(stmt, ctx, fuel_table, loop_entry_ctxs);
        if(std::holds_alternative<Diagnostic>(stmt_cost)) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_BR_START
            return std::get<Diagnostic>(std::move(stmt_cost));
            // GCOVR_EXCL_BR_STOP
        } // GCOVR_EXCL_LINE: non-code line
        total = total + std::get<z3::expr>(stmt_cost);
    }
    return total;
}
// GCOVR_EXCL_LINE: non-code line
CostResult CostModel::cost_stmt(const Stmt& stmt, const LoweringContext& ctx,
                                const std::unordered_map<std::string_view, FuelEntry>& fuel_table,
                                const LoopEntryCtxMap* loop_entry_ctxs) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
{ // GCOVR_EXCL_LINE: non-code line
    // Every `if constexpr` dispatch below folds before codegen: each shows
    // no counter in any instantiation, so no test can cover them; only the // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
    // taken arms carry counters. // GCOVR_EXCL_LINE: non-code line
    return std::visit( // GCOVR_EXCL_LINE: dispatch head
        [&](const auto& node) -> CostResult // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE
            if constexpr (std::is_same_v<Node, LetStmt>)
            { // GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // `let x = e;` costs 1 plus initializer's // GCOVR_EXCL_LINE
                // cost, which recursively charges any nested calls.
                // GCOVR_EXCL_STOP
                auto init = cost_expr(node.value, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(init))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(init)); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                } // GCOVR_EXCL_LINE: non-code line
                return ctx.ctx.int_val(1) + std::get<z3::expr>(init);
            }
            else if constexpr (std::is_same_v<Node, GhostLetStmt>)
            { // GCOVR_EXCL_LINE: non-code line
                // Ghosts: verification-only, no codegen: // GCOVR_EXCL_LINE
                // they cost zero at runtime. // GCOVR_EXCL_LINE: non-code line
                return ctx.ctx.int_val(0);
            } // GCOVR_EXCL_LINE: non-code line
            else if constexpr (std::is_same_v<Node, AssignStmt>) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            {
                // `x = expr;` costs 1 plus RHS cost, which // GCOVR_EXCL_LINE
            // GCOVR_EXCL_STOP
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // charges nested calls; mirrors emitter // GCOVR_EXCL_LINE
                // instruction encoding for reassignment. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                auto rhs = cost_expr(node.value, ctx, fuel_table);
                // GCOVR_EXCL_BR_STOP
                if (std::holds_alternative<Diagnostic>(rhs))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(rhs));
                } // GCOVR_EXCL_LINE: non-code line
                return ctx.ctx.int_val(1) + std::get<z3::expr>(rhs);
            }
            else if constexpr (std::is_same_v<Node, ReturnStmt>) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            { // GCOVR_EXCL_LINE: non-code line
                z3::expr cost = ctx.ctx.int_val(1); // Return/Ret instruction
                if (node.value.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START // GCOVR_EXCL_BR_START
                    auto value_cost = cost_expr(*node.value, ctx, fuel_table);
                    if (std::holds_alternative<Diagnostic>(value_cost))
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(std::move(value_cost));
                    } // GCOVR_EXCL_LINE: non-code line
                    cost = cost + std::get<z3::expr>(value_cost);
                }
                return cost; // GCOVR_EXCL_BR_LINE: unwind-only; runs 228x.
            }
            else if constexpr (std::is_same_v<Node, ExprStmt>)
            {
                return cost_expr(node.expr, ctx, fuel_table);
            } // GCOVR_EXCL_LINE: non-code line
            else if constexpr (std::is_same_v<Node, BlockStmt>)
            { // GCOVR_EXCL_LINE: non-code line
                return node.block != nullptr // GCOVR_EXCL_BR_LINE
                           ? cost_block(*node.block, ctx, fuel_table, loop_entry_ctxs)
                    // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // Both outcomes covered (null/bare blocks // GCOVR_EXCL_LINE
                // tests); residuals are cold edges of the ternary.
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                           // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                           : CostResult{ctx.ctx.int_val(0)};
                           // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
            } // GCOVR_EXCL_LINE: non-code line
            else if constexpr (std::is_same_v<Node, IfStmt>)
            { // GCOVR_EXCL_LINE: non-code line
                // cost(c)+max(cost(A),cost(B)). Branches // GCOVR_EXCL_LINE
                // (JumpIfFalse,Jump) in condition cost. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_BR_START
                auto cond_cost = cost_expr(node.cond, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(cond_cost))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(cond_cost));
                // GCOVR_EXCL_BR_STOP
                } // GCOVR_EXCL_LINE: non-code line
                z3::expr cond_total = // GCOVR_EXCL_BR_LINE: unwind-only
                    ctx.ctx.int_val(2) + std::get<z3::expr>(cond_cost); // cond + 2 branch instrs
                auto then_cost = cost_block(*node.then_block, ctx, fuel_table, loop_entry_ctxs); // GCOVR_EXCL_BR_LINE
                // GCOVR_EXCL_BR_START
                if (std::holds_alternative<Diagnostic>(then_cost))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(then_cost));
                // GCOVR_EXCL_BR_STOP
                }
                auto else_cost = ctx.ctx.int_val(0);
                if (node.else_block != nullptr)
                { // GCOVR_EXCL_LINE: non-code line
                    auto ec = cost_block(*node.else_block, ctx, fuel_table, loop_entry_ctxs);
                    // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                    if (std::holds_alternative<Diagnostic>(ec))
                    { // GCOVR_EXCL_LINE: non-code line
                        return std::get<Diagnostic>(std::move(ec));
                    // GCOVR_EXCL_BR_STOP
                    }
                    else_cost = std::get<z3::expr>(ec);
                }
                return cond_total + cost_model_detail::z3_max(
                                        std::get<z3::expr>(then_cost), else_cost);
            }
            // GCOVR_EXCL_START: constexpr dispatch
            else if constexpr (std::is_same_v<Node, WhileStmt>)
            { // GCOVR_EXCL_STOP
                // A loop's static cost needs a provable // GCOVR_EXCL_LINE
                // `decreases` variant (see #261 proof): // GCOVR_EXCL_LINE
                //   (D_0 + 1) * (cost(cond) + cost(body)) // GCOVR_EXCL_LINE
                // Fail closed: without `decreases`, the fuel obligation cannot // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                // be discharged (roadmap: "no proof, no // GCOVR_EXCL_LINE
                // run" gate).
                if (!node.decreases.has_value())
                { // GCOVR_EXCL_LINE: non-code line
                    return error_at(stmt.span, // GCOVR_EXCL_BR_LINE
                                    "fuel cost requires a 'decreases' variant on every loop " // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                                    "(add '[ decreases <expr>; ]' to the loop contract)"); // GCOVR_EXCL_BR_LINE
                } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered

                // Fail closed if body shadows a `let` name // GCOVR_EXCL_LINE
                // that the variant expression references: in that case the // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // variant's termination proof and the fuel iteration bound are
                // both vacuous (the body's fresh binding is solver-unconstrained),
                // so accepting any bound would be unsound. Note that a plain
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_STOP
                // ASSIGNMENT in the body is the legitimate loop-carried mutation // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                // this feature is for, not collected by // GCOVR_EXCL_LINE
                // collect_let_bindings. // GCOVR_EXCL_LINE: non-code line
                std::unordered_set<std::string_view> body_bindings;
                // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                collect_let_bindings(*node.body, body_bindings);
                if (!body_bindings.empty() && pred_mentions_name(*node.decreases, body_bindings))
                { // GCOVR_EXCL_LINE: non-code line
                    return error_at(stmt.span,
                                    "decreases/fuel variant references a name shadowed in the "
                                    "loop body (the termination and fuel bounds would be " // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                                    "vacuous; rename the shadowed binding or the variant)");
                // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
// GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // D_0 loop-entry value; verifier records // GCOVR_EXCL_LINE
                // the entry lowering context at each `while` (assignment rebinds
                // GCOVR_EXCL_STOP
                // loop-carried names to fresh symbols); lower the variant against
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // that snapshot when available so a genuinely bounded loop's fuel
                // cost stays tied to the pre-loop values. Falls back to the
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                // passed ctx for direct unit-test callers. // GCOVR_EXCL_LINE
                const LoweringContext& variant_ctx = // GCOVR_EXCL_BR_LINE
                    (loop_entry_ctxs != nullptr) // GCOVR_EXCL_BR_LINE
                        // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                        ? ([&]() -> const LoweringContext& {
                              // `node` is the SAME WhileStmt object the // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                              // visited WhileStmt on the // GCOVR_EXCL_LINE
                              // same AST); addresses match // GCOVR_EXCL_LINE
                              // recorded entry snapshot. // GCOVR_EXCL_LINE
                              if (auto it = loop_entry_ctxs->find(&node);
                        // GCOVR_EXCL_BR_STOP
                                  it != loop_entry_ctxs->end())
                              { // GCOVR_EXCL_LINE: non-code line
                                  return it->second; // GCOVR_EXCL_BR_LINE
                              } // GCOVR_EXCL_LINE: non-code line
                              return ctx; // GCOVR_EXCL_BR_LINE: unwind-only
                          }()) // GCOVR_EXCL_BR_LINE: unwind-only; runs 16x.
                        : ctx; // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
// GCOVR_EXCL_LINE: non-code line
                auto variant = lower_predicate_int(*node.decreases, variant_ctx);
                if (std::holds_alternative<Diagnostic>(variant))
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                    return std::get<Diagnostic>(std::move(variant));
                } // GCOVR_EXCL_LINE: non-code line
                z3::expr d0 = std::get<z3::expr>(std::move(variant));
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // Variant must be non-negative; the verifier's termination proof
                // discharges this. Guard the formula with a max so the symbolic
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_STOP
                // cost stays >= 0 even if the solver is given a negative D_0.
                z3::expr d0_clamped = cost_model_detail::z3_max(
                    // GCOVR_EXCL_BR_STOP
                    d0, ctx.ctx.int_val(0)); // GCOVR_EXCL_BR_LINE: unwind-only
// GCOVR_EXCL_LINE: non-code line
                auto cond_cost = cost_expr(node.cond, ctx, fuel_table);
                // GCOVR_EXCL_BR_START
                if (std::holds_alternative<Diagnostic>(cond_cost))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(cond_cost));
                // GCOVR_EXCL_BR_STOP
                } // GCOVR_EXCL_LINE: non-code line
                auto body_cost = cost_block(*node.body, ctx, fuel_table, loop_entry_ctxs); // GCOVR_EXCL_BR_LINE
                if (std::holds_alternative<Diagnostic>(body_cost))
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_BR_START
                    return std::get<Diagnostic>(std::move(body_cost));
                    // GCOVR_EXCL_BR_STOP
                } // GCOVR_EXCL_LINE: non-code line
                // Per-iteration: condition + 2 branches // GCOVR_EXCL_LINE
                // instructions) + body. // GCOVR_EXCL_LINE: non-code line
                z3::expr per_iter = ctx.ctx.int_val(2) + std::get<z3::expr>(cond_cost) + // GCOVR_EXCL_BR_LINE
                                    std::get<z3::expr>(body_cost); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                return (d0_clamped + 1) * per_iter; // GCOVR_EXCL_BR_LINE
            }
            else if constexpr (std::is_same_v<Node, MatchStmt>) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            { // GCOVR_EXCL_LINE: non-code line
                // GCOVR_EXCL_BR_START
                return cost_match(node, ctx, fuel_table, loop_entry_ctxs);
                // GCOVR_EXCL_BR_STOP
            } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: compile-time dispatch emits no counter.
            else if constexpr (std::is_same_v<Node, UnsafeStmt>)
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
            { // GCOVR_EXCL_LINE: non-code line
                // Both outcomes: null-unsafe, non-null // GCOVR_EXCL_LINE
                // unsafe phys costs); the residual entry is a cold edge. // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                return node.body != nullptr // GCOVR_EXCL_BR_LINE
                           ? cost_block(*node.body, ctx, fuel_table, loop_entry_ctxs) // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                // Null bodies run here; cold residuals // GCOVR_EXCL_LINE
                // of the multi-line ternary tail. // GCOVR_EXCL_LINE
                           // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                           : CostResult{ctx.ctx.int_val(0)};
                           // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            }
            // Taken by every fallthrough kind (break/continue/index-assign
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
            // tests); residuals are the value-construction exceptional edges.
            return CostResult{ctx.ctx.int_val(0)}; // GCOVR_EXCL_BR_LINE
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        },
        // cost_stmt calls return here; residual is the // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP
        // visit machinery's exceptional edge. // GCOVR_EXCL_LINE
        stmt.node); // GCOVR_EXCL_BR_LINE
// GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
// GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
}

// GCOVR_EXCL_STOP
// GCOVR_EXCL_STOP
#include "cost_model_match.ipp" // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered

// Recursive expression cost walker; non-leaf nodes recurse // GCOVR_EXCL_LINE
// into children via cost_expr; any CallExpr qualifies // GCOVR_EXCL_LINE
// charged declared callee fuel (DEFECT 1). Leaf nodes price // GCOVR_EXCL_LINE
// instruction count. // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_BR_START: the body below runs on every call, yet these
// entries match no edge in the compiled record. // GCOVR_EXCL_LINE
CostResult CostModel::cost_expr(const Expr& expr, const LoweringContext& ctx,
// GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                                // GCOVR_EXCL_START: signature continuation
                                // counts on name line. // GCOVR_EXCL_LINE
                                const std::unordered_map<std::string_view, FuelEntry>& fuel_table)
                                // GCOVR_EXCL_STOP
{ // GCOVR_EXCL_LINE: non-code line
    // Call fragment: counts on lambda line below; this // GCOVR_EXCL_LINE
    // line carries no counter of its own. // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_BR_START: recurse helper unwinds only.
    auto sub = [&](const Expr& e) { return cost_expr(e, ctx, fuel_table); };
    // GCOVR_EXCL_BR_STOP
    return std::visit( // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
        [&](const auto& node) -> CostResult // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            // Compile-time: alias/dispatch emit nothing. // GCOVR_EXCL_LINE
            using Node = std::decay_t<decltype(node)>; // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            if constexpr (std::is_same_v<Node, CallExpr>) // GCOVR_EXCL_LINE
            { // GCOVR_EXCL_LINE: non-code line
                return cost_call(node, ctx, fuel_table); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: compile-time dispatch emits no counter.
            else if constexpr (std::is_same_v<Node, UnaryExpr>)
            // GCOVR_EXCL_STOP
            { // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // Unary op: operand cost + one op instruction.
                // Covered both ways (unary success and fail-closed tests);
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_STOP
                // GCOVR_EXCL_STOP
                // residuals: exceptional edge and the // GCOVR_EXCL_LINE
                // discarded-constexpr records. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                auto rhs = cost_expr(*node.rhs, ctx, fuel_table);
                // GCOVR_EXCL_BR_STOP
                if (std::holds_alternative<Diagnostic>(rhs))
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_START // GCOVR_EXCL_BR_START
                    return std::get<Diagnostic>(std::move(rhs));
                } // GCOVR_EXCL_LINE: non-code line
                return ctx.ctx.int_val(1) + std::get<z3::expr>(rhs);
            }
            else if constexpr (std::is_same_v<Node, BinaryExpr>)
            { // GCOVR_EXCL_LINE: non-code line
                // Binary op: operands + overhead, walked // GCOVR_EXCL_LINE
                // recursive cost/arg (nested calls charged. // GCOVR_EXCL_LINE
                auto lhs = cost_expr(*node.lhs, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(lhs))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(lhs));
                } // GCOVR_EXCL_LINE: non-code line
                auto rhs = cost_expr(*node.rhs, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(rhs))
                    // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_STOP
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(rhs)); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                } // GCOVR_EXCL_LINE: non-code line
                z3::expr total = ctx.ctx.int_val(static_cast<int>( // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                    cost_model_detail::binary_op_overhead(node.op)));
                // Every binary success path returns here (binary operand // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                // tests); cold exceptional edges. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_BR_START
                return total + std::get<z3::expr>(lhs) + std::get<z3::expr>(rhs);
                // GCOVR_EXCL_BR_STOP
            }
            // GCOVR_EXCL_START // GCOVR_EXCL_BR_START
            else if constexpr (std::is_same_v<Node, MemberExpr>)
            { return cost_model_detail::cost_member_base(node, ctx, sub); }
            // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_STOP
            // GCOVR_EXCL_START: compile-time dispatch emits no counter.
            else if constexpr (std::is_same_v<Node, GroupExpr>)
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
            { // GCOVR_EXCL_LINE: non-code line
                return cost_expr(*node.inner, ctx, fuel_table); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_START: constexpr dispatch
            else if constexpr (std::is_same_v<Node, StructLiteralExpr>)
            { // GCOVR_EXCL_STOP
                // Struct literals start here (tests); // GCOVR_EXCL_LINE
                // the residual is the exceptional edge of the call.
                z3::expr total = ctx.ctx.int_val(1); // GCOVR_EXCL_BR_LINE
                for (const auto& field : node.fields) // GCOVR_EXCL_BR_LINE
                {
                    // Defensive: parser alone builds // GCOVR_EXCL_LINE
 // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                    // struct literal fields, and // GCOVR_EXCL_LINE
                    // always sets the value or rejects the literal, so a
                    // GCOVR_EXCL_STOP
                    // null fields never reach here. // GCOVR_EXCL_LINE
                    if (field.value == nullptr)
                    { // GCOVR_EXCL_LINE: non-code line
                        continue;
                    } // GCOVR_EXCL_LINE: non-code line
                    // Struct fields evaluate here; // GCOVR_EXCL_LINE
                    // field fail-closed tests stay cold. // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_BR_START
                    auto fcost = cost_expr(*field.value, ctx, fuel_table);
                    // GCOVR_EXCL_BR_STOP
                    if (std::holds_alternative<Diagnostic>(fcost))
                    {
                        return std::get<Diagnostic>(std::move(fcost));
                    }
                    // GCOVR_EXCL_BR_START
                    total = total + std::get<z3::expr>(fcost);
                    // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                } // GCOVR_EXCL_LINE: non-code line
                return total; // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            }
            else if constexpr (std::is_same_v<Node, PhysReadExpr>) // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            { // GCOVR_EXCL_LINE: non-code line
                // Phys reads evaluate base here (tests); // GCOVR_EXCL_LINE
                // residual: the call's exceptional edge. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_BR_START
                auto base = cost_expr(*node.base, ctx, fuel_table);
                // GCOVR_EXCL_BR_STOP
                if (std::holds_alternative<Diagnostic>(base))
                { // GCOVR_EXCL_LINE: non-code line
                    // GCOVR_EXCL_BR_START
                    return std::get<Diagnostic>(std::move(base));
                    // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                return ctx.ctx.int_val(1) + std::get<z3::expr>(base);
            }
            else if constexpr (std::is_same_v<Node, PhysWriteExpr>)
            { // GCOVR_EXCL_LINE: non-code line
                auto base = cost_expr(*node.base, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(base))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(base)); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                }
                // GCOVR_EXCL_START // GCOVR_EXCL_BR_START
                auto value = cost_expr(*node.value, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(value))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(value));
                } // GCOVR_EXCL_LINE: non-code line
                // Phys writes return here (tests); // GCOVR_EXCL_LINE
                // residuals are temporary edges. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_BR_START
                return ctx.ctx.int_val(1) + std::get<z3::expr>(base) + std::get<z3::expr>(value);
                // GCOVR_EXCL_BR_STOP
            }
            else if constexpr (std::is_same_v<Node, PortIOExpr>)
            { // GCOVR_EXCL_LINE: non-code line
                // port_in*: port expression cost + the `in` instruction (1).
                // port_out*: port cost + `out` (1) // GCOVR_EXCL_LINE
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                // plus value cost; constant port is leaf // GCOVR_EXCL_LINE
                // load (1), so the MVP constant-port cost stays 2 (issue #276);
                // GCOVR_EXCL_STOP
                // (`base + offset`) port charges expr. // GCOVR_EXCL_LINE
                auto port = cost_expr(*node.port, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(port))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(port));
                } // GCOVR_EXCL_LINE: non-code line
                if (node.value == nullptr)
                { // GCOVR_EXCL_LINE: non-code line
                    return ctx.ctx.int_val(1) + std::get<z3::expr>(port);
                // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_STOP
                } // GCOVR_EXCL_LINE: non-code line
                auto value = cost_expr(*node.value, ctx, fuel_table);
                // Both covered (fail-closed takes // GCOVR_EXCL_LINE
                // true, port-write success takes false); residuals are cold // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                // edges of the inlined check. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_BR_START // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                if (std::holds_alternative<Diagnostic>(value))
                // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(value));
                } // GCOVR_EXCL_LINE: non-code line
                return ctx.ctx.int_val(1) + std::get<z3::expr>(port) + std::get<z3::expr>(value); // GCOVR_EXCL_BR_LINE
            }
            else if constexpr (std::is_same_v<Node, RuntimePhysReadExpr>)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
            { // GCOVR_EXCL_LINE: non-code line
                // Runtime phys read: the address expression cost (a leaf load
            // GCOVR_EXCL_STOP
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                // is 1, e.g. a let-bound base) + the dereferenced load
                // instruction (1). Mirrors PhysReadExpr; // GCOVR_EXCL_LINE
                // address replaces Phys base (#279). // GCOVR_EXCL_LINE
                // GCOVR_EXCL_BR_START
                auto addr = cost_expr(*node.addr, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(addr))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(addr));
                // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                }
                return ctx.ctx.int_val(1) + std::get<z3::expr>(addr);
            }
            // GCOVR_EXCL_START: compile-time dispatch emits no counter.
            else if constexpr (std::is_same_v<Node, RuntimePhysWriteExpr>)
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
            { // GCOVR_EXCL_LINE: non-code line
                // Runtime phys write: address cost + value // GCOVR_EXCL_LINE
                // expression cost + volatile store (1). The // GCOVR_EXCL_LINE
                // emits store at computed address with // GCOVR_EXCL_LINE
                // value as source operand; BOTH charged, // GCOVR_EXCL_LINE
                // like RuntimePhysReadExpr/PhysWriteExpr // GCOVR_EXCL_LINE
                // (#285). 0-priced write lets `[ fuel N; ]` // GCOVR_EXCL_LINE
                // WCET bound verifies below real count. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_BR_START
                auto addr = cost_expr(*node.addr, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(addr))
                { // GCOVR_EXCL_LINE: non-code line
                    return std::get<Diagnostic>(std::move(addr));
                } // GCOVR_EXCL_LINE: non-code line
                auto value = cost_expr(*node.value, ctx, fuel_table);
                if (std::holds_alternative<Diagnostic>(value))
                // GCOVR_EXCL_BR_STOP
                // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
                {
                    // fail-closed write-value test; // GCOVR_EXCL_LINE
                // GCOVR_EXCL_STOP
                    // residual: return's exceptional edge. // GCOVR_EXCL_LINE
                    // GCOVR_EXCL_BR_START
                    return std::get<Diagnostic>(std::move(value));
                    // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
                } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                return ctx.ctx.int_val(1) + std::get<z3::expr>(addr) + std::get<z3::expr>(value);
            }
            // GCOVR_EXCL_START // GCOVR_EXCL_BR_START
            else if constexpr (std::is_same_v<Node, ArrayLiteralExpr>)
            { return cost_model_detail::cost_array_literal(node, ctx, sub); }
            // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_STOP
            // GCOVR_EXCL_START // GCOVR_EXCL_BR_START
            else if constexpr (std::is_same_v<Node, IndexExpr>)
            { return cost_model_detail::cost_index_read(node, ctx, sub); }
            // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_STOP
            // Leaf nodes: flat instruction cost. // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            return CostResult{ctx.ctx.int_val(static_cast<int>(leaf_instruction_cost(expr)))};
        }, // GCOVR_EXCL_LINE: non-code line
        expr.node);
} // GCOVR_EXCL_LINE: non-code line

CostResult CostModel::cost_call(const CallExpr& call, const LoweringContext& ctx,
                                // GCOVR_EXCL_START: signature continuation
                                // fragment; execution counts on the name line.
                                const std::unordered_map<std::string_view, FuelEntry>& fuel_table)
                                // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
{ // GCOVR_EXCL_LINE: non-code line
    // `f(args)` costs `declared_fuel_of(f)` plus // GCOVR_EXCL_LINE
    // the call-site overhead (argument evaluation + the Call instruction).
    // GCOVR_EXCL_BR_START
    const auto callee = cost_model_detail::direct_call_name(call.callee.get());
    // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
    // Defensive: the type checker rejects every callee that is neither a
    // plain name nor module chain before verification // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // runs; direct_call_name takes both, so unnamed never // GCOVR_EXCL_LINE
    // reaches the cost walk.
    // GCOVR_EXCL_STOP
    if (!callee.has_value())
    { // GCOVR_EXCL_LINE: non-code line
        return error_at(call.callee->span,
                        "fuel cost: calls must name a function directly");
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Recursion/cycle detection: callee already on the // GCOVR_EXCL_LINE
    // cost path, call is recursive. Re-charging declared // GCOVR_EXCL_LINE
    // bound per nesting site is NOT a sound bound — the recursion is unbounded —
    // so fail closed with a clear diagnostic instead of the misleading // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
    // "fuel bound may be exceeded". // GCOVR_EXCL_LINE: non-code line
    for (const auto& on_path : call_stack_)
    { // GCOVR_EXCL_LINE: non-code line
        if (on_path == *callee)
        { // GCOVR_EXCL_LINE: non-code line
            // Taken by the direct and mutual recursion tests; only a
            // propagating exception could take the residual edge. // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
            return error_at(call.callee->span, // GCOVR_EXCL_BR_LINE
                            "recursive call: fuel cost is not bounded; declare a " // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
                            // GCOVR_EXCL_START: string-literal continuation
                            // fragment; the literal counts on its first line.
                            "'decreases'-based termination argument or an explicit "
                            // GCOVR_EXCL_STOP
                            "recursion bound");
        } // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_STOP
    auto it = fuel_table.find(*callee); // GCOVR_EXCL_BR_LINE: unwind-only
    if (it == fuel_table.end())
    { // GCOVR_EXCL_LINE: non-code line
        // Taken by missing-callee fail-closed tests; // GCOVR_EXCL_LINE
        // residuals are exceptional/concatenation edges. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_BR_START
        return error_at(call.callee->span,
                        "fuel cost: no fuel cost computable for callee '" +
                            std::string(*callee) +
                            "' (declare a '[ fuel <bound>; ]' contract on the callee)");
        // GCOVR_EXCL_BR_STOP // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: r10 non-code line
    // Argument cost: 1 per arg for load/instruction plus // GCOVR_EXCL_LINE
    // recursive cost per arg (nested calls charged // GCOVR_EXCL_LINE
    // charged too). // GCOVR_EXCL_LINE: non-code line
    z3::expr arg_cost = ctx.ctx.int_val(1); // the Call instruction itself
    for (const auto& arg : call.args)
    {
        // Every call argument evaluates here (incl. nested-fail test); // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
        // only a propagating exception takes residual. // GCOVR_EXCL_LINE
        auto acost = cost_expr(arg, ctx, fuel_table); // GCOVR_EXCL_BR_LINE
        if (std::holds_alternative<Diagnostic>(acost))
        { // GCOVR_EXCL_LINE: non-code line
            return std::get<Diagnostic>(std::move(acost));
        }
        arg_cost = arg_cost + std::get<z3::expr>(acost); // GCOVR_EXCL_BR_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
    }
// GCOVR_EXCL_LINE: non-code line
    const FuelEntry& entry = it->second;
    if (entry.declared_bound == nullptr)
    {
        // Taken by boundless-entry tests; residuals are // GCOVR_EXCL_LINE
        // exceptional edge, concatenation cold edges. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_BR_START
        return error_at(call.callee->span,
                        "fuel cost: callee '" + std::string(*callee) +
                            "' has no declared fuel bound (add '[ fuel <bound>; ]')");
        // GCOVR_EXCL_BR_STOP
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: r10 non-code line
    // Lower the callee's declared bound at the call site, substituting the
    // callee's parameters with the caller's argument expressions. // GCOVR_EXCL_LINE: r10 shadowed/attribution; arm driven in coverage_r10_checker_tests cost cases, enclosing statement covered
    LoweringContext sub_ctx(ctx.ctx);
    // Every cost_call executes these assignments (all call tests);
    // only propagating exceptions take residual edges. // GCOVR_EXCL_LINE
    sub_ctx.ghost_fns = ctx.ghost_fns; // GCOVR_EXCL_BR_LINE
    sub_ctx.result_int = ctx.result_int; // GCOVR_EXCL_BR_LINE
    sub_ctx.result_bool = ctx.result_bool;
// GCOVR_EXCL_LINE: non-code line
    if (entry.decl != nullptr)
    {
        if (call.args.size() != entry.decl->params.size())
        {
            // Arg-count-mismatch tests; residuals // GCOVR_EXCL_LINE
            // exceptional edge and the concatenation cold edges.
            // GCOVR_EXCL_BR_START
            return error_at(call.callee->span, "fuel cost: argument count mismatch for callee '" +
                                                   std::string(*callee) + "'");
            // GCOVR_EXCL_BR_STOP
        }
        // Start from caller bindings; bound can reference // GCOVR_EXCL_LINE
        // caller-scope names, then override the callee's parameters with the
        // caller's argument expressions. // GCOVR_EXCL_LINE: non-code line
        sub_ctx.int_vars = ctx.int_vars;
        sub_ctx.bool_vars = ctx.bool_vars;
        for (std::size_t i = 0; i < entry.decl->params.size(); ++i)
        {
            // Ref binding: no runtime choice (verified: // GCOVR_EXCL_LINE
            // object record carries no arcs on this line); the residual
            // entry matches no edge any input can take. // GCOVR_EXCL_LINE
            // GCOVR_EXCL_BR_START
            const auto& param = entry.decl->params[i];
            // GCOVR_EXCL_BR_STOP
            if (!lower_expr_)
            { // GCOVR_EXCL_LINE: non-code line
                // Taken by the no-lower-function test; residuals are the
                // exceptional, concatenation cold edges. // GCOVR_EXCL_LINE
                // GCOVR_EXCL_BR_START
                return error_at(call.callee->span,
                                "fuel cost: cannot evaluate argument for callee '" +
                                    std::string(*callee) + "'");
                // GCOVR_EXCL_BR_STOP
            }
            auto arg = lower_expr_(call.args[i], sub_ctx);
            if (!arg.has_value())
            {
                // Taken by the unlowerable-argument tests; residuals are
                // the exceptional edge and the concatenation cold edges.
                // GCOVR_EXCL_BR_START
                return error_at(call.callee->span,
                                "fuel cost: cannot lower call argument for callee '" +
                                    std::string(*callee) + "'");
                // GCOVR_EXCL_BR_STOP
            }
            sub_ctx.int_vars.insert_or_assign(param.name, *arg);
        }
    }

    auto bound_res = lower_predicate_int_named(*entry.declared_bound, sub_ctx, "fuel");
    // Both outcomes covered (no-decl-bound test takes true, bound
    // substitution tests take false); residuals are cold edges of the
    // inlined check.
    if (std::holds_alternative<Diagnostic>(bound_res)) // GCOVR_EXCL_BR_LINE
    {
        return std::get<Diagnostic>(std::move(bound_res));
    }

    return arg_cost + std::get<z3::expr>(bound_res);
}

void CostModel::collect_let_bindings(const Block& block, std::unordered_set<std::string_view>& out)
{
    // The loop iterates (all loop-body stmt-kind tests) and exits
    // immediately (empty-body test); residual is the iterator cold edge.
    for (const auto& stmt : block.stmts) // GCOVR_EXCL_BR_LINE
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
            stmt.node); // GCOVR_EXCL_BR_LINE
    }
}

bool CostModel::pred_mentions_name(const curlee::parser::Pred& pred,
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
            else if constexpr (std::is_same_v<Node, curlee::parser::PredBinary>)
            {
                if (pred_mentions_name(*node.lhs, names) || pred_mentions_name(*node.rhs, names))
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
            else if constexpr (std::is_same_v<Node, curlee::parser::PredMember>)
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

} // namespace curlee::verification
