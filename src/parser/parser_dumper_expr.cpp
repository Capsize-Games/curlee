// SPDX-License-Identifier: Apache-2.0
#include "parser_dumper.h"

#include <cstddef>
#include <variant>

namespace curlee::parser
{

namespace
{

// A parenthesized group around an already-parenthesized node would grow one
// paren pair per format round-trip (`(a + b)` -> `((a + b))` -> ...), so the
// canonical dump (issue #383) omits the redundant pair. Every other group
// keeps its parens: re-parsing them reproduces the same group node.
[[nodiscard]] bool group_parens_redundant(const Expr& inner)
{
    return std::holds_alternative<BinaryExpr>(inner.node) ||
           std::holds_alternative<GroupExpr>(inner.node);
}

// Predicate twin of group_parens_redundant above: binary and grouped
// predicates already dump parenthesized.
[[nodiscard]] bool pred_group_parens_redundant(const Pred& inner)
{
    return std::holds_alternative<PredBinary>(inner.node) ||
           std::holds_alternative<PredGroup>(inner.node);
}

} // namespace

void Dumper::dump_expr(const Expr& e)
{
    std::visit([&](const auto& node) { dump_expr_node(node); }, e.node);
}

void Dumper::dump_expr_node(const IntExpr& e)
{
    out_ << e.lexeme;
}

void Dumper::dump_expr_node(const FloatExpr& e)
{
    out_ << e.lexeme;
}

void Dumper::dump_expr_node(const BoolExpr& e)
{
    out_ << (e.value ? "true" : "false");
}

void Dumper::dump_expr_node(const StringExpr& e)
{
    out_ << e.lexeme;
}

void Dumper::dump_expr_node(const NameExpr& e)
{
    out_ << e.name;
}

void Dumper::dump_expr_node(const ScopedNameExpr& e)
{
    out_ << e.lhs << "::" << e.rhs;
}

void Dumper::dump_expr_node(const MemberExpr& e)
{
    dump_expr(*e.base);
    out_ << "." << e.member;
}

void Dumper::dump_expr_node(const IndexExpr& e)
{
    dump_expr(*e.base);
    out_ << "[";
    dump_expr(*e.index);
    out_ << "]";
}

void Dumper::dump_expr_node(const ArrayLiteralExpr& e)
{
    if (e.is_list)
    {
        out_ << "[";
        for (std::size_t i = 0; i < e.list_elements.size(); ++i)
        {
            if (i != 0)
            {
                out_ << ", ";
            }
            dump_expr(e.list_elements[i]);
        }
        out_ << "]";
        return;
    }
    out_ << "[";
    dump_expr(*e.value);
    out_ << "; " << e.count_lexeme << "]";
}

void Dumper::dump_expr_node(const GroupExpr& e)
{
    const bool redundant = group_parens_redundant(*e.inner);
    if (!redundant)
    {
        out_ << "(";
    }
    dump_expr(*e.inner);
    if (!redundant)
    {
        out_ << ")";
    }
}

void Dumper::dump_expr_node(const UnaryExpr& e)
{
    // Symbolic spelling (issue #383): the word forms (`bang`, ...) only
    // exist as diagnostic spellings and do not lex as operators, so the
    // canonical dump must use the source spelling to stay re-parseable.
    out_ << curlee::lexer::token_operator_spelling(e.op) << " ";
    dump_expr(*e.rhs);
}

void Dumper::dump_expr_node(const BinaryExpr& e)
{
    out_ << "(";
    dump_expr(*e.lhs);
    out_ << " " << curlee::lexer::token_operator_spelling(e.op) << " ";
    dump_expr(*e.rhs);
    out_ << ")";
}

void Dumper::dump_expr_node(const CallExpr& e)
{
    dump_expr(*e.callee);
    out_ << "(";
    for (std::size_t i = 0; i < e.args.size(); ++i)
    {
        dump_expr(e.args[i]);
        if (i + 1 < e.args.size())
        {
            out_ << ", ";
        }
    }
    out_ << ")";
}

void Dumper::dump_expr_node(const StructLiteralExpr& e)
{
    out_ << e.type_name << "{";
    for (std::size_t i = 0; i < e.fields.size(); ++i)
    {
        const auto& f = e.fields[i];
        out_ << " " << f.name << ": ";
        dump_expr(*f.value);
        if (i + 1 < e.fields.size())
        {
            out_ << ",";
        }
    }
    if (!e.fields.empty())
    {
        out_ << " ";
    }
    out_ << "}";
}

void Dumper::dump_expr_node(const PhysExpr& e)
{
    out_ << "phys<" << e.element_kind << ">(" << e.lexeme << ")";
}

void Dumper::dump_expr_node(const PhysReadExpr& e)
{
    dump_expr(*e.base);
    out_ << ".read()";
}

void Dumper::dump_expr_node(const PhysWriteExpr& e)
{
    dump_expr(*e.base);
    out_ << ".write(";
    dump_expr(*e.value);
    out_ << ")";
}

void Dumper::dump_expr_node(const PortIOExpr& e)
{
    out_ << e.op << "(";
    dump_expr(*e.port);
    if (e.value != nullptr)
    {
        out_ << ", ";
        dump_expr(*e.value);
    }
    out_ << ")";
}

void Dumper::dump_expr_node(const RuntimePhysReadExpr& e)
{
    out_ << e.op << "(";
    dump_expr(*e.addr);
    out_ << ")";
}

void Dumper::dump_expr_node(const RuntimePhysWriteExpr& e)
{
    out_ << e.op << "(";
    dump_expr(*e.addr);
    out_ << ", ";
    dump_expr(*e.value);
    out_ << ")";
}

void Dumper::dump_expr_node(const AddrOfExpr& e)
{
    out_ << "addr_of(";
    dump_expr(*e.target);
    out_ << ")";
}

void Dumper::dump_expr_node(const PtrOfExpr& e)
{
    out_ << "ptr_of(";
    dump_expr(*e.target);
    out_ << ")";
}

void Dumper::dump_expr_node(const PtrReadExpr& e)
{
    out_ << "ptr_read(";
    dump_expr(*e.base);
    out_ << ")";
}

void Dumper::dump_expr_node(const PtrAddrExpr& e)
{
    out_ << "ptr_addr(";
    dump_expr(*e.base);
    out_ << ")";
}

void Dumper::dump_expr_node(const RefArgExpr& e)
{
    out_ << "&" << (e.is_mut ? "mut " : "") << e.name;
}

void Dumper::dump_expr_node(const BoxNewExpr& e)
{
    out_ << "box_new::<" << e.element_name << ">(";
    dump_expr(*e.length);
    out_ << ", ";
    dump_expr(*e.initial);
    out_ << ")";
}

void Dumper::dump_expr_node(const TryExpr& e)
{
    out_ << "try(";
    dump_expr(*e.operand);
    out_ << ")";
}

void Dumper::dump_pred(const Pred& p)
{
    std::visit([&](const auto& node) { dump_pred_node(node); }, p.node);
}

void Dumper::dump_pred_node(const PredInt& p)
{
    out_ << p.lexeme;
}

void Dumper::dump_pred_node(const PredFloat& p)
{
    out_ << p.lexeme;
}

void Dumper::dump_pred_node(const PredString& p)
{
    out_ << p.lexeme;
}

void Dumper::dump_pred_node(const PredBool& p)
{
    out_ << (p.value ? "true" : "false");
}

void Dumper::dump_pred_node(const PredName& p)
{
    out_ << p.name;
}

void Dumper::dump_pred_node(const PredCall& p)
{
    out_ << p.callee << "(";
    for (std::size_t i = 0; i < p.args.size(); ++i)
    {
        if (i > 0)
        {
            out_ << ", ";
        }
        dump_pred(p.args[i]);
    }
    out_ << ")";
}

void Dumper::dump_pred_node(const PredGroup& p)
{
    const bool redundant = pred_group_parens_redundant(*p.inner);
    if (!redundant)
    {
        out_ << "(";
    }
    dump_pred(*p.inner);
    if (!redundant)
    {
        out_ << ")";
    }
}

void Dumper::dump_pred_node(const PredUnary& p)
{
    out_ << curlee::lexer::token_operator_spelling(p.op) << " ";
    dump_pred(*p.rhs);
}

void Dumper::dump_pred_node(const PredBinary& p)
{
    out_ << "(";
    dump_pred(*p.lhs);
    out_ << " " << curlee::lexer::token_operator_spelling(p.op) << " ";
    dump_pred(*p.rhs);
    out_ << ")";
}

void Dumper::dump_pred_node(const PredMember& p)
{
    dump_pred(*p.base);
    out_ << "." << p.field;
}

void Dumper::dump_pred_node(const PredIndex& p)
{
    out_ << p.array << "[";
    dump_pred(*p.index);
    out_ << "]";
}

void Dumper::dump_pred_node(const PredForall& p)
{
    out_ << "forall " << p.var << " in ";
    dump_pred(*p.lo);
    out_ << "..";
    dump_pred(*p.hi);
    out_ << ": ";
    dump_pred(*p.body);
}

void Dumper::dump_pred_node(const PredOld& p)
{
    out_ << "old(";
    dump_pred(*p.inner);
    out_ << ")";
}

} // namespace curlee::parser
