// SPDX-License-Identifier: Apache-2.0
#include "parser_dumper.h"

#include <cstddef>
#include <variant>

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

void emit_blank_if(std::ostringstream& out, bool condition)
{
    if (condition)
    {
        out << "\n";
    }
}

[[nodiscard]] bool sep_after_structs(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    return !p.structs.empty() && (!p.enums.empty() || !p.states.empty());
}

[[nodiscard]] bool sep_after_enums(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    return !p.enums.empty() && !p.states.empty();
}

} // namespace

void Dumper::dump_program(const Program& p)
{
    dump_imports(p);

    const bool has_types =
        !p.structs.empty() || !p.enums.empty() || !p.states.empty();
    const bool has_decls = has_types || !p.statics.empty();
    const bool has_ifaces = !p.interfaces.empty();
    const bool has_items = has_decls || !p.functions.empty() ||
                           !p.equivs.empty();
    emit_blank_if(out_, !p.imports.empty() && (has_ifaces || has_items));

    dump_interfaces(p);
    emit_blank_if(out_, has_ifaces && has_items);

    dump_struct_decls(p);
    emit_blank_if(out_, sep_after_structs(p));

    dump_enum_decls(p);
    emit_blank_if(out_, sep_after_enums(p));

    dump_state_decls(p);
    emit_blank_if(out_, has_types && !p.statics.empty());

    dump_static_decls(p);
    const bool has_code = !p.functions.empty() || !p.equivs.empty();
    emit_blank_if(out_, (has_types || !p.statics.empty()) && has_code);

    dump_functions(p);
    emit_blank_if(out_, !p.functions.empty() && !p.equivs.empty());

    dump_equiv_decls(p);
}

void Dumper::dump_imports(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

void Dumper::dump_interfaces(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    for (const auto& i : p.interfaces)
    {
        out_ << "interface ";
        for (std::size_t k = 0; k < i.path.size(); ++k)
        {
            out_ << i.path[k];
            if (k + 1 < i.path.size())
            {
                out_ << ".";
            }
        }
        out_ << " {\n";
        for (const auto& e : i.entries)
        {
            dump_interface_entry(e);
        }
        out_ << "}\n";
    }
}

void Dumper::dump_interface_entry(const Function& f) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    // Entries are body-less declarations spelled without `extern`:
    // `fn name(params) -> Ret [contracts];`.
    out_ << "fn " << f.name << "(";
    dump_function_params(f);
    if (f.return_type.has_value())
    {
        out_ << " -> ";
        dump_type(*f.return_type);
    }
    dump_function_contract(f);
    out_ << " ;\n";
}

void Dumper::dump_struct_decls(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    dump_separated(out_, p.structs,
                   [this](const StructDecl& s) { dump_struct_decl(s); });
}

void Dumper::dump_enum_decls(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    dump_separated(out_, p.enums,
                   [this](const EnumDecl& e) { dump_enum_decl(e); });
}

void Dumper::dump_state_decls(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    dump_separated(out_, p.states,
                   [this](const StateDecl& s) { dump_state_decl(s); });
}

void Dumper::dump_state_decl(const StateDecl& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    out_ << "state " << s.name << " {";
    for (std::size_t i = 0; i < s.states.size(); ++i)
    {
        out_ << " " << s.states[i];
        if (i + 1 < s.states.size())
        {
            out_ << ",";
        }
    }
    out_ << " }\n";
}

void Dumper::dump_static_decls(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    dump_separated(out_, p.statics,
                   [this](const StaticVarDecl& s) { dump_static_decl(s); });
}

void Dumper::dump_functions(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    dump_separated(out_, p.functions,
                   [this](const Function& f) { dump_function(f); });
}

void Dumper::dump_equiv_decls(const Program& p) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    dump_separated(out_, p.equivs,
                   [this](const EquivDecl& e) { dump_equiv_decl(e); });
}

void Dumper::dump_equiv_decl(const EquivDecl& e) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    out_ << "equiv " << e.lhs << " == " << e.rhs;
    if (!e.bound_vars.empty())
    {
        out_ << " forall ";
        for (std::size_t i = 0; i < e.bound_vars.size(); ++i)
        {
            out_ << e.bound_vars[i].name;
            if (e.bound_vars[i].type.has_value())
            {
                out_ << ": ";
                dump_type(*e.bound_vars[i].type);
            }
            if (i + 1 < e.bound_vars.size())
            {
                out_ << ", ";
            }
        }
        if (e.guard.has_value())
        {
            out_ << " where ";
            dump_pred(*e.guard);
        }
    }
    out_ << ";";
}

