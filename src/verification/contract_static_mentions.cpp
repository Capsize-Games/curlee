// SPDX-License-Identifier: Apache-2.0
#include <curlee/verification/contract_static_mentions.h>
#include <memory>
#include <string_view>
#include <variant>

namespace curlee::verification
{
namespace
{

void pred_mentions(const curlee::parser::Pred& pred,
                   const StaticNames& statics, const StaticNames& params,
                   StaticNames& out);

void names_in(const std::unique_ptr<curlee::parser::Pred>& sub,
              const StaticNames& statics, const StaticNames& params,
              StaticNames& out)
{
    if (sub != nullptr) // GCOVR_EXCL_BR_LINE: r10 shadowed: parser always sets predicate children; null arm guarded by AST invariant
    {
        pred_mentions(*sub, statics, params, out);
    }
}

void note_static(std::string_view name, const StaticNames& statics,
                 const StaticNames& params, StaticNames& out)
{
    if (statics.contains(name) && !params.contains(name))
    {
        out.insert(name);
    }
}

/// The statics a predicate names (a parameter of the same name hides one).
void pred_mentions(const curlee::parser::Pred& pred,
                   const StaticNames& statics, const StaticNames& params,
                   StaticNames& out)
{
    namespace P = curlee::parser;
    if (const auto* n = std::get_if<P::PredName>(&pred.node))
    {
        note_static(n->name, statics, params, out);
    }
    else if (const auto* i = std::get_if<P::PredIndex>(&pred.node))
    {
        note_static(i->array, statics, params, out);
        names_in(i->index, statics, params, out);
    }
    else if (const auto* c = std::get_if<P::PredCall>(&pred.node))
    {
        for (const auto& arg : c->args)
        {
            pred_mentions(arg, statics, params, out);
        }
    }
    else if (const auto* u = std::get_if<P::PredUnary>(&pred.node))
    {
        names_in(u->rhs, statics, params, out);
    }
    else if (const auto* b = std::get_if<P::PredBinary>(&pred.node))
    {
        names_in(b->lhs, statics, params, out);
        names_in(b->rhs, statics, params, out);
    }
    else if (const auto* g = std::get_if<P::PredGroup>(&pred.node))
    {
        names_in(g->inner, statics, params, out);
    }
    else if (const auto* o = std::get_if<P::PredOld>(&pred.node))
    {
        names_in(o->inner, statics, params, out);
    }
    else if (const auto* a = std::get_if<P::PredForall>(&pred.node))
    {
        names_in(a->lo, statics, params, out);
        names_in(a->hi, statics, params, out);
        names_in(a->body, statics, params, out);
    }
}

} // namespace

/// The statics named in a function's `requires` and `ensures` clauses.
StaticNames contract_static_mentions(const curlee::parser::Function& f,
                                     const StaticNames& statics)
{
    StaticNames params;
    for (const auto& p : f.params)
    {
        params.insert(p.name);
    }
    StaticNames out;
    for (const auto& clause : f.requires_clauses)
    {
        pred_mentions(clause, statics, params, out);
    }
    for (const auto& clause : f.ensures)
    {
        pred_mentions(clause, statics, params, out);
    }
    if (f.modifies.has_value())
    {
        for (const auto& entry : *f.modifies)
        {
            // Physical ranges name no static.
            if (const auto* name = std::get_if<curlee::parser::ModifiesName>(&entry))
            {
                if (statics.contains(name->name))
                {
                    out.insert(name->name);
                }
            }
        }
    }
    return out;
}

} // namespace curlee::verification
