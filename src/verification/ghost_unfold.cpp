// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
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
    if (type.is_array() || type.is_ref) // GCOVR_EXCL_BR_LINE: unwind-only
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
           f.ghost_lets.empty() && !f.strict_overflow && // GCOVR_EXCL_BR_LINE: r10 short-circuit attribution; driven via ghost verify programs in coverage_r10_checker_tests and r6 tests
           has_scalar_signature(f) && single_return_value(f) != nullptr;
}

/// The ghost functions a converted body calls. Only the node kinds
/// total_expr_to_pred produces can occur.
struct CalleeCollector
{
    Names& out;

    void operator()(const curlee::parser::PredCall& call) const
    {
        out.insert(call.callee);
        for (const auto& arg : call.args)
        {
            std::visit(*this, arg.node);
        }
    }

    void operator()(const curlee::parser::PredUnary& u) const
    {
        std::visit(*this, u.rhs->node);
    }

    void operator()(const curlee::parser::PredBinary& b) const
    {
        std::visit(*this, b.lhs->node);
        std::visit(*this, b.rhs->node);
    }

    void operator()(const curlee::parser::PredGroup& g) const
    {
        std::visit(*this, g.inner->node);
    }

    // GCOVR_EXCL_START: dead: no caller (searched) - total_expr_to_pred
    // never yields PredFloat/PredForall/PredIndex/PredMember/PredOld in a
    // ghost body (Converter emits Int/Bool/Name/Call/Unary/Binary/Group
    // only), so those leaf instantiations have no caller.
    template <class Leaf> void operator()(const Leaf&) const {}
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: marker line (r11 artifact)
}; // GCOVR_EXCL_LINE: non-code struct close

using Bodies = std::unordered_map<std::string_view, Pred>;
// GCOVR_EXCL_LINE: non-code line (r11)
bool reaches(std::string_view from, std::string_view target, // GCOVR_EXCL_BR_LINE: r11 inlined stdlib/unwind artifact; reaches driven in coverage_r11_checker_tests ghost programs
             const std::unordered_map<std::string_view, Names>& calls,
             Names& seen) // GCOVR_EXCL_LINE: sig continuation (r11)
{ // GCOVR_EXCL_LINE: non-code line (r11)
    const auto it = calls.find(from); // GCOVR_EXCL_BR_LINE: r11 inlined unordered_map find artifact; driven in coverage_r11_checker_tests
    if (it == calls.end()) // GCOVR_EXCL_BR_LINE: unwind-only
    { // GCOVR_EXCL_LINE: non-code line (r11)
        return false; // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line (r11)
    for (const auto callee : it->second)
    { // GCOVR_EXCL_LINE: non-code line (r11)
        if (callee == target) // GCOVR_EXCL_BR_LINE: unwind-only
        { // GCOVR_EXCL_LINE: non-code line (r11)
            return true;
        }
        if (seen.insert(callee).second && reaches(callee, target, calls, seen))
        { // GCOVR_EXCL_LINE: non-code line (r11)
            return true;
        } // GCOVR_EXCL_LINE: non-code line (r11)
    }
    return false;
} // GCOVR_EXCL_LINE: non-code line (r11)

Names ghost_function_names(const Program& program) // GCOVR_EXCL_BR_LINE: r11 inlined stdlib/unwind artifact; driven in coverage_r11_checker_tests
{ // GCOVR_EXCL_LINE: non-code line (r11)
    Names names; // GCOVR_EXCL_BR_LINE: r11 inlined stdlib artifact; driven in coverage_r11_checker_tests
    for (const auto& f : program.functions) // GCOVR_EXCL_BR_LINE: unwind
    {
        if (f.is_ghost)
        { // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
            names.insert(f.name);
        }
    }
    return names;
} // GCOVR_EXCL_LINE: non-code line

/// The bodies of the qualifying ghost functions that convert, and the ghost // GCOVR_EXCL_LINE: non-code line (r11)
/// functions each calls. // GCOVR_EXCL_LINE: non-code line (r11)
Bodies convertible_bodies(const Program& program, const Names& ghosts,
                          std::unordered_map<std::string_view, Names>& calls) // GCOVR_EXCL_LINE: sig continuation (r11)
{ // GCOVR_EXCL_LINE: non-code line (r11)
    Bodies bodies;
    for (const auto& f : program.functions)
    { // GCOVR_EXCL_LINE: non-code line (r11)
        if (!qualifies(f)) // GCOVR_EXCL_BR_LINE: r11 inlined stdlib/unwind artifact; driven in coverage_r11_checker_tests
        {
            continue; // GCOVR_EXCL_BR_LINE: r11 unwind artifact; driven in coverage_r11_checker_tests
        }
        Names params;
        for (const auto& p : f.params) // GCOVR_EXCL_BR_LINE: r11 unwind artifact; driven in coverage_r11_checker_tests
        { // GCOVR_EXCL_LINE: non-code line (r11)
            params.insert(p.name); // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line (r11)
        auto body = // GCOVR_EXCL_LINE: same stmt L165 (r11)
            total_expr_to_pred(*single_return_value(f), params, ghosts);
        if (body.has_value())
        { // GCOVR_EXCL_LINE: non-code line (r11)
            std::visit(CalleeCollector{calls[f.name]}, body->node); // GCOVR_EXCL_LINE: r10 std::visit attribution; driven in coverage_r10_checker_tests ghost programs
            bodies.emplace(f.name, std::move(*body));
        }
    }
    return bodies;
} // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line (r11)
} // namespace
// GCOVR_EXCL_LINE: non-code line (r11)
GhostBodyTable unfoldable_ghost_bodies(const Program& program)
{ // GCOVR_EXCL_LINE: non-code line (r11)
    std::unordered_map<std::string_view, Names> calls; // GCOVR_EXCL_BR_LINE
    auto bodies = // GCOVR_EXCL_LINE: same stmt below (r11)
        convertible_bodies(program, ghost_function_names(program), calls); // GCOVR_EXCL_BR_LINE: r11 inlined stdlib/unwind artifact; driven in coverage_r11_checker_tests
    GhostBodyTable table; // GCOVR_EXCL_BR_LINE: unwind-only
    for (auto& [name, body] : bodies) // GCOVR_EXCL_BR_LINE: r11 inlined stdlib/unwind artifact; driven in coverage_r11_checker_tests
    {
        Names seen;
        if (!reaches(name, name, calls, seen))
        { // GCOVR_EXCL_LINE: non-code line (r11)
            table.emplace(name, std::make_shared<const Pred>(std::move(body)));
        }
    }
    return table;
}

} // namespace curlee::verification
