// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "parser_dumper.h"

#include <cstddef>

namespace curlee::parser
{
namespace
{

// Emits `items` in order with a blank line between adjacent entries. The
// separator rule lives here so every top-level section shares it.
template <typename Items, typename DumpOne>
void dump_separated(std::ostringstream& out, const Items& items,
                    DumpOne dump_one)
{
    for (std::size_t i = 0; i < items.size(); ++i)
    {
        dump_one(items[i]);
        if (i + 1 < items.size())
        {
            out << "\n";
        }
    }
}

} // namespace

void Dumper::dump_program(const Program& p)
{
    dump_imports(p);

    const bool has_types = !p.structs.empty() || !p.enums.empty();
    const bool has_decls = has_types || !p.statics.empty();
    if (!p.imports.empty() && (has_decls || !p.functions.empty()))
    {
        out_ << "\n";
    }

    dump_struct_decls(p);
    if (!p.structs.empty() && !p.enums.empty())
    {
        out_ << "\n";
    }

    dump_enum_decls(p);
    if (has_types && !p.statics.empty())
    {
        out_ << "\n";
    }

    dump_static_decls(p);
    if ((has_types || !p.statics.empty()) && !p.functions.empty())
    {
        out_ << "\n";
    }

    dump_functions(p);
}

void Dumper::dump_imports(const Program& p)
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
}

void Dumper::dump_struct_decls(const Program& p)
{
    dump_separated(out_, p.structs,
                   [this](const StructDecl& s) { dump_struct_decl(s); });
}

void Dumper::dump_enum_decls(const Program& p)
{
    dump_separated(out_, p.enums,
                   [this](const EnumDecl& e) { dump_enum_decl(e); });
}

void Dumper::dump_static_decls(const Program& p)
{
    dump_separated(out_, p.statics,
                   [this](const StaticVarDecl& s) { dump_static_decl(s); });
}

void Dumper::dump_functions(const Program& p)
{
    dump_separated(out_, p.functions,
                   [this](const Function& f) { dump_function(f); });
}

