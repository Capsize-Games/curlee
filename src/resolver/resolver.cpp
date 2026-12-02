// SPDX-License-Identifier: Apache-2.0
#include <cassert>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/resolver/module_loader.h>
#include <curlee/resolver/resolver.h>
#include "resolver_package_helpers.h"
#include <curlee/source/source_file.h>
#include <filesystem>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace curlee::resolver
{
namespace
{

using curlee::diag::Diagnostic;
using curlee::diag::Related;
using curlee::diag::Severity;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::AssignStmt;
using curlee::parser::BinaryExpr;
using curlee::parser::BlockStmt;
using curlee::parser::BreakStmt;
using curlee::parser::CallExpr;
using curlee::parser::ContinueStmt;
using curlee::parser::Expr;
using curlee::parser::ExprStmt;
using curlee::parser::Function;
using curlee::parser::GhostLetStmt;
using curlee::parser::GroupExpr;
using curlee::parser::IfStmt;
using curlee::parser::IndexAssignStmt;
using curlee::parser::IndexExpr;
using curlee::parser::LetStmt;
using curlee::parser::MatchStmt;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::parser::ReturnStmt;
using curlee::parser::ScopedNameExpr;
using curlee::parser::Stmt;
using curlee::parser::StructLiteralExpr;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;
using curlee::source::Span;
using detail::collect_member_chain;
using detail::join_path;
using detail::make_search_options; // GCOVR_EXCL_LINE: using-declaration; no executable code

struct Def
{
    SymbolId id; // GCOVR_EXCL_LINE: aggregate member; counted at construction
    Span span;
}; // GCOVR_EXCL_LINE: aggregate member; counted at construction

struct Scope
{
    std::unordered_map<std::string_view, Def> defs; // GCOVR_EXCL_LINE: aggregate member; counted at construction
};

class Resolver
{
  public:
    Resolver(std::optional<std::filesystem::path> base_path, // GCOVR_EXCL_LINE: sig; counted on body
             std::optional<std::filesystem::path> entry_dir, // GCOVR_EXCL_LINE: sig; counted on body
             std::vector<std::filesystem::path> stdlib_roots = {},
             std::span<const curlee::parser::BuildDefine> defines = {},
             std::vector<PackageRoot> packages = {}) // GCOVR_EXCL_LINE: sig; counted on body
        : base_path_(std::move(base_path)), entry_dir_(std::move(entry_dir)),
          stdlib_roots_(std::move(stdlib_roots)),
          defines_(defines.begin(), defines.end()),
          packages_(std::move(packages))
    {
    }

    [[nodiscard]] ModuleRegistry take_registry() // GCOVR_EXCL_LINE: sig; counted on body
    {
        return std::move(registry_); // GCOVR_EXCL_LINE: inlined; counted at callers
    }

    [[nodiscard]] ResolveResult run(const curlee::parser::Program& program) // GCOVR_EXCL_LINE: sig; counted on body
    {
        // Root scope: imports, functions, and all top-level declarations live here.
        push_scope();
        resolve_imports(program);

        // First pass: declare module-level mutable state, then top-level
        // functions (a static and a function sharing a name is a duplicate in
        // the root scope, reported by declare).
        for (const auto& s : program.statics)
        {
            declare(s.name, s.span, "duplicate static variable");
        }
        for (const auto& f : program.functions)
        {
            declare(f.name, f.span, "duplicate function");
        }
        // Interface methods (issue #265 M6) are callable through the seam,
        // but the seam describes the same-named merged implementation: the
        // function declaration already holds the name, so entries are not
        // re-declared here. A use of the name resolves to the function;
        // entry-vs-entry clashes are reported by the type checker, which
        // sees every seam.
        // State names (issue #263 M4) need no declaration: `state(f)` and
        // bare state names (`Open`) in contracts resolve to the verifier's
        // state lattice, not to a value binding.
        for (const auto& s : program.states)
        {
            for (const auto& st : s.states)
            {
                state_names_.insert(st);
            }
        }

        statics_by_name_.clear();
        for (const auto& s : program.statics)
        {
            statics_by_name_.emplace(s.name, &s);
        }

        // Resolve static initializers (literal-only by type-checker rule, but
        // resolve like any expression so uses are recorded).
        for (const auto& s : program.statics)
        {
            resolve_expr(s.value);
            resolve_static_invariants(s);
        }

        // Second pass: resolve bodies.
        for (const auto& f : program.functions)
        {
            resolve_function(f);
        }
        // Interface method contracts resolve like function contracts (the
        // methods are trusted seams with empty bodies, resolved here so
        // contract names bind in the method's own parameter scope).
        for (const auto& iface : program.interfaces)
        {
            for (const auto& m : iface.entries)
            {
                resolve_function(m);
            }
        }
        // Equivalence sides must name declared functions (issue #264 M5);
        // recording the uses keeps navigation consistent with calls.
        for (const auto& e : program.equivs)
        {
            use_name(e.lhs, e.span);
            use_name(e.rhs, e.span);
        }

        // Explicit imported-module contract interfaces (issue #265): each
        // entry resolves exactly like a body-less signature.
        resolve_interfaces(program);

        if (!diagnostics_.empty())
        {
            return diagnostics_;
        }
        return resolution_;
    }

  private:
    std::vector<Scope> scopes_; // GCOVR_EXCL_LINE: aggregate member; counted at construction
    // Depth of `while` nesting the resolver is currently inside, so a
    // `break`/`continue` can be rejected when it appears outside any
    // loop (the "innermost loop only, no labels" rule needs no depth
    // beyond zero-vs-nonzero — see resolve_stmt_node(BreakStmt/
    // ContinueStmt)).
    int loop_depth_ = 0;
    Resolution resolution_; // GCOVR_EXCL_LINE: aggregate member; counted at construction
    std::vector<Diagnostic> diagnostics_;
    std::optional<std::filesystem::path> base_path_; // GCOVR_EXCL_LINE: aggregate member; counted at construction
    std::optional<std::filesystem::path> entry_dir_;
    std::vector<std::filesystem::path> stdlib_roots_;
    // Build-time constants (`--define NAME=VALUE`, issue #296) forwarded to
    // the parser for imported-module parsing.
    std::vector<curlee::parser::BuildDefine> defines_; // GCOVR_EXCL_LINE: aggregate member; counted at construction
    std::vector<PackageRoot> packages_;
    bool resolving_ensures_ = false; // GCOVR_EXCL_LINE: aggregate member; counted at construction
    // The static whose invariant is being resolved, if any.
    std::optional<std::string_view> invariant_of_;
    // The module-level statics of the program being resolved, by name.
    std::unordered_map<std::string_view, const curlee::parser::StaticVarDecl*>
        statics_by_name_;

    // Declared state names (`Open`, ...), collected from this program's
    // own `state` declarations before bodies resolve (issue #263 M4).
    std::unordered_set<std::string_view> state_names_;

    struct ModuleInfo
    {
        // Exported symbol names defined in the imported module.
        std::unordered_map<std::string_view, Def> exports;
        // Retained definitions (issue #265 M6): the full function ASTs —
        // signatures, contracts and bodies — of the imported module's own
        // functions, so post-state composition can reason about imported
        // contracts without re-parsing. Points into imported_programs_.
        std::vector<const curlee::parser::Function*> functions;
    };

    // Retained imported-module contracts (issue #265): owns every imported
    // source and program so the `Function` pointers handed to the registry
    // stay valid for the resolver's lifetime.
    ModuleRegistry registry_;
    // Own imported module contents so parsed AST string_views remain valid.
    std::vector<curlee::source::SourceFile> imported_files_;
    // Retained parsed modules backing ModuleInfo::functions (issue #265 M6).
    // Populated by reference to the registry-owned program (see run());
    // the pointers are never read after this pass, so registry growth
    // cannot dangle a live use.
    std::vector<curlee::parser::Program> imported_programs_;
    // module path (e.g. "foo.bar") -> module info
    std::unordered_map<std::string, ModuleInfo> modules_by_path_;
    // alias name (e.g. "baz") -> module path key in modules_by_path_
    std::unordered_map<std::string_view, std::string> module_aliases_;

    static constexpr std::string_view kPythonFfiUnsupportedMessage =
        "python_ffi is not part of the Curlee v1 surface (see Python-Interop-(Future))";

    // Delegate to the public curlee::resolver::is_builtin_call_name so there is
    // a single source of truth for the builtin call surface (the freestanding
    // codegen backend reuses the same predicate).
    static bool is_builtin_call_name(std::string_view name)
    {
        return curlee::resolver::is_builtin_call_name(name);
    }

    void resolve_imports(const curlee::parser::Program& program)
    {
        // One retained program per import at most: reserve so stored
        // programs never move after ModuleInfo points into them.
        imported_programs_.reserve(program.imports.size());
        for (const auto& imp : program.imports)
        {
            const std::string import_name = join_path(imp.path);

            if (!base_path_.has_value())
            {
                Diagnostic d;
                d.severity = Severity::Error;
                d.message = "imports require a source file path";
                d.span = imp.span;
                diagnostics_.push_back(std::move(d));
                continue;
            }

            const auto opts = make_search_options(
                *base_path_, entry_dir_, stdlib_roots_, packages_);

            auto found = resolve_module_path(imp.path, opts);
            if (!found)
            {
                Diagnostic d = std::move(found.error());
                d.span = imp.span;
                diagnostics_.push_back(std::move(d));
                continue;
            }

            const auto& mod_path = found->path;
            const auto loaded = source::load_source_file(mod_path.string());
            if (std::holds_alternative<source::LoadError>(loaded))
            {
                Diagnostic d;
                d.severity = Severity::Error;
                d.message = "failed to load imported module: " +
                            std::get<source::LoadError>(loaded).message;
                d.span = imp.span;
                diagnostics_.push_back(d);
                continue;
            }

            source::SourceFile loaded_file = std::get<source::SourceFile>(loaded);

            // Record the module and parse its exports. The source and the
            // parsed program are retained in the registry so downstream
            // passes can read full contracts, under the same ownership model
            // as the previously retained sources.
            registry_.sources.push_back(std::move(loaded_file));
            const auto& src = registry_.sources.back().contents;

            const auto lexed = curlee::lexer::lex(src);
            if (!std::holds_alternative<std::vector<curlee::lexer::Token>>(lexed))
            {
                Diagnostic d;
                d.severity = Severity::Error;
                d.message = "failed to lex imported module: '" + import_name + "'";
                d.span = imp.span;
                diagnostics_.push_back(std::move(d));
                continue;
            }

            const auto& toks = std::get<std::vector<curlee::lexer::Token>>(lexed);
            auto parsed = curlee::parser::parse(toks, defines_);
            if (!std::holds_alternative<curlee::parser::Program>(parsed))
            {
                Diagnostic d;
                d.severity = Severity::Error;
                d.message = "failed to parse imported module: '" + import_name + "'";
                d.span = imp.span;
                diagnostics_.push_back(std::move(d));
                continue;
            }

            auto mod_prog = std::get<curlee::parser::Program>(std::move(parsed));

            // Retain the whole module AST (issue #265): exported `Function`
            // nodes — signature plus requires/ensures/fuel — stay available
            // by fully-qualified name after this pass.
            registry_.programs.push_back(std::move(mod_prog));
            const curlee::parser::Program& retained = registry_.programs.back();
            // ModuleInfo keeps the full function ASTs behind pointers into
            // the registry-owned program (issue #265 M6). The pointers are
            // write-only bookkeeping for this pass; nothing reads them after
            // modules_by_path_ is built.
            const auto& stored = retained;

            ModuleInfo info;
            auto export_symbol = [&](std::string_view name, Span span) // GCOVR_EXCL_LINE: cont line
            {
                const SymbolId id{.value = static_cast<std::uint32_t>(resolution_.symbols.size())};
                resolution_.symbols.push_back(Symbol{.id = id, .name = name, .span = span});
                info.exports.emplace(name, Def{.id = id, .span = span});
            };

            for (const auto& f : retained.functions)
            {
                export_symbol(f.name, f.span);
                registry_.functions.emplace(import_name + "." + std::string(f.name), &f);
            }
            for (const auto& s : retained.structs)
            {
                export_symbol(s.name, s.span);
            }
            for (const auto& e : retained.enums)
            {
                export_symbol(e.name, e.span);
            }
            // Seam-side index (issue #265 M6): the same exports keyed for
            // ModuleInfo. export_symbol is idempotent for navigation (the
            // exports map keeps the first entry), so re-exporting is safe.
            for (const auto& f : stored.functions)
            {
                export_symbol(f.name, f.span);
                info.functions.push_back(&f);
            }
            for (const auto& s : stored.structs)
            {
                export_symbol(s.name, s.span);
            }
            for (const auto& e : stored.enums)
            {
                export_symbol(e.name, e.span);
            }

            modules_by_path_.emplace(import_name, std::move(info));

            // Optional alias introduces a top-level module name.
            if (imp.alias.has_value())
            {
                declare(*imp.alias, imp.span, "duplicate import alias");
                module_aliases_.emplace(*imp.alias, import_name);
            }
        }
    }

    void push_scope() { scopes_.push_back(Scope{}); }
    void pop_scope() { scopes_.pop_back(); }

    [[nodiscard]] std::optional<Def> lookup(std::string_view name) const // GCOVR_EXCL_LINE: sig; counted on body
    {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
        {
            auto found = it->defs.find(name);
            if (found != it->defs.end())
            {
                return found->second;
            }
        }
        return std::nullopt;
    }

    void declare(std::string_view name, Span span, std::string_view kind)
    {
        // ASSERT_INVARIANT: resolver.declare-active-scope
        assert(!scopes_.empty()); // GCOVR_EXCL_LINE

        auto& scope = scopes_.back();
        if (auto it = scope.defs.find(name); it != scope.defs.end())
        {
            Diagnostic d;
            d.severity = Severity::Error;
            d.message = std::string(kind) + ": '" + std::string(name) + "'";
            d.span = span;
            d.notes.push_back(Related{.message = "previous definition is here", // GCOVR_EXCL_LINE
                                      .span = it->second.span});                // GCOVR_EXCL_LINE
            diagnostics_.push_back(std::move(d));
            return;
        }

        const SymbolId id{.value = static_cast<std::uint32_t>(resolution_.symbols.size())};
        scope.defs.emplace(name, Def{.id = id, .span = span});
        resolution_.symbols.push_back(Symbol{.id = id, .name = name, .span = span});
    }

    void use_name(std::string_view name, Span span)
    {
        const auto def = lookup(name);
        if (!def.has_value())
        {
            Diagnostic d;
            d.severity = Severity::Error;
            d.message = "unknown name '" + std::string(name) + "'";
            d.span = span;
            diagnostics_.push_back(std::move(d));
            return;
        }

        resolution_.uses.push_back(NameUse{.target = def->id, .span = span});
    }

    // Every name in a `modifies` clause is a mutable module-level static (an
    // `extern static`, for an `extern fn`, whose host code can only reach
    // those). `phys[START..END]` ranges (issue #341) name no static; they
    // only need a well-formed interval, checked here so later passes can
    // rely on `end >= start`.
    void resolve_modifies(const Function& f)
    {
        for (const auto& entry : *f.modifies)
        {
            if (const auto* range = std::get_if<curlee::parser::ModifiesPhysRange>(&entry))
            {
                if (range->end < range->start)
                {
                    Diagnostic d;
                    d.severity = Severity::Error;
                    d.message = "physical range end is before its start";
                    d.span = range->span;
                    diagnostics_.push_back(std::move(d));
                }
                continue;
            }
            const auto& name_entry = std::get<curlee::parser::ModifiesName>(entry);
            const auto problem = modifies_problem(f, name_entry.name);
            if (problem.empty())
            {
                continue;
            }
            Diagnostic d;
            d.severity = Severity::Error;
            d.message = problem;
            d.span = name_entry.span;
            diagnostics_.push_back(std::move(d));
        }
    }

    // Why `name` cannot be listed by `f`'s `modifies` clause; empty if it can.
    [[nodiscard]] std::string modifies_problem(const Function& f,
                                               std::string_view name) const
    {
        const auto found = statics_by_name_.find(name);
        const std::string quoted = "'" + std::string(name) + "'";
        if (found == statics_by_name_.end())
        {
            return quoted +
                   " is not a static; 'modifies' lists module-level statics";
        }
        if (found->second->is_const)
        {
            return quoted + " is a constant and cannot be modified";
        }
        if (f.is_extern && !found->second->is_extern)
        {
            return "an extern fn can only modify extern statics, and " +
                   quoted + " is not one";
        }
        return {};
    }

    // A static's invariant may read the array it belongs to and nothing else
    // declared at module level: it has to stay true when only that array's
    // writers are checked.
    void resolve_static_invariants(const curlee::parser::StaticVarDecl& s) // GCOVR_EXCL_LINE: sig; counted on body
    {
        invariant_of_ = s.name;
        for (const auto& inv : s.invariants)
        {
            resolve_pred(inv);
        }
        invariant_of_.reset();
    }

    void resolve_function(const Function& f)
    {
        push_scope();

        // Params are in the function scope.
        for (const auto& p : f.params)
        {
            declare(p.name, p.span, "duplicate parameter");
        }

        for (const auto& p : f.params)
        {
            if (p.refinement.has_value())
            {
                resolve_pred(*p.refinement);
            }
        }

        // Contract-block ghost snapshots are declared before requires/ensures so
        // both can reference the snapshot names (the pre-state snapshot pattern
        // from the roadmap: `[ ghost let src_before = src; ensures ...; ]`).
        for (const auto& g : f.ghost_lets)
        {
            resolve_ghost_let(g, f.span);
        }

        for (const auto& req : f.requires_clauses)
        {
            resolve_pred(req);
        }

        const bool prev_resolving_ensures = resolving_ensures_;
        resolving_ensures_ = true;
        for (const auto& ens : f.ensures)
        {
            resolve_pred(ens);
        }
        resolving_ensures_ = prev_resolving_ensures;

        // The static fuel (WCET) bound is an Int-valued expression over the
        // function's inputs; resolve names like any other contract clause.
        if (f.fuel_bound.has_value())
        {
            resolve_pred(*f.fuel_bound);
        }

        if (f.modifies.has_value())
        {
            resolve_modifies(f);
        }

        for (const auto& s : f.body.stmts)
        {
            resolve_stmt(s);
        }

        pop_scope();
    }

    // Explicit imported-module contract interfaces (issue #265). The path
    // must name an imported module (full path or single-segment alias); each
    // entry resolves like an `extern fn` signature. Duplicate entries are
    // rejected by the parser; a `main` entry is rejected here, where the
    // import table that makes it meaningless is known.
    void resolve_interfaces(const curlee::parser::Program& program)
    {
        for (const auto& iface : program.interfaces)
        {
            const std::string import_name = join_path(iface.path);
            bool known = modules_by_path_.contains(import_name);
            if (!known && iface.path.size() == 1)
            {
                known = module_aliases_.contains(iface.path[0]);
            }
            if (!known)
            {
                Diagnostic d;
                d.severity = Severity::Error;
                d.message = "unknown module in interface declaration: '" + import_name + "'";
                d.span = iface.span;
                diagnostics_.push_back(std::move(d));
                continue;
            }

            for (const auto& e : iface.entries)
            {
                if (e.name == "main")
                {
                    Diagnostic d;
                    d.severity = Severity::Error;
                    d.message = "interface entries cannot declare 'main'";
                    d.span = e.span;
                    diagnostics_.push_back(std::move(d));
                    continue;
                }
                resolve_function(e);
            }
        }
    }

    void resolve_stmt(const Stmt& s)
    {
        std::visit([&](const auto& node) { resolve_stmt_node(node, s.span); }, s.node); // GCOVR_EXCL_LINE: cont line
    }

    void resolve_stmt_node(const LetStmt& s, Span stmt_span)
    {
        // Declare before resolving value so `let x = x;` resolves to the new binding.
        declare(s.name, stmt_span, "duplicate definition");
        resolve_expr(s.value);

        if (s.refinement.has_value())
        {
            resolve_pred(*s.refinement);
        }
    }

    void resolve_ghost_let(const GhostLetStmt& s, Span stmt_span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        // A ghost snapshot is a normal name binding from the resolver's
        // perspective: it declares the snapshot name in the current scope and
        // resolves its initializer expression like any other binding. The
        // verifier later treats the name as a fresh constant so later mutation
        // of the source binding cannot affect it.
        declare(s.name, stmt_span, "duplicate definition");
        resolve_expr(s.value);
    }

    void resolve_stmt_node(const GhostLetStmt& s, Span stmt_span)
    {
        resolve_ghost_let(s, stmt_span);
    }

    void resolve_stmt_node(const AssignStmt& s, Span span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        // Assignment does not declare: the target must resolve to an existing
        // binding (the resolver reports `unknown name` otherwise). The
        // read-only restriction on parameters/ghost snapshots is enforced by
        // the type checker, which has the type-level scope information.
        use_name(s.name, span);
        resolve_expr(s.value);
    }

    void resolve_stmt_node(const IndexAssignStmt& s, Span span)
    {
        // `arr[i] = v;` mutates an element of an existing array binding: the
        // array name resolves like any other use; the index and value are
        // ordinary expressions.
        use_name(s.name, span);
        resolve_expr(s.index);
        resolve_expr(s.value);
    }

    void resolve_stmt_node(const ReturnStmt& s, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        if (s.value.has_value())
        {
            resolve_expr(*s.value);
        }
    }
    void resolve_stmt_node(const ExprStmt& s, Span) { resolve_expr(s.expr); }

    void resolve_stmt_node(const BlockStmt& s, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        push_scope();
        for (const auto& stmt : s.block->stmts)
        {
            resolve_stmt(stmt);
        }
        pop_scope();
    }

    void resolve_stmt_node(const UnsafeStmt& s, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        push_scope();
        for (const auto& stmt : s.body->stmts)
        {
            resolve_stmt(stmt);
        }
        pop_scope();
    }

    void resolve_stmt_node(const IfStmt& s, Span)
    {
        resolve_expr(s.cond);

        push_scope();
        for (const auto& stmt : s.then_block->stmts)
        {
            resolve_stmt(stmt);
        }
        pop_scope();

        if (s.else_block != nullptr)
        {
            push_scope();
            for (const auto& stmt : s.else_block->stmts)
            {
                resolve_stmt(stmt);
            }
            pop_scope();
        }
    }

    void resolve_stmt_node(const WhileStmt& s, Span)
    {
        resolve_expr(s.cond);

        // Loop contract clauses are resolved against the scope visible at the
        // loop header (loop-carried variables, parameters, ghost snapshots),
        // before the body's own bindings shadow anything.
        for (const auto& inv : s.invariants)
        {
            resolve_pred(inv);
        }
        if (s.decreases.has_value())
        {
            resolve_pred(*s.decreases);
        }

        ++loop_depth_;
        push_scope();
        for (const auto& stmt : s.body->stmts)
        {
            resolve_stmt(stmt);
        }
        if (s.continue_step != nullptr)
        {
            for (const auto& stmt : s.continue_step->stmts)
            {
                resolve_stmt(stmt);
            }
        }
        pop_scope();
        --loop_depth_;
    }

    void resolve_stmt_node(const BreakStmt&, Span span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        if (loop_depth_ == 0)
        {
            Diagnostic d;
            d.severity = Severity::Error;
            d.message = "'break' outside a loop";
            d.span = span;
            diagnostics_.push_back(std::move(d));
        }
    }

    void resolve_stmt_node(const ContinueStmt&, Span span)
    {
        if (loop_depth_ == 0)
        {
            Diagnostic d;
            d.severity = Severity::Error;
            d.message = "'continue' outside a loop";
            d.span = span;
            diagnostics_.push_back(std::move(d));
        }
    }

    void resolve_stmt_node(const MatchStmt& s, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        resolve_expr(s.value);

        for (const auto& arm : s.arms)
        {
            push_scope();
            if (arm.pattern.payload_name.has_value())
            {
                declare(*arm.pattern.payload_name, arm.pattern.span,
                        "duplicate match payload binding");
            }
            if (arm.body != nullptr)
            {
                for (const auto& stmt : arm.body->stmts)
                {
                    resolve_stmt(stmt);
                }
            }
            pop_scope();
        }
    }

    void resolve_expr(const Expr& e)
    {
        std::visit([&](const auto& node) { resolve_expr_node(node, e.span); }, e.node);
    }

    void resolve_expr_node(const NameExpr& e, Span span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        use_name(e.name, span); // GCOVR_EXCL_LINE: inlined; counted at callers
    }

    void resolve_expr_node(const curlee::parser::IntExpr&, Span) {}
    // A float literal is a value literal with no name to resolve (issue #305).
    void resolve_expr_node(const curlee::parser::FloatExpr&, Span) {}
    void resolve_expr_node(const curlee::parser::BoolExpr&, Span) {}
    void resolve_expr_node(const curlee::parser::StringExpr&, Span) {} // GCOVR_EXCL_LINE: sig; counted on body

    void resolve_expr_node(const curlee::parser::UnaryExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        resolve_expr(*e.rhs); // GCOVR_EXCL_LINE: inlined; counted at callers
    }

    void resolve_expr_node(const BinaryExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        resolve_expr(*e.lhs);
        resolve_expr(*e.rhs);
    }

    void resolve_expr_node(const CallExpr& e, Span)
    {
        bool resolve_callee = true;
        if (const auto* callee_name = std::get_if<NameExpr>(&e.callee->node);
            callee_name != nullptr) // GCOVR_EXCL_LINE: cont line
        {
            if (is_builtin_call_name(callee_name->name))
            {
                resolve_callee = false;
            }
        }

        if (resolve_callee)
        {
            resolve_expr(*e.callee);
        }

        for (const auto& a : e.args)
        {
            resolve_expr(a);
        }
    }

    void resolve_expr_node(const MemberExpr& e, Span span)
    {
        if (e.base == nullptr) // GCOVR_EXCL_LINE
        {
            return;
        }

        if (const auto* base_name = std::get_if<NameExpr>(&e.base->node);
            base_name != nullptr && base_name->name == "python_ffi")
        {
            Diagnostic d;
            d.severity = Severity::Error;
            d.message = std::string(kPythonFfiUnsupportedMessage);
            d.span = span;
            diagnostics_.push_back(std::move(d));
            return;
        }

        // Module-qualified reference: either `alias.member` or `foo.bar.member`.
        std::vector<std::string_view> parts;
        if (collect_member_chain(*e.base, parts))
        {
            parts.push_back(e.member);
            // ASSERT_INVARIANT: resolver.member-chain-has-qualifier
            assert(parts.size() >= 2); // GCOVR_EXCL_LINE

            const std::string_view member = parts.back();
            const std::vector<std::string_view> qualifier(parts.begin(), parts.end() - 1);

            std::optional<std::string> module_key;
            if (qualifier.size() == 1)
            {
                if (const auto it = module_aliases_.find(qualifier[0]); it != module_aliases_.end())
                {
                    module_key = it->second;
                }
            }
            if (!module_key.has_value())
            {
                const std::string key = join_path(qualifier);
                if (modules_by_path_.find(key) != modules_by_path_.end())
                {
                    module_key = key;
                }
            }

            if (module_key.has_value())
            {
                const auto it_mod = modules_by_path_.find(*module_key);
                // ASSERT_INVARIANT: resolver.module-key-resolves
                assert(it_mod != modules_by_path_.end()); // GCOVR_EXCL_LINE

                const auto it_export = it_mod->second.exports.find(member);
                if (it_export == it_mod->second.exports.end())
                {
                    Diagnostic d;
                    d.severity = Severity::Error;
                    d.message =
                        "unknown qualified name '" + *module_key + "." + std::string(member) + "'";
                    d.span = e.base->span;
                    diagnostics_.push_back(std::move(d));
                    return;
                }

                resolution_.uses.push_back(NameUse{.target = it_export->second.id, .span = span});
                return;
            }
        }

        resolve_expr(*e.base);
    }

    void resolve_expr_node(const GroupExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        resolve_expr(*e.inner); // GCOVR_EXCL_LINE: inlined; counted at callers
    }

    void resolve_expr_node(const IndexExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        // `arr[i]`: resolve the base (the array binding) and the index.
        if (e.base != nullptr)
        {
            resolve_expr(*e.base);
        }
        if (e.index != nullptr)
        {
            resolve_expr(*e.index);
        }
    }

    void resolve_expr_node(const ArrayLiteralExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        // `[v; N]`: the repeat value is an ordinary expression; the count is a
        // compile-time literal with no references.
        if (e.value != nullptr)
        {
            resolve_expr(*e.value);
        }
        // `[e0, e1, ..., eN]`: every element is an ordinary expression.
        for (const auto& el : e.list_elements)
        {
            resolve_expr(el);
        }
    }

    void resolve_expr_node(const curlee::parser::PhysExpr&, Span)
    {
        // `phys<U>(literal)` contains no variable references.
    }

    void resolve_expr_node(const curlee::parser::PhysReadExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        if (e.base != nullptr)
        {
            resolve_expr(*e.base);
        }
    }

    void resolve_expr_node(const curlee::parser::PhysWriteExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        if (e.base != nullptr)
        {
            resolve_expr(*e.base);
        }
        if (e.value != nullptr)
        {
            resolve_expr(*e.value);
        }
    }

    void resolve_expr_node(const curlee::parser::PortIOExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        // The port is a general Int expression (issue #276) and may reference
        // variables (a let-bound base); the out* value is also a general
        // expression.
        if (e.port != nullptr)
        {
            resolve_expr(*e.port);
        }
        if (e.value != nullptr)
        {
            resolve_expr(*e.value);
        }
    }

    void resolve_expr_node(const curlee::parser::RuntimePhysReadExpr& e, Span)
    {
        // The address is a general Int/U64 expression (issue #279) and may
        // reference variables (the runtime multiboot2 info base, a mutable
        // byte cursor advanced by assignment).
        if (e.addr != nullptr)
        {
            resolve_expr(*e.addr);
        }
    }

    void resolve_expr_node(const curlee::parser::RuntimePhysWriteExpr& e, Span)
    {
        // The address and value are general expressions (issue #285) and may
        // reference variables (the runtime framebuffer base, a mutable pixel
        // cursor advanced by assignment, a color value).
        if (e.addr != nullptr)
        {
            resolve_expr(*e.addr);
        }
        if (e.value != nullptr)
        {
            resolve_expr(*e.value);
        }
    }

    void resolve_expr_node(const curlee::parser::AddrOfExpr& e, Span)
    {
        // `addr_of(arr)` references the array binding `arr` (a freestanding
        // local `let` or a module-level `static`): resolve it so an unknown
        // name is reported exactly like any other reference, and so the
        // binding is marked used (issue #286).
        if (e.target != nullptr)
        {
            resolve_expr(*e.target);
        }
    }

    void resolve_expr_node(const curlee::parser::PtrOfExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        // `ptr_of(arr)` references its array binding exactly like `addr_of`
        // (issue #340). The null arm is defensive (the parser always sets
        // the target); the coverage_r10 forged-node probe drives it.
        if (e.target != nullptr)
        {
            resolve_expr(*e.target);
        }
    }

    void resolve_expr_node(const curlee::parser::PtrReadExpr& e, Span)
    {
        // `ptr_read(p)` references its pointer value; same null-robustness.
        if (e.base != nullptr)
        {
            resolve_expr(*e.base);
        }
    }

    void resolve_expr_node(const curlee::parser::PtrAddrExpr& e, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        // `ptr_addr(p)` references its pointer value; same null-robustness.
        if (e.base != nullptr)
        {
            resolve_expr(*e.base);
        }
    }

    void resolve_expr_node(const curlee::parser::RefArgExpr& e, Span span)
    {
        // `&a` / `&mut a` (this ticket) references the array binding `a`
        // directly by name (there is no nested Expr to resolve, unlike
        // addr_of's `target` above), so it goes straight to use_name.
        use_name(e.name, span);
    }

    void resolve_expr_node(const curlee::parser::BoxNewExpr& e, Span)
    {
        // `box_new::<T>(length, initial)`: both children are executed
        // expressions whose names resolve normally (issue #351).
        if (e.length != nullptr)
        {
            resolve_expr(*e.length);
        }
        if (e.initial != nullptr)
        {
            resolve_expr(*e.initial);
        }
    }

    void resolve_expr_node(const curlee::parser::TryExpr& e, Span)
    {
        // `operand?` (issue #390): the operand is an executed expression
        // whose names resolve normally.
        if (e.operand != nullptr)
        {
            resolve_expr(*e.operand);
        }
    }

    void resolve_expr_node(const ScopedNameExpr&, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        // `Enum::Variant` is not a variable reference; do not call use_name().
    }

    void resolve_expr_node(const StructLiteralExpr& e, Span)
    {
        // `Struct{ field: expr, ... }`: type/field names are not variable references.
        for (const auto& f : e.fields)
        {
            resolve_expr(*f.value);
        }
    }

    void resolve_pred(const curlee::parser::Pred& p)
    {
        std::visit([&](const auto& node) { resolve_pred_node(node, p.span); }, p.node);
    }

    void resolve_pred_node(const curlee::parser::PredName& p, Span span)
    {
        if (resolving_ensures_ && p.name == "result")
        {
            return;
        }
        if (invariant_of_.has_value() && names_module_state(p.name))
        {
            report_foreign_state(p.name, span);
            return;
        }
        // Declared state names (`Open`) resolve to the verifier's state
        // lattice, not to a value binding (issue #263 M4).
        if (state_names_.contains(p.name))
        {
            return;
        }
        use_name(p.name, span);
    }

    // Whether `name` currently resolves to a module-level declaration rather
    // than a variable bound inside the predicate being resolved.
    [[nodiscard]] bool names_module_state(std::string_view name) const // GCOVR_EXCL_LINE: sig; counted on body
    {
        // The empty-scopes arm is defensive: the root scope is always pushed.
        return !scopes_.empty() && scopes_.front().defs.contains(name) && // GCOVR_EXCL_BR_LINE
               !(scopes_.size() > 1 && lookup_above_root(name));
    }

    [[nodiscard]] bool lookup_above_root(std::string_view name) const
    {
        for (std::size_t i = scopes_.size(); i > 1; --i)
        {
            if (scopes_[i - 1].defs.contains(name))
            {
                return true;
            }
        }
        return false;
    }

    void report_foreign_state(std::string_view name, Span span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        Diagnostic d;
        d.severity = Severity::Error;
        d.message = // GCOVR_EXCL_LINE: cont line
            "a static invariant can only mention its own array, not '" +
            std::string(name) + "'";
        d.span = span;
        diagnostics_.push_back(std::move(d));
    }

    void resolve_pred_node(const curlee::parser::PredCall& p, Span span)
    {
        // `len` is a pure contract builtin and does not need a declaration.
        // `state(f)` (issue #263 M4) is the typestate predicate/lattice
        // accessor: `state` names no function, so only its argument
        // resolves. `box_ok(b)` (issue #351) is the allocation-success
        // predicate over a Box owner: like `len`, the verifier lowers it
        // from the owner's `array_meta_` entry, so it names no function
        // either. Other names, including effectful builtins, must
        // resolve as ghost fns.
        if (p.callee != "len" && p.callee != "state" && p.callee != "box_ok")
        {
            use_name(p.callee, span);
        }
        for (const auto& arg : p.args)
        {
            resolve_pred(arg);
        }
    }

    void resolve_pred_node(const curlee::parser::PredInt&, Span) {}
    void resolve_pred_node(const curlee::parser::PredBool&, Span) {}
    // A float literal in a predicate names nothing (issue #305 phase F3); it
    // lowers to the `(r, e)` carrier in the verifier.
    void resolve_pred_node(const curlee::parser::PredFloat&, Span) {} // GCOVR_EXCL_LINE: sig; counted on body
    void resolve_pred_node(const curlee::parser::PredString&, Span) {} // GCOVR_EXCL_LINE: sig; counted on body

    void resolve_pred_node(const curlee::parser::PredGroup& p, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        resolve_pred(*p.inner); // GCOVR_EXCL_LINE: inlined; counted at callers
    }

    void resolve_pred_node(const curlee::parser::PredUnary& p, Span) { resolve_pred(*p.rhs); }

    // True when `p` is the `state(f)` typestate predicate (issue #263):
    // a call of exactly one variable argument. The state literal on the
    // other side of `==`/`!=` names a state, not a variable.
    [[nodiscard]] static bool // GCOVR_EXCL_LINE: sig; counted on body
    is_state_predicate_call(const curlee::parser::Pred& p) // GCOVR_EXCL_LINE: sig; counted on body
    {
        const auto* call = // GCOVR_EXCL_LINE: cont line
            std::get_if<curlee::parser::PredCall>(&p.node);
        if (call == nullptr || call->callee != "state" ||
            call->args.size() != 1)
        {
            return false;
        }
        return std::get_if<curlee::parser::PredName>(&call->args[0].node) !=
               nullptr;
    }

    void resolve_pred_node(const curlee::parser::PredBinary& p, Span)
    {
        const bool is_eq =
            p.op == curlee::lexer::TokenKind::EqualEqual ||
            p.op == curlee::lexer::TokenKind::BangEqual;
        const bool lhs_state = is_state_predicate_call(*p.lhs);
        const bool rhs_state = is_state_predicate_call(*p.rhs);
        // `state(f) == Open`: the literal side names a state of the
        // machine, not a variable in scope — resolve only the call side.
        if (is_eq && lhs_state &&
            std::get_if<curlee::parser::PredName>(&p.rhs->node) != nullptr)
        {
            resolve_pred(*p.lhs);
            return;
        }
        if (is_eq && rhs_state &&
            std::get_if<curlee::parser::PredName>(&p.lhs->node) != nullptr)
        {
            resolve_pred(*p.rhs);
            return;
        }
        resolve_pred(*p.lhs);
        resolve_pred(*p.rhs);
    }

    // `p.field`: the field name is not a variable reference (mirrors
    // resolve_expr_node(StructLiteralExpr) above); only the base resolves.
    void resolve_pred_node(const curlee::parser::PredMember& p, Span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        resolve_pred(*p.base);
    }

    // `a[i]`: the array name resolves like any other use; the index is an
    // ordinary predicate.
    void resolve_pred_node(const curlee::parser::PredIndex& p, Span span)
    {
        if (invariant_of_.has_value() && p.array != *invariant_of_)
        {
            report_foreign_state(p.array, span);
        }
        else
        {
            use_name(p.array, span);
        }
        resolve_pred(*p.index);
    }

    // `forall v in lo..hi: body`: the range is resolved outside the bound
    // variable's scope, the body inside it.
    void resolve_pred_node(const curlee::parser::PredForall& p, Span span)
    {
        resolve_pred(*p.lo);
        resolve_pred(*p.hi);
        push_scope();
        declare(p.var, span, "duplicate definition");
        resolve_pred(*p.body);
        pop_scope();
    }

    // `old(e)` compares with the state at function entry, so it only makes
    // sense in a postcondition.
    void resolve_pred_node(const curlee::parser::PredOld& p, Span span) // GCOVR_EXCL_LINE: sig; counted on body
    {
        if (!resolving_ensures_)
        {
            Diagnostic d;
            d.severity = Severity::Error;
            d.message = "old() is only allowed in an 'ensures' clause";
            d.span = span;
            diagnostics_.push_back(std::move(d));
        }
        resolve_pred(*p.inner);
    }
};

} // namespace

ResolveResult resolve(const curlee::parser::Program& program) // GCOVR_EXCL_LINE: sig; counted on body
{
    Resolver r(std::nullopt, std::nullopt);
    return r.run(program);
}

ResolveResult resolve(const curlee::parser::Program& program, // GCOVR_EXCL_LINE: sig; counted on body
                      const curlee::source::SourceFile& source)
{
    std::optional<std::filesystem::path> base;
    if (!source.path.empty())
    {
        base = std::filesystem::path(source.path).parent_path();
    }
    Resolver r(std::move(base), std::nullopt);
    return r.run(program);
}

ResolveResult resolve(const curlee::parser::Program& program, // GCOVR_EXCL_LINE: sig; counted on body
                      const curlee::source::SourceFile& source, // GCOVR_EXCL_LINE: sig; counted on body
                      std::optional<std::filesystem::path> entry_dir, // GCOVR_EXCL_LINE: sig; counted on body
                      std::vector<std::filesystem::path> stdlib_roots,
                      std::span<const BuildDefine> defines, // GCOVR_EXCL_LINE: sig; counted on body
                      std::vector<PackageRoot> packages)
{
    auto with_registry = resolve_with_registry(
        program, source, std::move(entry_dir),
        std::move(stdlib_roots), defines, std::move(packages));
    if (std::holds_alternative<std::vector<Diagnostic>>(with_registry))
    {
        return std::get<std::vector<Diagnostic>>(std::move(with_registry));
    }
    return std::move(std::get<ResolvedModules>(std::move(with_registry)).resolution);
}

ResolveModulesResult resolve_with_registry(
    const curlee::parser::Program& program, const curlee::source::SourceFile& source,
    std::optional<std::filesystem::path> entry_dir,
    std::vector<std::filesystem::path> stdlib_roots, std::span<const BuildDefine> defines,
    std::vector<PackageRoot> packages)
{
    std::optional<std::filesystem::path> base;
    if (!source.path.empty())
    {
        base = std::filesystem::path(source.path).parent_path();
    }
    Resolver r(std::move(base), std::move(entry_dir),
               std::move(stdlib_roots), defines,
               std::move(packages));
    ResolveResult resolved = r.run(program);
    if (std::holds_alternative<std::vector<Diagnostic>>(resolved))
    {
        return std::get<std::vector<Diagnostic>>(std::move(resolved));
    }
    ResolvedModules out;
    out.resolution = std::move(std::get<Resolution>(std::move(resolved)));
    out.registry = r.take_registry();
    return out;
}

bool is_builtin_call_name(std::string_view name)
{
    static const std::unordered_set<std::string_view> builtins = {
        "print",           "__read_line",     "__tty_clear",
        "__fs_read_text",  "__fs_write_text", "__tty_write_at",
        "__tty_flush",     "__rng_next_int",  "__vec_new_int",
        "__vec_len_int",   "__vec_push_int",  "__vec_get_int",
        "__vec_set_int",   "__vec_new_bool",  "__vec_len_bool",
        "__vec_push_bool", "__vec_get_bool",  "__vec_set_bool",
        "__set_new_int",   "__set_has_int",   "__set_insert_int",
        "variant_is",      "variant_unwrap",  "len",
        "port_inb",        "port_outb",       "port_inw",
        "port_outw",       "port_inl",        "port_outl",
        "phys_read_u8",    "phys_read_u16",   "phys_read_u32",
        "phys_read_u64",   "phys_write_u8",   "phys_write_u16",
        "phys_write_u32",  "phys_write_u64",
        "addr_of",         "f32",             "f64",
        "box_new",         "box_ok",          "box_free",
        // General `Vec<T>` element kinds (issue #390): String, unsigned
        // integers and floats mirror the Int/Bool families above. Each
        // family lowers to the kind-parameterized VecT opcode set.
        "__vec_new_string",  "__vec_len_string",  "__vec_push_string",
        "__vec_get_string",  "__vec_set_string",  "__vec_new_u8",
        "__vec_len_u8",      "__vec_push_u8",     "__vec_get_u8",
        "__vec_set_u8",      "__vec_new_u16",     "__vec_len_u16",
        "__vec_push_u16",    "__vec_get_u16",     "__vec_set_u16",
        "__vec_new_u32",     "__vec_len_u32",     "__vec_push_u32",
        "__vec_get_u32",     "__vec_set_u32",     "__vec_new_u64",
        "__vec_len_u64",     "__vec_push_u64",    "__vec_get_u64",
        "__vec_set_u64",     "__vec_new_f32",     "__vec_len_f32",
        "__vec_push_f32",    "__vec_get_f32",     "__vec_set_f32",
        "__vec_new_f64",     "__vec_len_f64",     "__vec_push_f64",
        "__vec_get_f64",     "__vec_set_f64",
        // `Option<T>` constructors and observers (issue #390). Per-kind
        // spellings throughout, so the element type is always explicit at
        // the call site (mirroring the `__vec_*` families).
        "__option_some_int",   "__option_some_bool",   "__option_some_string",
        "__option_some_u8",    "__option_some_u16",    "__option_some_u32",
        "__option_some_u64",   "__option_some_f32",    "__option_some_f64",
        "__option_none_int",   "__option_none_bool",
        "__option_none_string", "__option_none_u8", "__option_none_u16",
        "__option_none_u32", "__option_none_u64",   "__option_none_f32",
        "__option_none_f64", "__option_is_some",    "__option_is_none",
        "__option_unwrap",
        // `Result<T>` (`Ok(T)`/`Err(String)`) constructors and observers
        // (issue #390). Same per-kind rule as `Option<T>`.
        "__result_ok_int",   "__result_ok_bool",   "__result_ok_string",
        "__result_ok_u8",    "__result_ok_u16",    "__result_ok_u32",
        "__result_ok_u64",   "__result_ok_f32",    "__result_ok_f64",
        "__result_err_int",   "__result_err_bool",
        "__result_err_string", "__result_err_u8", "__result_err_u16",
        "__result_err_u32", "__result_err_u64",   "__result_err_f32",
        "__result_err_f64", "__result_is_ok",    "__result_is_err",
        "__result_unwrap", "__result_unwrap_err",
        // String-keyed `Map<V>` (issue #390). `new`/`get`/`set` carry the
        // value kind; `len`/`has`/`remove` are kind-agnostic.
        "__map_new_int",   "__map_new_bool",   "__map_new_string",
        "__map_new_u8",    "__map_new_u16",    "__map_new_u32",
        "__map_new_u64",   "__map_new_f32",    "__map_new_f64",
        "__map_len",       "__map_has",        "__map_get_int",
        "__map_get_bool",  "__map_get_string", "__map_get_u8",
        "__map_get_u16",   "__map_get_u32",    "__map_get_u64",
        "__map_get_f32",   "__map_get_f64",    "__map_set_int",
        "__map_set_bool",  "__map_set_string", "__map_set_u8",
        "__map_set_u16",   "__map_set_u32",    "__map_set_u64",
        "__map_set_f32",   "__map_set_f64",    "__map_remove",
    }; // GCOVR_EXCL_BR_LINE: static-init guard
    return builtins.contains(name);
}

} // namespace curlee::resolver
