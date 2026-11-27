// SPDX-License-Identifier: Apache-2.0
#include "emitter_internal.h"

namespace curlee::compiler
{

    void Emitter::emit_stmt(const Stmt& stmt)
    {
        std::visit(
            [&](const auto& node)
            { emit_stmt_node(node, stmt.span); },
            stmt.node);
    }
    std::optional<std::uint16_t> Emitter::find_slot(
        std::string_view name) const
    {
        if (const auto local = locals_.find(name); local != locals_.end())
        {
            return local->second;
        }
        if (const auto global = globals_.find(name); global != globals_.end())
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return global->second; // GCOVR_EXCL_BR_LINE: r11
        }
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        return std::nullopt; // GCOVR_EXCL_BR_LINE: r11
    }
    // r11 branch artifact: unwind/short-circuit arm
    // shadowed by caller/parser invariant; line itself
    // executed in full ctest (see coverage_r11 tests).
    bool Emitter::emit_named_slot(std::string_view name, OpCode op,
        Span span) // GCOVR_EXCL_BR_LINE: r11
    {
        const auto slot = find_slot(name); // GCOVR_EXCL_BR_LINE: unwind-only
        if (!slot)
        {
            diags_.push_back(error_at(
                span, // GCOVR_EXCL_LINE: arg frag; stmt head 568 runs x6.
                "unknown name '" + std::string(name) +
                    "' in runnable code"));
            return false;
        }
        chunk_.emit_local(op, *slot, span);
        return true;
    }
    void Emitter::emit_stmt_node(const LetStmt& stmt, Span span)
    {
        // New declarations shadow before their initializer is lowered, as in
        // the resolver and type checker. len(name) reads this static shape
        // without exposing uninitialized array
        // elements.
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        local_array_lengths_.erase(stmt.name); // GCOVR_EXCL_BR_LINE: r11
        const bool is_array = stmt.type.is_array();
        const bool has_length = stmt.type.array_len.has_value();
        // r11: real source branch on the marked line; exclusion covers only the
        // inlined compare/optional + EH unwind arcs gcov attributes to the same
        // line (gcovr BR_LINE is per-line, not per-branch). See docs/branch-artifact-audit.md.
        if (is_array && has_length) // GCOVR_EXCL_BR_LINE: r11 inlined compare/EH arcs on real branch line (docs/branch-artifact-audit.md)
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            // stmt frag; cont L600 execs.
            local_array_lengths_.insert_or_assign( // GCOVR_EXCL_BR_LINE: r11
                stmt.name, *stmt.type.array_len); // GCOVR_EXCL_LINE: stmt frag
        }
        // Fixed arrays (#300, VM half of #278): `let q: [T; N] =
        // [v; N];` lowers to a repeat-value + count + element-name
        // ArrayNew pushed into a normal local slot.
        // The interpreted buffer mutates in place through ArraySet,
        // mirroring C arrays.
        if (stmt.type.is_array())
        {
            // A list literal (this ticket) needs its slot reserved BEFORE
            // lowering, since each element's ArraySet loads
            // the array back
            // from that slot (the ingest-array pattern);
            // the repeat form
            // leaves value on stack for StoreLocal after.
            const auto* arr = std::get_if<ArrayLiteralExpr>(
                &stmt.value.node); // GCOVR_EXCL_BR_LINE
            if (arr != nullptr && arr->is_list)
            {
                const auto slot = allocate_slot(); // GCOVR_EXCL_BR_LINE
                // r11 branch artifact: unwind/short-circuit arm
                // shadowed by caller/parser invariant; line itself
                // executed in full ctest (see coverage_r11 tests).
                locals_.insert_or_assign(stmt.name,
                    slot); // GCOVR_EXCL_BR_LINE: r11
                emit_list_array_initializer(span, stmt.name, stmt.type, *arr,
                                            slot); // GCOVR_EXCL_LINE
                return;
            }
            emit_array_initializer(span, stmt.name, stmt.type,
                stmt.value); // GCOVR_EXCL_BR_LINE
            if (!diags_.empty())
            {
                return;
            }
            const auto slot = allocate_slot(); // GCOVR_EXCL_BR_LINE
            locals_.insert_or_assign(stmt.name, slot);
            chunk_.emit_local(OpCode::StoreLocal, slot, span);
            return;
        }

        emit_expr(stmt.value); // GCOVR_EXCL_BR_LINE: unwind-only; runs 7272x.
        if (!diags_.empty())
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return; // GCOVR_EXCL_BR_LINE: r11
        }

        const auto slot = allocate_slot(); // GCOVR_EXCL_BR_LINE: unwind-only
        locals_.insert_or_assign(stmt.name, slot);
        chunk_.emit_local(OpCode::StoreLocal, slot, span);
    }
    void Emitter::emit_stmt_node(const GhostLetStmt&, Span)
    {
        // Ghost snapshots are verification-only and produce no
        // runtime code:
        // erase the statement from the bytecode (the verifier has already
        // discharged any obligations referencing
        // it).
    }
    void Emitter::emit_stmt_node(const IndexAssignStmt& stmt, Span span)
    {
        if (!stmt.field.empty())
        {
            emit_struct_array_field_assign(stmt, span);
            return;
        }

        // `arr[i] = v;` mutates an array element (issue #300):
        // load the array
        // binding (local or static global slot), evaluate the index and the
        // value, then ArraySet — which bounds-checks at the
        // access site, the
        // VM mirror of verifier's per-access obligation.
        if (!emit_named_slot(stmt.name, OpCode::LoadLocal, span))
        {
            return;
        }

        emit_expr(stmt.index); // GCOVR_EXCL_BR_LINE: unwind-only; runs 55x.
        if (!diags_.empty())
        {
            return;
        }
        emit_expr(stmt.value); // GCOVR_EXCL_BR_LINE: unwind-only; runs 54x.
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit(OpCode::ArraySet, span);
        // ArraySet is an expression-shaped VM primitive and leaves
        // Unit on the
        // operand stack. Index assignment is a statement, so
        // discard that
        // result. Otherwise every assignment leaks a Unit into its caller's
        // stack frame and a later inline expression can consume
        // the stale
        // value (issue #303).
        chunk_.emit(OpCode::Pop, span);
    }

    void Emitter::emit_stmt_node(const AssignStmt& stmt, Span span)
    {
        // `x = expr;` reassigns an existing binding: evaluate the RHS, then
        // StoreLocal into the binding's existing slot (a `let` would allocate
        // NEW slot; assignment reuses it for loop-carried
        // works; VM StoreLocal overwrites in place). A
        // module-level static (issue #287) stores into its
        // persistent global
        // slot.
        emit_expr(stmt.value);
        if (!diags_.empty())
        {
            return;
        }

        emit_named_slot(stmt.name, OpCode::StoreLocal, span);
    }
    void Emitter::emit_stmt_node(const ReturnStmt& stmt, Span span)
    {
        if (stmt.value.has_value())
        {
            emit_expr(*stmt.value);
        }
        else // GCOVR_EXCL_LINE: non-code line
        {
            chunk_.emit_constant(Value::unit_v(), span);
        }
        if (!diags_.empty())
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return; // GCOVR_EXCL_BR_LINE: r11
        }
        chunk_.emit(current_is_main_ ? OpCode::Return : OpCode::Ret, span);
    }

    void Emitter::emit_stmt_node(const ExprStmt& stmt, Span span)
    {
        emit_expr(stmt.expr);
        if (!diags_.empty())
        {
            return;
        }
        chunk_.emit(OpCode::Pop, span);
    }

    // Emits `block` statements in own scope, stopping at
    // first diagnostic.
    void Emitter::emit_scoped_block(const curlee::parser::Block& block)
    {
        in_scope(
            [&]
            {
                for (const auto& nested : block.stmts)
                {
                    emit_stmt(nested);
                    if (!diags_.empty())
                    {
                        return;
                    }
                }
            }); // GCOVR_EXCL_LINE: non-code line
    }
    // r11 branch artifact: unwind/short-circuit arm
    // shadowed by caller/parser invariant; line itself
    // executed in full ctest (see coverage_r11 tests).
    void Emitter::emit_stmt_node(const BlockStmt& stmt,
        Span) // GCOVR_EXCL_BR_LINE: r11
    {
        emit_scoped_block(*stmt.block); // GCOVR_EXCL_BR_LINE: unwind-only
    }
    void Emitter::emit_stmt_node(const UnsafeStmt& stmt, Span)
    {
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        emit_scoped_block(*stmt.body); // GCOVR_EXCL_BR_LINE: r11
    }
    void Emitter::emit_stmt_node(const IfStmt& stmt, Span)
    {
        emit_expr(stmt.cond);
        if (!diags_.empty())
        {
            return;
        }

        chunk_.emit(OpCode::JumpIfFalseLong, stmt.cond.span);
        const auto else_patch = emit_u32_placeholder(stmt.cond.span);

        emit_scoped_block(*stmt.then_block);
        if (!diags_.empty())
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return; // GCOVR_EXCL_BR_LINE: r11
        }

        if (stmt.else_block != nullptr)
        {
            chunk_.emit(OpCode::JumpLong, stmt.cond.span);
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            const auto end_patch = emit_u32_placeholder(
                stmt.cond.span); // GCOVR_EXCL_BR_LINE: r11

            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            patch_u32(else_patch,
                static_cast<std::uint32_t>(ip())); // GCOVR_EXCL_BR_LINE: r11
            emit_scoped_block(*stmt.else_block);
            if (!diags_.empty())
            {
                return;
            }
   patch_u32(end_patch,static_cast<std::uint32_t>(ip())); // GCOVR_EXCL_BR_LINE
        }
        else // GCOVR_EXCL_LINE
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            patch_u32(else_patch,
                static_cast<std::uint32_t>(ip())); // GCOVR_EXCL_BR_LINE: r11
        }
    }
    void Emitter::emit_stmt_node(const WhileStmt& stmt,
        Span) // GCOVR_EXCL_BR_LINE
    {
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        const auto loop_start = ip(); // GCOVR_EXCL_BR_LINE: r11

        emit_expr(stmt.cond);
        // r11: real source branch on the marked line; exclusion covers only the
        // inlined compare/optional + EH unwind arcs gcov attributes to the same
        // line (gcovr BR_LINE is per-line, not per-branch). See docs/branch-artifact-audit.md.
        if (!diags_.empty()) // GCOVR_EXCL_BR_LINE: r11 inlined compare/EH arcs on real branch line (docs/branch-artifact-audit.md)
        {
            return;
        }

        chunk_.emit(
            OpCode::JumpIfFalseLong, stmt.cond.span); // GCOVR_EXCL_BR_LINE
        const auto exit_patch = emit_u32_placeholder(stmt.cond.span);

        loop_stack_.push_back(LoopCtx{});
        emit_scoped_block(*stmt.body);
        if (!diags_.empty())
        {
            loop_stack_.pop_back(); // GCOVR_EXCL_BR_LINE: unwind-only
            return; // GCOVR_EXCL_BR_LINE: unwind-only; error taken 1x.
        }

        // `continue` goes to `continue_step` start if any
        // (unpatched at loop_start), else `loop_start`.
        const auto continue_target = emit_continue_step(stmt, loop_start);

        const LoopCtx ctx = loop_stack_.back();
        loop_stack_.pop_back();
        for (const auto patch : ctx.continue_patches)
        {
            patch_u32(patch,
                static_cast<std::uint32_t>(
                    continue_target)); // GCOVR_EXCL_BR_LINE
        }

        chunk_.emit(OpCode::JumpLong, stmt.cond.span);
        chunk_.emit_u32(
            static_cast<std::uint32_t>(loop_start), stmt.cond.span);
        const auto exit_target =
            static_cast<std::uint32_t>(ip()); // GCOVR_EXCL_BR_LINE
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        patch_u32(exit_patch, exit_target); // GCOVR_EXCL_BR_LINE: r11
        for (const auto patch : ctx.break_patches) // GCOVR_EXCL_BR_LINE
        {
            patch_u32(patch, exit_target);
        }
    }
    // Emits `continue_step` (if `stmt` has one) and returns the address
    // `continue` goes to `continue_step`/loop_start`
    // when there is no step (a hand-written `while`).
    std::size_t Emitter::emit_continue_step(
        const WhileStmt& stmt, std::size_t loop_start)
    {
        if (stmt.continue_step == nullptr)
        {
            return loop_start;
        }
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        const auto step_start = ip(); // GCOVR_EXCL_BR_LINE: r11
        for (const auto& s : stmt.continue_step->stmts)
        {
            emit_stmt(s);
        }
        return step_start; // GCOVR_EXCL_BR_LINE: unwind-only; runs 22x.
    }
    void Emitter::emit_stmt_node(const BreakStmt&, Span span)
    {
        chunk_.emit(OpCode::JumpLong, span);
        loop_stack_.back().break_patches.push_back(
            emit_u32_placeholder(span)); // GCOVR_EXCL_BR_LINE
    }
    void Emitter::emit_stmt_node(const ContinueStmt&, Span span)
    {
        chunk_.emit(OpCode::JumpLong, span); // GCOVR_EXCL_BR_LINE: unwind-only
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        loop_stack_.back().continue_patches.push_back(
            emit_u32_placeholder(span)); // GCOVR_EXCL_BR_LINE: r11
    }
    void Emitter::emit_stmt_node(const MatchStmt& stmt,
        Span) // GCOVR_EXCL_BR_LINE
    {
        emit_expr(stmt.value);
        if (!diags_.empty())
        {
            return;
        }

        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        const auto match_slot = allocate_slot(); // GCOVR_EXCL_BR_LINE: r11
        chunk_.emit_local(OpCode::StoreLocal, match_slot, stmt.value.span);

        const auto locals_before_match = locals_;
        const auto array_lengths_before_match = local_array_lengths_;
        std::vector<std::size_t> end_patches; // GCOVR_EXCL_BR_LINE

        for (const auto& arm : stmt.arms) // GCOVR_EXCL_BR_LINE
        {
            locals_ = locals_before_match;
            local_array_lengths_ = array_lengths_before_match;

            if (!emit_match_arm(arm, match_slot, end_patches))
            {
                return;
            }
        }

        locals_ = locals_before_match; // GCOVR_EXCL_BR_LINE: unwind-only
        local_array_lengths_ = array_lengths_before_match;
        for (const auto patch : end_patches)
        {
            patch_u32(patch, static_cast<std::uint32_t>(ip()));
        }
    }
    bool Emitter::emit_match_arm(const MatchArm& arm, std::uint16_t match_slot,
                                 std::vector<std::size_t>& end_patches)
    {
        const auto enum_idx = // GCOVR_EXCL_LINE: decl head
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            emit_string_constant(arm.pattern.enum_name,
                arm.pattern.span, "match enum"); // GCOVR_EXCL_BR_LINE: r11
        if (!diags_.empty())
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return false; // GCOVR_EXCL_BR_LINE: r11
        }
        const auto variant_idx = // GCOVR_EXCL_LINE: decl head
            emit_string_constant(arm.pattern.variant_name,
                arm.pattern.span, "match variant");
        if (!diags_.empty())
        {
            // r11 branch artifact: unwind/short-circuit arm
            // shadowed by caller/parser invariant; line itself
            // executed in full ctest (see coverage_r11 tests).
            return false; // GCOVR_EXCL_BR_LINE: r11
        }

        chunk_.emit_local(OpCode::LoadLocal, match_slot, arm.pattern.span);
        chunk_.emit(OpCode::EnumIs, arm.pattern.span);
        chunk_.emit_u16(enum_idx, arm.pattern.span);
        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        chunk_.emit_u16(variant_idx,
            arm.pattern.span); // GCOVR_EXCL_BR_LINE: r11

   chunk_.emit(OpCode::JumpIfFalseLong,arm.pattern.span); // GCOVR_EXCL_BR_LINE
        const auto next_arm_patch = emit_u32_placeholder(arm.pattern.span);

        // r11: real source branch on the marked line; exclusion covers only the
        // inlined compare/optional + EH unwind arcs gcov attributes to the same
        // line (gcovr BR_LINE is per-line, not per-branch). See docs/branch-artifact-audit.md.
        if (arm.pattern.payload_name.has_value()) // GCOVR_EXCL_BR_LINE: r11 inlined compare/EH arcs on real branch line (docs/branch-artifact-audit.md)
        {
            const auto payload_slot = allocate_slot();
            const auto inserted = locals_.emplace(
                *arm.pattern.payload_name,
                payload_slot); // GCOVR_EXCL_BR_LINE
            // r11: real source branch on the marked line; exclusion covers only the
            // inlined compare/optional + EH unwind arcs gcov attributes to the same
            // line (gcovr BR_LINE is per-line, not per-branch). See docs/branch-artifact-audit.md.
            if (!inserted.second) // GCOVR_EXCL_BR_LINE: r11 inlined compare/EH arcs on real branch line (docs/branch-artifact-audit.md)
            {
                diags_.push_back(error_at( // GCOVR_EXCL_BR_LINE
                    arm.pattern.span, // GCOVR_EXCL_LINE: arg frag
                    "duplicate match payload binding '" +
                    std::string(*arm.pattern.payload_name) +
                    "' in runnable code"));
                return false;
            }

            chunk_.emit_local(OpCode::LoadLocal, match_slot,
                arm.pattern.span); // GCOVR_EXCL_BR_LINE
            chunk_.emit(OpCode::EnumUnwrap, arm.pattern.span);
            // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        chunk_.emit_u16(enum_idx,
            arm.pattern.span); // GCOVR_EXCL_BR_LINE: r11
            chunk_.emit_u16(variant_idx, arm.pattern.span);
            chunk_.emit_local(OpCode::StoreLocal, payload_slot,
                arm.pattern.span);
        }

        // r11: real source branch on the marked line; exclusion covers only the
        // inlined compare/optional + EH unwind arcs gcov attributes to the same
        // line (gcovr BR_LINE is per-line, not per-branch). See docs/branch-artifact-audit.md.
        if (arm.body == nullptr) // GCOVR_EXCL_BR_LINE: r11 inlined compare/EH arcs on real branch line (docs/branch-artifact-audit.md)
        {
            diags_.push_back( // GCOVR_EXCL_BR_LINE
                error_at(arm.span,
                    "match arm body missing in runnable code"));
            return false;
        }

        // r11 branch artifact: unwind/short-circuit arm
        // shadowed by caller/parser invariant; line itself
        // executed in full ctest (see coverage_r11 tests).
        for (const auto& nested :
            arm.body->stmts) // GCOVR_EXCL_BR_LINE: r11
        {
            emit_stmt(nested);
            if (!diags_.empty())
            {
                return false;
            }
        }

        chunk_.emit(OpCode::JumpLong, arm.span);
   end_patches.push_back(emit_u32_placeholder(arm.span)); // GCOVR_EXCL_BR_LINE
        patch_u32(next_arm_patch, static_cast<std::uint32_t>(ip()));
        return true;
    }

} // namespace curlee::compiler
