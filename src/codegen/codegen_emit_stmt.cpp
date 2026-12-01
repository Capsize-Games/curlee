// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

    void CEmitter::emit_block_stmts(const curlee::parser::Block& block)
    {
        const auto outer_ref_array_param_lens = ref_array_param_lens_;
        const auto outer_box_vars = box_vars_;
        for (const auto& stmt : block.stmts)
        {
            emit_stmt(stmt);
            if (!diags_.empty())
            {
                ref_array_param_lens_ = outer_ref_array_param_lens;
                box_vars_ = outer_box_vars;
                return;
            }
        }
        ref_array_param_lens_ = outer_ref_array_param_lens;
        box_vars_ = outer_box_vars;
    }

    void CEmitter::emit_stmt(const Stmt& stmt)
    {
        std::visit([&](const auto& node) { emit_stmt_node(node,
                   stmt.span); }, stmt.node);
    }

    void CEmitter::emit_stmt_node(const GhostLetStmt&, Span)
    {
        // Ghost snapshots are verification-only and produce no runtime code:
        // erase the statement from the C output (the verifier has already
        // discharged any obligations referencing it).
    }

    void CEmitter::track_let_array_length(const LetStmt& stmt, Span span)
    {
        // Track the local fixed shape so len(name) and nested slice calls
        // use this binding's length.
        if (!stmt.type.is_array() || !stmt.type.array_len.has_value())
        {
            return;
        }
        const std::string length_text =
            strip_underscores(*stmt.type.array_len);
        try
        {
            std::size_t consumed = 0;
            const auto length = std::stoull(length_text, &consumed);
            if (consumed != length_text.size())
            {
                push_error(span, "fixed array has an invalid length");
                return;
            }
            if (length == 0)
            {
                push_error(span, "invalid length '0'");
                return;
            }
            if (length > static_cast<unsigned long long>(
                             std::numeric_limits<std::int64_t>::max()))
            {
                push_error(span, "fixed array has an invalid length");
                return;
            }
            ref_array_param_lens_.insert_or_assign(
                stmt.name, std::to_string(length));
        }
        catch (const std::exception&) // GCOVR_EXCL_BR_LINE: u/s
        {
            push_error(span, "fixed array has an invalid length");
            return;
        }
    }

    void CEmitter::emit_box_let(const LetStmt& stmt, Span span)
    {
        // The new binding is pending during its initializer, so a
        // same-named outer owner is not visible to it there.
        box_vars_.erase(stmt.name);
        const std::string_view elem =
            stmt.type.type_arg.value_or(std::string_view{"Int"});
        const std::string init = emit_expr_as_text(stmt.value);
        if (!diags_.empty())
        {
            return;
        }
        writer_.line("curlee_box " + std::string(stmt.name) + " = " +
                     init + ";");
        box_vars_.insert_or_assign(stmt.name, elem);
    }

    void CEmitter::emit_let_ingest_array(const LetStmt& stmt, Span span)
    {
        // `ingest(...)` is only legal as a module-level static array
        // initializer (the parser enforces this); defense in depth.
        push_error(span,
                   "ingest is only allowed as a module-level static array "
                         "initializer");
    }

    void CEmitter::emit_let_list_array(const LetStmt& stmt, Span span,
                             const std::string& elem_c,
                             const std::string& len,
                             const ArrayLiteralExpr& arr)
    {
        const auto init = braced_initializer_from_list(arr);
        if (!diags_.empty())
        {
            return;
        }
        const std::string decl(stmt.name);
        writer_.line(elem_c + " " + decl + "[" + len + "] = " + init + ";");
    }

    void CEmitter::emit_let_repeat_array(const LetStmt& stmt, Span span,
                              const std::string& elem_c,
                              const std::string& len,
                              const ArrayLiteralExpr* arr)
    {
        // runs 73x.
        if (arr == nullptr || arr->value == nullptr) // GCOVR_EXCL_BR_LINE: u/s
        {
            push_error(span, "array '" + std::string(stmt.name) +
                                 "': initializer must be an array repeat "
                                 "literal [v; N]");
            return;
        }
        // Zero-repeat shortcut: `int64_t q[8] = {0};` zero-fills all slots.
        const auto* lit =
            std::get_if<curlee::parser::IntExpr>(&arr->value->node);
        const bool zero_repeat =
            lit != nullptr &&
                lit->lexeme.find_first_not_of("0_") == std::string_view::npos;
        std::string init;
        if (zero_repeat)
        {
            init = "{0}";
        }
        else
        {
            const std::string elem = emit_expr_as_text(*arr->value);
            if (!diags_.empty())
            {
                return;
            }
            // The length was validated by the type checker (positive
            // integer literal); this is defense in depth against an
            // out-of-range or malformed lexeme.
            std::size_t count = 0;
            bool count_ok = false;
            try
            {
                count = std::stoull(len);
                count_ok = true;
            }
            // both outcomes taken (oversized let test throws).
            catch (const std::exception&) // GCOVR_EXCL_LINE: shadowed
            {
                count_ok = false; // GCOVR_EXCL_LINE: cannot throw twice
            }
            if (!count_ok || count == 0 || count > 4096) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                push_error(span, "array '" + std::string(stmt.name) +
                                     "': invalid length '" + len + "'");
                return;
            }
            std::string list = "{";
            for (std::size_t i = 0; i < count; ++i)
            {
                if (i != 0)
                {
                    list += ", ";
                }
                list += elem;
            }
            list += "}";
            init = std::move(list);
        }
        writer_.line(elem_c + " " + std::string(stmt.name) + "[" + len +
                     "] = " + init + ";");
    }

    void CEmitter::emit_let_array(const LetStmt& stmt, Span span)
    {
        // Fixed-size arrays (issue #278): `let q: [T; N] = [v; N];` emits
        // `T q[N] = { ... };`. The initializer must be an ArrayLiteralExpr
        // (the type checker enforces this); the repeat value is emitted once
        // and the brace list repeats it N times (a `{0}` zero-init shortcut is
        // used for the common `[0; N]` form).
        const std::string elem_c = c_type_for_type_name(stmt.type);
        const std::string len = strip_underscores(*stmt.type.array_len);
        const auto* arr = std::get_if<ArrayLiteralExpr>(&stmt.value.node);
        if (arr != nullptr && arr->is_ingest)
        {
            emit_let_ingest_array(stmt, span);
            return;
        }
        if (arr != nullptr && arr->is_list)
        {
            emit_let_list_array(stmt, span, elem_c, len, *arr);
            return;
        }
        emit_let_repeat_array(stmt, span, elem_c, len, arr);
    }

    void CEmitter::emit_stmt_node(const LetStmt& stmt, Span span)
    {
        (void)span;

        // A local declaration shadows a same-named by-reference parameter
        // before its initializer is emitted.
        ref_array_param_lens_.erase(stmt.name);
        if (!stmt.type.is_box)
        {
            box_vars_.erase(stmt.name);
        }
        track_let_array_length(stmt, span);
        if (!diags_.empty())
        {
            return;
        }

        if (stmt.type.is_box)
        {
            emit_box_let(stmt, span);
            return;
        }

        if (stmt.type.is_slice)
        {
            push_error(span,
                "slice types are only supported as function parameters");
            return;
        }

        // Fixed-size arrays (issue #278): `let q: [T; N] = [v; N];` emits
        // `T q[N] = { ... };`. The initializer must be an ArrayLiteralExpr
        // (the type checker enforces this); the repeat value is emitted once
        // and the brace list repeats it N times (a `{0}` zero-init shortcut is
        // used for the common `[0; N]` form).
        if (stmt.type.is_array())
        {
            emit_let_array(stmt, span);
            return;
        }

        emit_let_scalar(stmt, span);
    }

    void CEmitter::emit_let_scalar(const LetStmt& stmt, Span span)
    {
        // Int32 narrowing (issue #358): an `Int` binding the verifier
        // proved stays in `int32_t` range narrows its storage, but only for
        // the i386 target, where 64-bit multiply/divide/modulo lower to
        // libgcc-ABI helper calls. The proof covers every stored value and
        // every 32-bit arithmetic use, so the narrowed program computes the
        // same values; `int64_t` hosts (callers, returns, unproven bindings)
        // convert implicitly and losslessly.
        std::string c_type = c_type_for_type_name(stmt.type);
        if (i386_target_ && stmt.type.name == "Int" && is_narrowed_int32(span))
        {
            c_type = "int32_t";
        }

        // Record Phys<T> bindings so read()/write() on the name can lower to
        // the literal address deref.
        if (stmt.type.name == "Phys")
        {
            // dom
            if (const auto* phys = // GCOVR_EXCL_BR_LINE: u/s
                    std::get_if<PhysExpr>(&stmt.value.node);
                phys != nullptr) // GCOVR_EXCL_BR_LINE: u/s
            {
                const std::string addr_text =
                    strip_underscores(phys->lexeme);
                phys_vars_.emplace(stmt.name,
                                   PhysVar{.element_kind =
                                       stmt.type.type_arg.value_or("U32"),
                                           .addr_text = addr_text});
            }
        }

        const std::string init = emit_expr_as_text(stmt.value);
        if (!diags_.empty())
        {
            return;
        }

        if (c_type == "void")
        {
            // Phys<T> bindings are opaque pointer values with no scalar
            // storage; emit a comment (read()/write() lower to literal-address
            // derefs). Other void-typed lets (Unit/String/Vec/Set locals) are
            // rejected: they cannot be stored in freestanding C.
            if (stmt.type.name == "Phys")
            {
                writer_.line("/* unit binding " + std::string(stmt.name) +
                             " */");
                return;
            }
            push_error(span, "local '" + std::string(stmt.name) + "': type '" +
                                 std::string(stmt.type.name) +
                                 "' is not supported in " +
                                 std::string(target_label()));
            return;
        }

        writer_.line(c_type + " " + std::string(stmt.name) + " = " + init +
                     ";");
    }

    void CEmitter::emit_stmt_node(const ReturnStmt& stmt, Span span)
    {
        if (!stmt.value.has_value())
        {
            writer_.line("return;");
            return;
        }

        // A value-returning statement is only valid when the function's C
        // return type is not void. The pre-pass (validate_signatures) rejects
        // Phys/Unit returns, and the front-end rejects `return <expr>;` in
        // Unit functions, so this is defense-in-depth against future changes.
        if (current_return_c_type_ == "void")
        {
            push_error(span,
                       "cannot return a value from a function whose return "
                             "type lowers to void in freestanding C");
            return;
        }

        const std::string value = emit_expr_as_text(*stmt.value);
        if (!diags_.empty())
        {
            return;
        }
        writer_.line("return " + value + ";");
    }

    void CEmitter::emit_stmt_node(const ExprStmt& stmt, Span span)
    {
        (void)span;
        const std::string text = emit_expr_as_text(stmt.expr);
        if (!diags_.empty())
        {
            return;
        }
        writer_.line(text + ";");
    }

    void CEmitter::emit_stmt_node(const AssignStmt& stmt, Span span)
    {
        (void)span;
        // A Curlee assignment is a plain C assignment: the target is an
        // existing local binding (the front-end enforces this), so the C
        // variable of the same name already exists.
        const std::string value = emit_expr_as_text(stmt.value);
        if (!diags_.empty())
        {
            return;
        }
        writer_.line(std::string(stmt.name) + " = " + value + ";");
    }

    void CEmitter::emit_stmt_node(const IndexAssignStmt& stmt, Span span)
    {
        const std::string index = emit_expr_as_text(stmt.index);
        const std::string value = emit_expr_as_text(stmt.value);
        if (!diags_.empty())
        {
            return;
        }
        if (stmt.field.empty())
        {
            if (const auto it = box_vars_.find(stmt.name);
                it != box_vars_.end())
            {
                writer_.line("curlee_box_set_" +
                             box_suffix_for_elem(it->second) + "(" +
                             std::string(stmt.name) + ", " + index + ", " +
                             value + ");");
                return;
            }
        }
        const std::string base = std::string(stmt.name);
        const std::string guarded = guard_index(span, base, index, stmt.name);
        const std::string guarded_value =
            guard_narrowing_value(span, value, stmt.name);
        // GCOVR_EXCL_BR_START: plain and field assigns are both covered;
        // the residual arcs are cold edges of the concatenation.
        const std::string field_suffix =
            stmt.field.empty() ? "" : "." + std::string(stmt.field);
        // GCOVR_EXCL_BR_STOP
        writer_.line(base + "[" + guarded + "]" + field_suffix + " = " +
                     guarded_value + ";");
    }

    void CEmitter::emit_stmt_node(const BlockStmt& stmt, Span span)
    {
        (void)span;
        writer_.open_brace();
        emit_block_stmts(*stmt.block);
        writer_.close_brace();
    }

    void CEmitter::emit_stmt_node(const UnsafeStmt& stmt, Span span)
    {
        (void)span;
        writer_.open_brace();
        emit_block_stmts(*stmt.body);
        writer_.close_brace();
    }

    void CEmitter::emit_stmt_node(const IfStmt& stmt, Span span)
    {
        (void)span;
        const std::string cond = emit_expr_as_text(stmt.cond);
        if (!diags_.empty())
        {
            return;
        }

        writer_.line("if (" + cond + ")");
        writer_.open_brace();
        emit_block_stmts(*stmt.then_block);
        writer_.close_brace();

        if (stmt.else_block != nullptr)
        {
            writer_.line("else");
            writer_.open_brace();
            emit_block_stmts(*stmt.else_block);
            writer_.close_brace();
        }
    }

    [[nodiscard]] std::string CEmitter::emit_continue_step_expr(
        const Block& continue_step)
    {
        const auto& assign = std::get<AssignStmt>(continue_step.stmts[0].node);
        const std::string value = emit_expr_as_text(assign.value);
        return std::string(assign.name) + " = " + value;
    }

    void CEmitter::emit_stmt_node(const WhileStmt& stmt, Span span)
    {
        (void)span;
        const std::string cond = emit_expr_as_text(stmt.cond);
        if (!diags_.empty())
        {
            return;
        }

        // A `for`-desugared loop is emitted as a native C `for (; cond;
        // step)`, not `while (cond) { body; step; }`: C's own `continue`
        // inside a `for` runs `step` before re-checking `cond`, but inside
        // a `while` it would skip straight to `cond` and never advance
        // the induction variable. See WhileStmt::continue_step's doc
        // comment. A hand-written `while` (continue_step == nullptr) is
        // unaffected — C's `while`-continue is exactly what it means
        // there too.
        if (stmt.continue_step != nullptr)
        {
            const std::string step =
                emit_continue_step_expr(*stmt.continue_step);
            writer_.line("for (; " + cond + "; " + step + ")");
        }
        else
        {
            writer_.line("while (" + cond + ")");
        }
        writer_.open_brace();
        emit_block_stmts(*stmt.body);
        writer_.close_brace();
    }

    void CEmitter::emit_stmt_node(const BreakStmt&, Span span)
    {
        (void)span;
        writer_.line("break;");
    }

    void CEmitter::emit_stmt_node(const ContinueStmt&, Span span)
    {
        (void)span;
        writer_.line("continue;");
    }

    void CEmitter::emit_stmt_node(const MatchStmt& stmt, Span span)
    {
        (void)span;
        const std::string value = emit_expr_as_text(stmt.value);
        if (!diags_.empty())
        {
            return;
        }

        for (std::size_t i = 0; i < stmt.arms.size(); ++i)
        {
            const auto& arm = stmt.arms[i];
            const std::string cond = "(" + value + ").tag == " +
                                     mangle_variant_name(
                                         arm.pattern.enum_name,
                                         arm.pattern.variant_name);
            // GCOVR_EXCL_BR_START: first and later arms are both covered;
            // the residual arcs are cold edges of the concatenation.
            writer_.line(i == 0 ? "if (" + cond + ")" : "else if (" + cond +
                         ")");
            // GCOVR_EXCL_BR_STOP
            writer_.open_brace();

            if (arm.pattern.payload_name.has_value())
            {
                const curlee::parser::TypeName pt = payload_type(arm.pattern);
                const std::string c_type = c_type_for_type_name(pt);
                if (c_type != "void")
                {
                    writer_.line(c_type + " " +
                                 std::string(*arm.pattern.payload_name) +
                                 " = (" + value + ").payload." +
                                 std::string(arm.pattern.variant_name) + ";");
                }
            }

            if (arm.body != nullptr)
            {
                emit_block_stmts(*arm.body);
            }
            writer_.close_brace();
        }
    }

    curlee::parser::TypeName CEmitter::payload_type(
        const curlee::parser::MatchArmPattern& pattern)
    {
        if (const auto it = enums_.find(pattern.enum_name); it != enums_.end())
        {
            for (const auto& v : it->second->variants)
            {
                if (v.name == pattern.variant_name && v.payload.has_value())
                {
                    return *v.payload;
                }
            }
        }
        return {};
    }

} // namespace curlee::codegen
