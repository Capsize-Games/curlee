// SPDX-License-Identifier: MIT
#pragma once

// AST pretty-printer, split out of parser.cpp (issue #327).
#include <cstddef>
#include <curlee/parser/ast.h>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace curlee::parser
{

class Dumper
{
  public:
    explicit Dumper(std::ostringstream& out) : out_(out) {}

    void dump_program(const Program& p)
    {
        for (const auto& imp : p.imports)
        {
            out_ << "import ";
            for (std::size_t i = 0; i < imp.path.size(); ++i)
            {
                out_ << imp.path[i];
                if (i + 1 < imp.path.size())
                {
                    out_ << ".";
                }
            }
            if (imp.alias.has_value())
            {
                out_ << " as " << *imp.alias;
            }
            out_ << ";\n";
        }

        const bool has_types = !p.structs.empty() || !p.enums.empty();
        const bool has_decls = has_types || !p.statics.empty();
        if (!p.imports.empty() && (has_decls || !p.functions.empty()))
        {
            out_ << "\n";
        }

        for (std::size_t i = 0; i < p.structs.size(); ++i)
        {
            dump_struct_decl(p.structs[i]);
            if (i + 1 < p.structs.size())
            {
                out_ << "\n";
            }
        }

        if (!p.structs.empty() && !p.enums.empty())
        {
            out_ << "\n";
        }

        for (std::size_t i = 0; i < p.enums.size(); ++i)
        {
            dump_enum_decl(p.enums[i]);
            if (i + 1 < p.enums.size())
            {
                out_ << "\n";
            }
        }

        if (has_types && !p.statics.empty())
        {
            out_ << "\n";
        }

        for (std::size_t i = 0; i < p.statics.size(); ++i)
        {
            dump_static_decl(p.statics[i]);
            if (i + 1 < p.statics.size())
            {
                out_ << "\n";
            }
        }

        if ((has_types || !p.statics.empty()) && !p.functions.empty())
        {
            out_ << "\n";
        }

        for (std::size_t i = 0; i < p.functions.size(); ++i)
        {
            dump_function(p.functions[i]);
            if (i + 1 < p.functions.size())
            {
                out_ << "\n";
            }
        }
    }

  private:
    std::ostringstream& out_;

    void dump_type(const TypeName& t)
    {
        if (t.is_capability)
        {
            out_ << "cap " << t.name;
            return;
        }
        if (t.is_array())
        {
            out_ << "[" << t.name << "; " << *t.array_len << "]";
            return;
        }
        out_ << t.name;
        if (t.type_arg.has_value())
        {
            out_ << "<" << *t.type_arg << ">";
        }
    }

    void dump_struct_decl(const StructDecl& s)
    {
        out_ << "struct " << s.name << " {";
        for (const auto& f : s.fields)
        {
            out_ << " " << f.name << ": ";
            dump_type(f.type);
            out_ << ";";
        }
        out_ << " }\n";
    }

    void dump_enum_decl(const EnumDecl& e)
    {
        out_ << "enum " << e.name << " {";
        for (const auto& v : e.variants)
        {
            out_ << " " << v.name;
            if (v.payload.has_value())
            {
                out_ << "(";
                dump_type(*v.payload);
                out_ << ")";
            }
            out_ << ";";
        }
        out_ << " }\n";
    }

    void dump_static_decl(const StaticVarDecl& s)
    {
        if (s.is_extern)
        {
            out_ << "extern ";
        }
        out_ << "static " << s.name << ": ";
        dump_type(s.type);
        out_ << " = ";
        dump_expr(s.value);
        for (const auto& inv : s.invariants)
        {
            out_ << " invariant ";
            dump_pred(inv);
        }
        out_ << ";\n";
    }

    void dump_function(const Function& f)
    {
        if (f.is_extern)
        {
            out_ << "extern fn " << f.name << "(";
        }
        else if (f.is_ghost)
        {
            out_ << "ghost fn " << f.name << "(";
        }
        else
        {
            out_ << "fn " << f.name << "(";
        }
        for (std::size_t i = 0; i < f.params.size(); ++i)
        {
            const auto& p = f.params[i];
            out_ << p.name << ": ";
            dump_type(p.type);
            if (p.refinement.has_value())
            {
                out_ << " where ";
                dump_pred(*p.refinement);
            }
            if (i + 1 < f.params.size())
            {
                out_ << ", ";
            }
        }
        out_ << ")";
        if (f.return_type.has_value())
        {
            out_ << " -> ";
            dump_type(*f.return_type);
        }

        if (!f.requires_clauses.empty() || !f.ensures.empty() ||
            !f.ghost_lets.empty() || f.fuel_bound.has_value() ||
            f.modifies.has_value())
        {
            out_ << " [";
            for (const auto& g : f.ghost_lets)
            {
                out_ << " ghost let " << g.name;
                if (g.type.has_value())
                {
                    out_ << ": ";
                    dump_type(*g.type);
                }
                out_ << " = ";
                dump_expr(g.value);
                out_ << ";";
            }
            for (const auto& r : f.requires_clauses)
            {
                out_ << " requires ";
                dump_pred(r);
                out_ << ";";
            }
            for (const auto& e : f.ensures)
            {
                out_ << " ensures ";
                dump_pred(e);
                out_ << ";";
            }
            if (f.fuel_bound.has_value())
            {
                out_ << " fuel ";
                dump_pred(*f.fuel_bound);
                out_ << ";";
            }
            if (f.modifies.has_value())
            {
                out_ << " modifies";
                const char* separator = " ";
                for (const auto& entry : *f.modifies)
                {
                    out_ << separator << entry.name;
                    separator = ", ";
                }
                out_ << ";";
            }
            out_ << " ]";
        }
        if (f.is_extern)
        {
            // Body-less declaration: dump as `extern fn ... ;` rather than a
            // synthesized empty block.
            out_ << " ;\n";
            return;
        }
        out_ << " ";
        dump_block(f.body);
    }

    void dump_block(const Block& b)
    {
        out_ << "{";
        for (const auto& s : b.stmts)
        {
            out_ << " ";
            dump_stmt(s);
        }
        out_ << " }";
    }

    void dump_stmt(const Stmt& s)
    {
        std::visit([&](const auto& node) { dump_stmt_node(node); }, s.node);
    }

    void dump_stmt_node(const LetStmt& s)
    {
        out_ << "let " << s.name << ": ";
        dump_type(s.type);
        if (s.refinement.has_value())
        {
            out_ << " where ";
            dump_pred(*s.refinement);
        }
        out_ << " = ";
        dump_expr(s.value);
        out_ << ";";
    }

    void dump_stmt_node(const GhostLetStmt& s)
    {
        out_ << "ghost let " << s.name;
        if (s.type.has_value())
        {
            out_ << ": ";
            dump_type(*s.type);
        }
        out_ << " = ";
        dump_expr(s.value);
        out_ << ";";
    }

    void dump_stmt_node(const ReturnStmt& s)
    {
        if (!s.value.has_value())
        {
            out_ << "return;";
            return;
        }

        out_ << "return ";
        dump_expr(*s.value);
        out_ << ";";
    }

    void dump_stmt_node(const AssignStmt& s)
    {
        out_ << s.name << " = ";
        dump_expr(s.value);
        out_ << ";";
    }

    void dump_stmt_node(const IndexAssignStmt& s)
    {
        out_ << s.name << "[";
        dump_expr(s.index);
        out_ << "]";
        if (!s.field.empty())
        {
            out_ << "." << s.field;
        }
        out_ << " = ";
        dump_expr(s.value);
        out_ << ";";
    }

    void dump_stmt_node(const ExprStmt& s)
    {
        dump_expr(s.expr);
        out_ << ";";
    }

    void dump_stmt_node(const BlockStmt& s) { dump_block(*s.block); }

    void dump_stmt_node(const UnsafeStmt& s)
    {
        out_ << "unsafe ";
        dump_block(*s.body);
    }

    void dump_stmt_node(const BreakStmt&) { out_ << "break;"; }

    void dump_stmt_node(const ContinueStmt&) { out_ << "continue;"; }

    void dump_stmt_node(const IfStmt& s)
    {
        out_ << "if (";
        dump_expr(s.cond);
        out_ << ") ";
        dump_block(*s.then_block);
        if (s.else_block != nullptr)
        {
            out_ << " else ";
            dump_block(*s.else_block);
        }
    }

    void dump_stmt_node(const WhileStmt& s)
    {
        out_ << "while (";
        dump_expr(s.cond);
        out_ << ") ";
        if (!s.invariants.empty() || s.decreases.has_value())
        {
            out_ << "[ ";
            for (const auto& inv : s.invariants)
            {
                out_ << "invariant ";
                dump_pred(inv);
                out_ << "; ";
            }
            if (s.decreases.has_value())
            {
                out_ << "decreases ";
                dump_pred(*s.decreases);
                out_ << "; ";
            }
            out_ << "] ";
        }
        dump_block(*s.body);
    }

    void dump_stmt_node(const MatchStmt& s)
    {
        out_ << "match (";
        dump_expr(s.value);
        out_ << ") {";
        for (const auto& arm : s.arms)
        {
            out_ << " " << arm.pattern.enum_name
                 << "::" << arm.pattern.variant_name;
            if (arm.pattern.payload_name.has_value())
            {
                out_ << "(" << *arm.pattern.payload_name << ")";
            }
            out_ << " => ";
            dump_block(*arm.body);
        }
        out_ << " }";
    }

    void dump_expr(const Expr& e)
    {
        std::visit([&](const auto& node) { dump_expr_node(node); }, e.node);
    }

    void dump_expr_node(const IntExpr& e) { out_ << e.lexeme; }
    void dump_expr_node(const FloatExpr& e) { out_ << e.lexeme; }
    void dump_expr_node(const BoolExpr& e)
    {
        out_ << (e.value ? "true" : "false");
    }
    void dump_expr_node(const StringExpr& e) { out_ << e.lexeme; }
    void dump_expr_node(const NameExpr& e) { out_ << e.name; }

    void dump_expr_node(const ScopedNameExpr& e)
    {
        out_ << e.lhs << "::" << e.rhs;
    }

    void dump_expr_node(const MemberExpr& e)
    {
        dump_expr(*e.base);
        out_ << "." << e.member;
    }

    void dump_expr_node(const IndexExpr& e)
    {
        dump_expr(*e.base);
        out_ << "[";
        dump_expr(*e.index);
        out_ << "]";
    }

    void dump_expr_node(const ArrayLiteralExpr& e)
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

    void dump_expr_node(const GroupExpr& e)
    {
        out_ << "(";
        dump_expr(*e.inner);
        out_ << ")";
    }

    void dump_expr_node(const UnaryExpr& e)
    {
        out_ << curlee::lexer::to_string(e.op) << " ";
        dump_expr(*e.rhs);
    }

    void dump_expr_node(const BinaryExpr& e)
    {
        out_ << "(";
        dump_expr(*e.lhs);
        out_ << " " << curlee::lexer::to_string(e.op) << " ";
        dump_expr(*e.rhs);
        out_ << ")";
    }

    void dump_expr_node(const CallExpr& e)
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

    void dump_expr_node(const StructLiteralExpr& e)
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

    void dump_expr_node(const PhysExpr& e)
    {
        out_ << "phys<" << e.element_kind << ">(" << e.lexeme << ")";
    }

    void dump_expr_node(const PhysReadExpr& e)
    {
        dump_expr(*e.base);
        out_ << ".read()";
    }

    void dump_expr_node(const PhysWriteExpr& e)
    {
        dump_expr(*e.base);
        out_ << ".write(";
        dump_expr(*e.value);
        out_ << ")";
    }

    void dump_expr_node(const PortIOExpr& e)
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

    void dump_expr_node(const RuntimePhysReadExpr& e)
    {
        out_ << e.op << "(";
        dump_expr(*e.addr);
        out_ << ")";
    }

    void dump_expr_node(const RuntimePhysWriteExpr& e)
    {
        out_ << e.op << "(";
        dump_expr(*e.addr);
        out_ << ", ";
        dump_expr(*e.value);
        out_ << ")";
    }

    void dump_expr_node(const AddrOfExpr& e)
    {
        out_ << "addr_of(";
        dump_expr(*e.target);
        out_ << ")";
    }

    void dump_expr_node(const RefArgExpr& e)
    {
        out_ << "&" << (e.is_mut ? "mut " : "") << e.name;
    }

    void dump_pred(const Pred& p)
    {
        std::visit([&](const auto& node) { dump_pred_node(node); }, p.node);
    }

    void dump_pred_node(const PredInt& p) { out_ << p.lexeme; }
    void dump_pred_node(const PredFloat& p) { out_ << p.lexeme; }
    void dump_pred_node(const PredBool& p)
    {
        out_ << (p.value ? "true" : "false");
    }
    void dump_pred_node(const PredName& p) { out_ << p.name; }

    void dump_pred_node(const PredCall& p)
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

    void dump_pred_node(const PredGroup& p)
    {
        out_ << "(";
        dump_pred(*p.inner);
        out_ << ")";
    }

    void dump_pred_node(const PredUnary& p)
    {
        out_ << curlee::lexer::to_string(p.op) << " ";
        dump_pred(*p.rhs);
    }

    void dump_pred_node(const PredBinary& p)
    {
        out_ << "(";
        dump_pred(*p.lhs);
        out_ << " " << curlee::lexer::to_string(p.op) << " ";
        dump_pred(*p.rhs);
        out_ << ")";
    }

    void dump_pred_node(const PredMember& p)
    {
        dump_pred(*p.base);
        out_ << "." << p.field;
    }

    void dump_pred_node(const PredIndex& p)
    {
        out_ << p.array << "[";
        dump_pred(*p.index);
        out_ << "]";
    }

    void dump_pred_node(const PredForall& p)
    {
        out_ << "forall " << p.var << " in ";
        dump_pred(*p.lo);
        out_ << "..";
        dump_pred(*p.hi);
        out_ << ": ";
        dump_pred(*p.body);
    }

    void dump_pred_node(const PredOld& p)
    {
        out_ << "old(";
        dump_pred(*p.inner);
        out_ << ")";
    }
};

} // namespace curlee::parser