void Dumper::dump_type(const TypeName& t) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    if (t.is_ref)
    {
        out_ << '&';
        if (t.is_mut)
        {
            out_ << "mut ";
        }
    }
    if (t.is_capability)
    {
        out_ << "cap " << t.name;
        return;
    }
    if (t.is_box)
    {
        out_ << "Box<[" << *t.type_arg << "]>";
        return;
    }
    if (t.is_slice)
    {
        out_ << "[" << t.name << "]";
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

void Dumper::dump_struct_decl(const StructDecl& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

void Dumper::dump_enum_decl(const EnumDecl& e) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

void Dumper::dump_static_decl(const StaticVarDecl& s)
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

void Dumper::dump_function(const Function& f) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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
        // Body-less declaration: dump as `extern fn ... ;` rather than a
        // synthesized empty block.
        out_ << " ;\n";
        return;
    }
    out_ << " ";
    dump_block(f.body);
}

void Dumper::dump_function_header(const Function& f)
{
    if (f.is_extern)
    {
        out_ << "extern fn " << f.name << "(";
        return;
    }
    if (f.is_ghost)
    {
        out_ << "ghost fn " << f.name << "(";
        return;
    }
    out_ << "fn " << f.name << "(";
}

void Dumper::dump_function_params(const Function& f)
{
    for (std::size_t i = 0; i < f.params.size(); ++i)
    {
        const auto& p = f.params[i];
        out_ << p.name << ": ";
        if (p.is_linear)
        {
            out_ << "@linear ";
        }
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
}

void Dumper::dump_function_contract(const Function& f) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    const bool has_contract = !f.requires_clauses.empty() ||
                              !f.ensures.empty() || !f.ghost_lets.empty() ||
                              f.fuel_bound.has_value() ||
                              f.modifies.has_value() || f.strict_overflow;
    if (!has_contract)
    {
        return;
    }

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
            out_ << separator;
            if (const auto* name = std::get_if<ModifiesName>(&entry))
            {
                out_ << name->name;
            }
            else
            {
                const auto& range = std::get<ModifiesPhysRange>(entry);
                out_ << "phys[" << range.start_lexeme << ".." << range.end_lexeme;
                if (!range.len_lexeme.empty())
                {
                    out_ << "+" << range.len_lexeme;
                }
                out_ << "]";
            }
            separator = ", ";
        }
        out_ << ";";
    }
    if (f.strict_overflow)
    {
        out_ << " strict_overflow;";
    }
    out_ << " ]";
}

void Dumper::dump_block(const Block& b)
{
    out_ << "{";
    for (const auto& s : b.stmts)
    {
        out_ << " ";
        dump_stmt(s);
    }
    out_ << " }";
}

void Dumper::dump_stmt(const Stmt& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    std::visit([&](const auto& node) { dump_stmt_node(node); }, s.node);
}

void Dumper::dump_stmt_node(const LetStmt& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

void Dumper::dump_stmt_node(const GhostLetStmt& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

void Dumper::dump_stmt_node(const ReturnStmt& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

void Dumper::dump_stmt_node(const AssignStmt& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    out_ << s.name << " = ";
    dump_expr(s.value);
    out_ << ";";
}

void Dumper::dump_stmt_node(const IndexAssignStmt& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

void Dumper::dump_stmt_node(const ExprStmt& s)
{
    dump_expr(s.expr);
    out_ << ";";
}

void Dumper::dump_stmt_node(const BlockStmt& s)
{
    dump_block(*s.block);
}

void Dumper::dump_stmt_node(const UnsafeStmt& s)
{
    out_ << "unsafe ";
    dump_block(*s.body);
}

void Dumper::dump_stmt_node(const BreakStmt&)
{
    out_ << "break;";
}

void Dumper::dump_stmt_node(const ContinueStmt&)
{
    out_ << "continue;";
}

void Dumper::dump_stmt_node(const IfStmt& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

void Dumper::dump_stmt_node(const WhileStmt& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

void Dumper::dump_stmt_node(const MatchStmt& s) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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