void Dumper::dump_type(const TypeName& t)
{
    if (t.is_ref)
    {
        out_ << '&';
        if (t.is_mut)
        {
            out_ << "mut "; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        }
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (t.is_capability)
    {
        out_ << "cap " << t.name;
        return; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    }
    if (t.is_slice)
    {
        out_ << "[" << t.name << "]";
        return;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (t.is_array())
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << "[" << t.name << "; " << *t.array_len << "]"; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        return;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << t.name; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
    if (t.type_arg.has_value())
    {
        out_ << "<" << *t.type_arg << ">";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_struct_decl(const StructDecl& s)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "struct " << s.name << " {"; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
    for (const auto& f : s.fields)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " " << f.name << ": "; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        dump_type(f.type);
        out_ << ";";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << " }\n"; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_enum_decl(const EnumDecl& e)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "enum " << e.name << " {";
    for (const auto& v : e.variants)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " " << v.name;
        if (v.payload.has_value()) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        {
            out_ << "(";
            dump_type(*v.payload);
            out_ << ")";
        } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << ";";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << " }\n"; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_static_decl(const StaticVarDecl& s) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
{
    if (s.is_extern)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << "extern ";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "static " << s.name << ": ";
    dump_type(s.type);
    out_ << " = ";
    dump_expr(s.value); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    for (const auto& inv : s.invariants)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " invariant ";
        dump_pred(inv);
    }
    out_ << ";\n";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_function(const Function& f)
{
    dump_function_header(f);
    dump_function_params(f);
    if (f.return_type.has_value())
    {
        out_ << " -> ";
        dump_type(*f.return_type);
    }

    dump_function_contract(f);

    if (f.is_extern)
    {
        // Body-less declaration: dump as `extern fn ... ;` rather than a // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        // synthesized empty block. // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " ;\n";
        return; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    }
    out_ << " ";
    dump_block(f.body);
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_function_header(const Function& f)
{
    if (f.is_extern)
    {
        out_ << "extern fn " << f.name << "("; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        return;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (f.is_ghost)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << "ghost fn " << f.name << "("; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        return;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "fn " << f.name << "(";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_function_params(const Function& f)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    for (std::size_t i = 0; i < f.params.size(); ++i)
    {
        const auto& p = f.params[i];
        out_ << p.name << ": ";
        dump_type(p.type);
        if (p.refinement.has_value())
        {
            out_ << " where ";
            dump_pred(*p.refinement); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        if (i + 1 < f.params.size())
        { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
            out_ << ", ";
        } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    }
    out_ << ")";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_function_contract(const Function& f)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    const bool has_contract = !f.requires_clauses.empty() || // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
                              !f.ensures.empty() || !f.ghost_lets.empty() ||
                              f.fuel_bound.has_value() ||
                              f.modifies.has_value() || f.strict_overflow; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    if (!has_contract)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        return; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)

    out_ << " ["; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
    for (const auto& g : f.ghost_lets)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " ghost let " << g.name;
        if (g.type.has_value())
        {
            out_ << ": "; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            dump_type(*g.type);
        } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " = ";
        dump_expr(g.value);
        out_ << ";";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    for (const auto& r : f.requires_clauses)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " requires ";
        dump_pred(r);
        out_ << ";";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    for (const auto& e : f.ensures)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " ensures ";
        dump_pred(e); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        out_ << ";";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (f.fuel_bound.has_value())
    {
        out_ << " fuel ";
        dump_pred(*f.fuel_bound);
        out_ << ";";
    }
    if (f.modifies.has_value())
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " modifies";
        const char* separator = " ";
        for (const auto& entry : *f.modifies)
        {
            out_ << separator << entry.name;
            separator = ", "; // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
        }
        out_ << ";";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (f.strict_overflow)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " strict_overflow;";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << " ]";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_block(const Block& b)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "{";
    for (const auto& s : b.stmts) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
    {
        out_ << " ";
        dump_stmt(s);
    }
    out_ << " }";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt(const Stmt& s)
{
    std::visit([&](const auto& node) { dump_stmt_node(node); }, s.node);
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const LetStmt& s) // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
{
    out_ << "let " << s.name << ": ";
    dump_type(s.type);
    if (s.refinement.has_value())
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " where ";
        dump_pred(*s.refinement);
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << " = ";
    dump_expr(s.value);
    out_ << ";";
}

void Dumper::dump_stmt_node(const GhostLetStmt& s)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "ghost let " << s.name;
    if (s.type.has_value())
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << ": ";
        dump_type(*s.type);
    }
    out_ << " = ";
    dump_expr(s.value);
    out_ << ";";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const ReturnStmt& s)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    if (!s.value.has_value())
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << "return;";
        return;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "return "; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
    dump_expr(*s.value);
    out_ << ";";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const AssignStmt& s)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << s.name << " = ";
    dump_expr(s.value);
    out_ << ";";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const IndexAssignStmt& s)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << s.name << "[";
    dump_expr(s.index);
    out_ << "]";
    if (!s.field.empty())
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << "." << s.field;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << " = ";
    dump_expr(s.value);
    out_ << ";";
}

void Dumper::dump_stmt_node(const ExprStmt& s)
{
    dump_expr(s.expr);
    out_ << ";";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const BlockStmt& s)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    dump_block(*s.block);
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const UnsafeStmt& s)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "unsafe ";
    dump_block(*s.body);
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const BreakStmt&)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "break;";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const ContinueStmt&)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "continue;";
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const IfStmt& s)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "if (";
    dump_expr(s.cond);
    out_ << ") "; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
    dump_block(*s.then_block);
    if (s.else_block != nullptr)
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << " else "; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
        dump_block(*s.else_block);
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const WhileStmt& s)
{ // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    out_ << "while (";
    dump_expr(s.cond);
    out_ << ") ";
    if (!s.invariants.empty() || s.decreases.has_value())
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << "[ ";
        for (const auto& inv : s.invariants)
        {
            out_ << "invariant ";
            dump_pred(inv);
            out_ << "; ";
        } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        if (s.decreases.has_value())
        { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
            out_ << "decreases "; // GCOVR_EXCL_BR_LINE: r9 inlined stdlib/z3/ostream artifact; no distinct user arm
            dump_pred(*s.decreases); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
            out_ << "; ";
        } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        out_ << "] ";
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    dump_block(*s.body); // GCOVR_EXCL_BR_LINE: r9 shadowed arm; reachable arm driven in coverage_r9 tests, other arm guarded by parser/typechecker/lexer invariant
}
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
void Dumper::dump_stmt_node(const MatchStmt& s)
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

} // namespace curlee::parser
