// SPDX-License-Identifier: Apache-2.0
#pragma once

// AST pretty-printer, split out of parser.cpp (issue #327).
#include <curlee/parser/ast.h>
#include <sstream>

namespace curlee::parser
{

/** @brief Renders a parsed program back to canonical Curlee source text. */
class Dumper
{
  public:
    explicit Dumper(std::ostringstream& out) : out_(out) {}

    void dump_program(const Program& p);

  private:
    std::ostringstream& out_;

    // Top-level sections, in emission order.
    void dump_imports(const Program& p);
    void dump_interfaces(const Program& p);
    void dump_interface_entry(const Function& f);
    void dump_struct_decls(const Program& p);
    void dump_enum_decls(const Program& p);
    void dump_state_decls(const Program& p);
    void dump_state_decl(const StateDecl& s);
    void dump_static_decls(const Program& p);
    void dump_functions(const Program& p);
    void dump_equiv_decls(const Program& p);
    void dump_equiv_decl(const EquivDecl& e);

    void dump_type(const TypeName& t);
    void dump_struct_decl(const StructDecl& s);
    void dump_enum_decl(const EnumDecl& e);
    void dump_interface_decl(const InterfaceDecl& i);
    void dump_static_decl(const StaticVarDecl& s);

    void dump_function(const Function& f);
    void dump_function_header(const Function& f);
    void dump_function_params(const Function& f);
    void dump_function_contract(const Function& f);

    void dump_block(const Block& b);

    void dump_stmt(const Stmt& s);
    void dump_stmt_node(const LetStmt& s);
    void dump_stmt_node(const GhostLetStmt& s);
    void dump_stmt_node(const ReturnStmt& s);
    void dump_stmt_node(const AssignStmt& s);
    void dump_stmt_node(const IndexAssignStmt& s);
    void dump_stmt_node(const ExprStmt& s);
    void dump_stmt_node(const BlockStmt& s);
    void dump_stmt_node(const UnsafeStmt& s);
    void dump_stmt_node(const BreakStmt& s);
    void dump_stmt_node(const ContinueStmt& s);
    void dump_stmt_node(const IfStmt& s);
    void dump_stmt_node(const WhileStmt& s);
    void dump_stmt_node(const MatchStmt& s);

    void dump_expr(const Expr& e);
    void dump_expr_node(const IntExpr& e);
    void dump_expr_node(const FloatExpr& e);
    void dump_expr_node(const BoolExpr& e);
    void dump_expr_node(const StringExpr& e);
    void dump_expr_node(const NameExpr& e);
    void dump_expr_node(const ScopedNameExpr& e);
    void dump_expr_node(const MemberExpr& e);
    void dump_expr_node(const IndexExpr& e);
    void dump_expr_node(const ArrayLiteralExpr& e);
    void dump_expr_node(const GroupExpr& e);
    void dump_expr_node(const UnaryExpr& e);
    void dump_expr_node(const BinaryExpr& e);
    void dump_expr_node(const CallExpr& e);
    void dump_expr_node(const StructLiteralExpr& e);
    void dump_expr_node(const PhysExpr& e);
    void dump_expr_node(const PhysReadExpr& e);
    void dump_expr_node(const PhysWriteExpr& e);
    void dump_expr_node(const PortIOExpr& e);
    void dump_expr_node(const RuntimePhysReadExpr& e);
    void dump_expr_node(const RuntimePhysWriteExpr& e);
    void dump_expr_node(const AddrOfExpr& e);
    void dump_expr_node(const PtrOfExpr& e);
    void dump_expr_node(const PtrReadExpr& e);
    void dump_expr_node(const PtrAddrExpr& e);
    void dump_expr_node(const RefArgExpr& e);
    void dump_expr_node(const BoxNewExpr& e);
    void dump_expr_node(const TryExpr& e);

    void dump_pred(const Pred& p);
    void dump_pred_node(const PredInt& p);
    void dump_pred_node(const PredFloat& p);
    void dump_pred_node(const PredBool& p);
    void dump_pred_node(const PredString& p);
    void dump_pred_node(const PredName& p);
    void dump_pred_node(const PredCall& p);
    void dump_pred_node(const PredGroup& p);
    void dump_pred_node(const PredUnary& p);
    void dump_pred_node(const PredBinary& p);
    void dump_pred_node(const PredMember& p);
    void dump_pred_node(const PredIndex& p);
    void dump_pred_node(const PredForall& p);
    void dump_pred_node(const PredOld& p);
};

} // namespace curlee::parser
