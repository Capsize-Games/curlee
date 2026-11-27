// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal predicate-text helpers for the verifier (issue #327 step 1).
// Extracted from checker.cpp so that translation unit stops carrying the
// string-conversion family (token/predicate rendering, predicate name
// collection, counterexample variable lookup). Not a public interface.
//
// Namespace: checker_detail, matching checker_literals.h,
// checker_call_helpers.h and checker_numeric.h. The prior draft used
// curlee::verification directly, which flips the family from internal to
// external linkage; the detail namespace preserves the established
// internal-linkage convention for extracted helpers. Callers reach these
// through using-declarations inside checker.cpp's anonymous namespace,
// and internal tests qualify checker_detail explicitly.
//
// Duplication note: src/lsp/lsp.cpp keeps its own anonymous-namespace
// pred_to_string/pred_to_string_with_subst for hover rendering. The two
// families are intentionally not unified here: the LSP copy serves hover
// text with a "<pred>" fallback for unhandled nodes and a substitution
// variant, while this copy serves verifier diagnostics/model vars with
// verbatim float rendering and no fallback; unifying would add a
// verification<->LSP dependency for no behavior gain. See issue #327.
//
// Size gates (scripts/quality_audit.py): max_function_loc is 60 and
// max_file_loc is 500; max_cross_file_duplicate_windows (40) is a
// separate duplication gate, not a function-length limit.
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <variant>
#include <vector>

#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/verification/predicate_lowering.h>

namespace curlee::verification::checker_detail
{

inline std::string token_to_string(curlee::lexer::TokenKind kind)
{
    return curlee::lexer::token_operator_spelling(kind);
}

inline std::string pred_to_string(const curlee::parser::Pred& pred);

// Renders one predicate node to source-ish text. One overload per variant
// alternative keeps each formatting rule its own small function (the former
// single 70-line visitor is what put pred_to_string over the 60-line gate).
struct PredFormatter
{
    std::string operator()(const curlee::parser::PredInt& n) const
    {
        return n.lexeme;
    }

    std::string operator()(const curlee::parser::PredFloat& n) const
    {
        return std::string(n.lexeme);
    }

    std::string operator()(const curlee::parser::PredBool& n) const
    {
        return n.value ? "true" : "false";
    }

    std::string operator()(const curlee::parser::PredString& n) const
    {
        return std::string(n.lexeme);
    }

    std::string operator()(const curlee::parser::PredName& n) const
    {
        return std::string(n.name);
    }

    std::string operator()(const curlee::parser::PredCall& n) const
    {
        std::string out = std::string(n.callee) + "(";
        for (std::size_t i = 0; i < n.args.size(); ++i)
        {
            if (i > 0)
            {
                out += ", ";
            }
            out += pred_to_string(n.args[i]);
        }
        out += ")";
        return out;
    }

    std::string operator()(const curlee::parser::PredUnary& n) const
    {
        return token_to_string(n.op) + pred_to_string(*n.rhs);
    }

    std::string operator()(const curlee::parser::PredBinary& n) const
    {
        return "(" + pred_to_string(*n.lhs) + " " + token_to_string(n.op) +
               " " + pred_to_string(*n.rhs) + ")";
    }

    std::string operator()(const curlee::parser::PredGroup& n) const
    {
        return "(" + pred_to_string(*n.inner) + ")";
    }

    std::string operator()(const curlee::parser::PredIndex& n) const
    {
        return std::string(n.array) + "[" + pred_to_string(*n.index) + "]";
    }

    std::string operator()(const curlee::parser::PredOld& n) const
    {
        return "old(" + pred_to_string(*n.inner) + ")";
    }

    std::string operator()(const curlee::parser::PredForall& n) const
    {
        return "forall " + std::string(n.var) + " in " +
               pred_to_string(*n.lo) + ".." + pred_to_string(*n.hi) + ": " +
               pred_to_string(*n.body);
    }

    std::string operator()(const curlee::parser::PredMember& n) const
    {
        return pred_to_string(*n.base) + "." + std::string(n.field);
    }
};

inline std::string pred_to_string(const curlee::parser::Pred& pred)
{
    return std::visit(PredFormatter{}, pred.node);
}

inline void collect_pred_names(const curlee::parser::Pred& pred,
                               std::unordered_set<std::string_view>& names)
{
    std::visit(
        [&](const auto& node)
        {
            using Node = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<Node, curlee::parser::PredName>)
            {
                names.insert(node.name);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredCall>)
            {
                for (const auto& arg : node.args)
                {
                    collect_pred_names(arg, names);
                }
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredUnary>)
            {
                collect_pred_names(*node.rhs, names);
            }
            else if constexpr (std::is_same_v<
                                   Node, curlee::parser::PredBinary>)
            {
                collect_pred_names(*node.lhs, names);
                collect_pred_names(*node.rhs, names);
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredForall>)
            {
                collect_pred_names(*node.lo, names);
                collect_pred_names(*node.hi, names);
                // The bound variable is not a name from the enclosing scope.
                std::unordered_set<std::string_view> inner;
                collect_pred_names(*node.body, inner);
                inner.erase(node.var);
                names.insert(inner.begin(), inner.end());
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredGroup>)
            {
                collect_pred_names(*node.inner, names);
            }
            else if constexpr (std::is_same_v<Node,
                                              curlee::parser::PredIndex>)
            {
                collect_pred_names(*node.index, names);
            }
            else if constexpr (std::is_same_v<Node, curlee::parser::PredOld>)
            {
                collect_pred_names(*node.inner, names);
            }
            else if constexpr (std::is_same_v<
                                   Node, curlee::parser::PredMember>)
            {
                collect_pred_names(*node.base, names);
            }
        },
        pred.node);
}

inline std::vector<z3::expr> model_vars_for_pred(
    const curlee::parser::Pred& pred, const LoweringContext& ctx)
{
    std::unordered_set<std::string_view> names;
    collect_pred_names(pred, names);

    std::vector<z3::expr> vars;
    for (const auto& name : names)
    {
        if (name == "result")
        {
            if (ctx.result_int.has_value())
            {
                vars.push_back(*ctx.result_int);
            }
            else if (ctx.result_bool.has_value())
            {
                vars.push_back(*ctx.result_bool);
            }
            continue;
        }

        if (auto it = ctx.int_vars.find(name); it != ctx.int_vars.end())
        {
            vars.push_back(it->second);
        }
        else if (auto it2 = ctx.bool_vars.find(name);
                 it2 != ctx.bool_vars.end())
        {
            vars.push_back(it2->second);
        }
    }

    return vars;
}

} // namespace curlee::verification::checker_detail
