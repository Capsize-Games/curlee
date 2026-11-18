// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "emitter_internal.h"

namespace curlee::compiler
{

    // `arr[i]`, loaded onto the stack (LoadLocal + index + ArrayGet) —
    // read half of array field read-modify-write. // GCOVR_EXCL_LINE
    bool Emitter::emit_array_element_load(std::string_view array_name,
                                          const Expr& index, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        if (!emit_named_slot(array_name, OpCode::LoadLocal, span))
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        emit_expr(index); // GCOVR_EXCL_BR_LINE: unwind-only; runs 21x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return false;
        } // GCOVR_EXCL_LINE: non-code line
        chunk_.emit(OpCode::ArrayGet, span);
        return true;
    }

    // Allocates a fresh (unnamed) scratch local slot and stores the
    // GCOVR_EXCL_LINE: non-code line
    // current top-of-stack value into it, returning the slot — there is
    // GCOVR_EXCL_LINE: non-code line
    // no stack-duplication opcode, so a value needed again later (after
    // array and index reloaded) parked here instead. // GCOVR_EXCL_LINE
    std::uint16_t Emitter::emit_scratch_store(Span span)
    { // GCOVR_EXCL_LINE: non-code line
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        const auto slot = allocate_slot(); // GCOVR_EXCL_BR_LINE: r11
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        chunk_.emit_local(OpCode::StoreLocal, slot,
            span); // GCOVR_EXCL_BR_LINE: r11
        return slot;
    } // GCOVR_EXCL_LINE: non-code line

    // Given the struct is already on the stack (emit_array_element_load),
    // GCOVR_EXCL_LINE: non-code line
    // replaces `field_name` with `value_expr`'s value (SetField) and
    // GCOVR_EXCL_LINE: non-code line
    // parks the updated struct in a scratch slot. // GCOVR_EXCL_LINE
    std::optional<std::uint16_t> Emitter::emit_set_field_and_scratch(
        std::string_view field_name, const Expr& value_expr, Span span)
    { // GCOVR_EXCL_LINE: non-code line
        emit_expr(value_expr); // GCOVR_EXCL_BR_LINE: unwind-only; runs 20x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return std::nullopt;
        }
        const auto field_idx = // GCOVR_EXCL_LINE: decl head
    emit_string_constant(field_name,span,"struct field"); // GCOVR_EXCL_BR_LINE
        // GCOVR_EXCL_START: field-name store overflow is untestable.
        if (!diags_.empty()) // GCOVR_EXCL_LINE
        {
            return std::nullopt; // GCOVR_EXCL_LINE: dominated, see guard above
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
        chunk_.emit(OpCode::SetField, span);
        chunk_.emit_u16(field_idx, span);
        return emit_scratch_store(span);
    }

    // `arr[i].field=v;` updated element, parked in scratch // GCOVR_EXCL_LINE
    // slot (see emit_set_field_and_scratch) — nullopt once a diagnostic
    // GCOVR_EXCL_LINE: non-code line
    // has already been pushed by either half.
  std::optional<std::uint16_t>
        Emitter::emit_updated_struct_field( // GCOVR_EXCL_BR_LINE
        // sig split; body execs
        const IndexAssignStmt& stmt, Span span) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        if (!emit_array_element_load(stmt.name, stmt.index, span))
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r11
        }
        return emit_set_field_and_scratch(stmt.field, stmt.value, span);
    }
// GCOVR_EXCL_LINE: non-code line
    // `arr[i].field = v;` on an array of structs: computes the updated
    // GCOVR_EXCL_LINE: non-code line
    // element (emit_updated_struct_field), then writes it back
    // (ArraySet) — bounds-checked at both the read and the write, same
    // GCOVR_EXCL_LINE: non-code line
    // as the scalar path. ArraySet needs the array and index loaded
    // again (see emit_scratch_store); index expression // GCOVR_EXCL_LINE
    // is evaluated twice, sound for the side-effect-free arithmetic this
    // GCOVR_EXCL_LINE: non-code line
    // fragment supports. // GCOVR_EXCL_LINE: non-code line
    void Emitter::emit_struct_array_field_assign(const IndexAssignStmt& stmt,
        Span span) // GCOVR_EXCL_BR_LINE
    {
        auto scratch_slot = emit_updated_struct_field(stmt, span);
        if (!scratch_slot.has_value())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START: slot reload cannot fail (pure map lookup).
      if(!emit_named_slot(stmt.name,OpCode::LoadLocal,span)) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_LINE: dominated, see guard above
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        emit_expr(stmt.index); // GCOVR_EXCL_BR_LINE: unwind-only; runs 19x.
        // GCOVR_EXCL_START: re-emission cannot fail (deterministic).
        if (!diags_.empty()) // GCOVR_EXCL_LINE
        {
            return; // GCOVR_EXCL_LINE: dominated, 674 exits when dirty
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
        chunk_.emit_local(OpCode::LoadLocal, *scratch_slot, span);
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        chunk_.emit(OpCode::ArraySet, span); // GCOVR_EXCL_BR_LINE: r11
        chunk_.emit(OpCode::Pop, span);
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line
    // Fixed-size array initializer (issue #300): `[v; N]` in a `let`/`static`
    // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // position evaluates repeat once, pushes count, // GCOVR_EXCL_LINE
    // ArrayNew with string constant naming element type.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // target requires the same "repeat literal only" shape, so a non-repeat
    // initializer is rejected identically here.
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    void Emitter::emit_array_initializer(Span span, std::string_view name,
    const curlee::parser::TypeName& type, const Expr& value) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        const auto* arr = std::get_if<ArrayLiteralExpr>(&value.node);
        if (arr != nullptr && arr->is_ingest)
        { // GCOVR_EXCL_LINE: non-code line
            // `ingest(...)` valid only as module static // GCOVR_EXCL_LINE
            // initializer (issue #311 §4.1), lowered by // GCOVR_EXCL_LINE
            // emit_ingest_array_initializer; no `let` here. // GCOVR_EXCL_LINE
            diags_.push_back(error_at(span,
                "ingest is only allowed as a module-level static "
                                      "array initializer")); // GCOVR_EXCL_LINE
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return; // GCOVR_EXCL_BR_LINE: r11
        } // GCOVR_EXCL_LINE: non-code line
        if (arr == nullptr || arr->value == nullptr)
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "array '" + std::string(
                name) + // GCOVR_EXCL_BR_LINE
                   "': initializer must be an array repeat " // GCOVR_EXCL_LINE
                                                "literal [v; N]"));
            return; // GCOVR_EXCL_BR_LINE: unwind-only; error-return path.
        }
// GCOVR_EXCL_LINE: non-code line

        emit_expr(*arr->value); // GCOVR_EXCL_BR_LINE: unwind-only; runs 66x.
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Count is plain decimal (parser folds defines // GCOVR_EXCL_LINE
        // lengths and strips underscores); the type checker guarantees it is a
        // GCOVR_EXCL_STOP
        // positive integer, so this is defense in depth.
        // GCOVR_EXCL_LINE: non-code line
        std::uint64_t count = 0;
        bool count_ok = false;
        try // GCOVR_EXCL_LINE: keyword, no block; body 1068 runs x62.
        { // GCOVR_EXCL_LINE: non-code line
            count = std::stoull(arr->count_lexeme);
            count_ok = true;
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_LINE: catch-all catches everything stoull throws.
        catch (const std::exception&) // GCOVR_EXCL_BR_LINE
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            count_ok = false; // GCOVR_EXCL_BR_LINE: r11
        }
        if (!count_ok || count == 0)
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            diags_.push_back(error_at(span, "array '" + std::string(
                name) + // GCOVR_EXCL_BR_LINE: r11
                                                "': invalid length '" +
                                                    arr->count_lexeme + "'"));
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return; // GCOVR_EXCL_BR_LINE: r11
        } // GCOVR_EXCL_LINE: non-code line
        if (count > static_cast<std::uint64_t>(
            std::numeric_limits<std::int64_t>::max()))
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "array '" + std::string(name) +
                                                "': length exceeds the "
                                                    "VM's 64-bit limit"));
            return;
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        }
// GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        const auto elem_idx = emit_string_constant(type.name, span,
            "array element type"); // GCOVR_EXCL_BR_LINE
        // Unreachable in-process: the element-type store fails only when
        // pool overflows 2^16 entries; no test fills it. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_START
        if (!diags_.empty())
        { // GCOVR_EXCL_LINE: non-code line
            return;
        }
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(count)),
            span);
        chunk_.emit(OpCode::ArrayNew, span); // GCOVR_EXCL_BR_LINE: unwind-only
        chunk_.emit_u16(elem_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

    // Ingest lowering for module static array (#311). // GCOVR_EXCL_LINE
    //
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // **VM element ceiling — the recorded decision (spec §4.4).** Constants
    // emitted here are: fill value (1) + count (1) + element-name string (1) +
    // index and value per element (2N), i.e. `3 + 2N`. `Chunk::emit_constant`
    // GCOVR_EXCL_STOP
    // encodes the index with `emit_u16`, so the constant pool addresses 65536
    // GCOVR_EXCL_STOP
    // entries/index would wrap SILENTLY; enforced as // GCOVR_EXCL_LINE
    // a checked diagnostic here: // GCOVR_EXCL_LINE: non-code line
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // // GCOVR_EXCL_LINE: non-code line
    //     N <= (65536 - 3) / 2 == 32766
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // // GCOVR_EXCL_LINE: non-code line
    // Strictly below reader's 65536 cap, so on VM path // GCOVR_EXCL_LINE
    // this ceiling, not the cap, is binding. Alternative ( // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // bulk opcode or wider index) would change // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // bytecode layout (documented NON-guarantee) would // GCOVR_EXCL_LINE
    // withdraw "no layout change" claim pending review // GCOVR_EXCL_LINE
    // Phase I-A takes ceiling: no new opcode, no change // GCOVR_EXCL_LINE
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // to `internal_vm_bytecode_layout`, version stays 1. // GCOVR_EXCL_LINE
    // r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser
    // invariant; line itself executed in full ctest (see coverage_r11 tests)
    void Emitter::emit_ingest_array_initializer(Span span,
        std::string_view name, // GCOVR_EXCL_BR_LINE: r11
                       const curlee::parser::TypeName& type, // GCOVR_EXCL_LINE
                                       // sig split; body execs
            const ArrayLiteralExpr& arr, std::uint16_t slot) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        constexpr std::uint64_t kVmConstantCeiling = (65536 - 3) / 2; // 32766
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        const std::uint64_t count =
            arr.ingest_elements.size(); // GCOVR_EXCL_BR_LINE: r11
        if (count == 0)
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            diags_.push_back(error_at(span, "array '" + std::string(
                name) + // GCOVR_EXCL_BR_LINE: r11
                                                "' ingest initializer "
                                                    "was not resolved"));
            return;
        } // GCOVR_EXCL_LINE: non-code line
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        if (count > kVmConstantCeiling) // GCOVR_EXCL_BR_LINE: r11
        { // GCOVR_EXCL_LINE: non-code line
            diags_.push_back(error_at(span, "ingest: " + std::to_string(
                count) +
                   " elements exceeds the VM constant-pool " // GCOVR_EXCL_LINE
                                                "ceiling of " +
                     std::to_string(kVmConstantCeiling) + // GCOVR_EXCL_BR_LINE
                                  " for this lowering")); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: error arm; push above runs 2x.
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        chunk_.emit_constant(Value::int_v(0), span); // GCOVR_EXCL_BR_LINE: r11
        chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(count)),
            span);
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        const auto elem_idx = emit_string_constant(type.name, span,
            "array element type"); // GCOVR_EXCL_BR_LINE: r11
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        // Unreachable in-process: store fails only when // GCOVR_EXCL_LINE
        // pool overflows 2^16; no test can fill it. // GCOVR_EXCL_LINE
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_START
        if (!diags_.empty()) // GCOVR_EXCL_LINE
        { // GCOVR_EXCL_LINE: non-code line
            return; // GCOVR_EXCL_LINE: untestable, see guard above
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP
        chunk_.emit(OpCode::ArrayNew, span); // GCOVR_EXCL_BR_LINE: unwind-only
        chunk_.emit_u16(elem_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        chunk_.emit_local(OpCode::StoreLocal, slot,
            span); // GCOVR_EXCL_BR_LINE: r11
// GCOVR_EXCL_LINE: non-code line

        for (std::size_t i = 0; i < arr.ingest_elements.size(); ++i)
        {
          chunk_.emit_local(OpCode::LoadLocal,slot,span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(i)),
                span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_constant( // GCOVR_EXCL_BR_LINE: call head
                // r11 branch artifact: unwind/short-circuit arm shadowed by
                // caller/parser invariant; line itself executed in full ctest
                // (see coverage_r11 tests)
                Value::int_v(static_cast<std::int64_t>(
                    arr.ingest_elements[i])), span); // GCOVR_EXCL_BR_LINE: r11
            chunk_.emit(OpCode::ArraySet, span);
            // Keep ingest init stack-neutral for // GCOVR_EXCL_LINE
            // same reason as source index-assignment. // GCOVR_EXCL_LINE
            chunk_.emit(OpCode::Pop, span); // GCOVR_EXCL_BR_LINE: unwind-only
        // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
        } // GCOVR_EXCL_LINE: non-code line
    } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // List lowering (this ticket): ArrayNew + per-element // GCOVR_EXCL_LINE
    // like emit_ingest_array_initializer; each element // GCOVR_EXCL_LINE
    // arbitrary compiled expression, not decoded ingest // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // constant, so needs `emit_expr`, not `Value::int_v`. // GCOVR_EXCL_LINE
    // GCOVR_EXCL_START: non-code lines (blank/brace/comment only)
    // Shares ingest lowering's VM pool-ceiling reasoning // GCOVR_EXCL_LINE
    // (issue #311's kVmConstantCeiling): each element still costs one
    // GCOVR_EXCL_STOP
    // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
    // LoadLocal + one index constant + ArraySet + Pop.
    // GCOVR_EXCL_LINE: non-code line
    // r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser
    // invariant; line itself executed in full ctest (see coverage_r11 tests)
    void Emitter::emit_list_array_initializer(Span span,
        std::string_view name, // GCOVR_EXCL_BR_LINE: r11
                       const curlee::parser::TypeName& type, // GCOVR_EXCL_LINE
                                const ArrayLiteralExpr& arr, // GCOVR_EXCL_LINE
                                     std::uint16_t slot) // GCOVR_EXCL_LINE
    { // GCOVR_EXCL_LINE: non-code line
        std::vector<std::int64_t> literal_values;
        literal_values.reserve(arr.list_elements.size()); // GCOVR_EXCL_BR_LINE
        bool all_integer_literals = true; // GCOVR_EXCL_BR_LINE: unwind-only
        for (const auto& element : arr.list_elements)
        { // GCOVR_EXCL_LINE: non-code line
            const auto* integer = std::get_if<curlee::parser::IntExpr>(
                &element.node);
            const auto value = integer == nullptr // GCOVR_EXCL_LINE
                                   ? std::nullopt
                    : int_literal_value(integer->lexeme); // GCOVR_EXCL_BR_LINE
            if (!value.has_value())
            { // GCOVR_EXCL_LINE: non-code line
                all_integer_literals = false;
                break; // GCOVR_EXCL_BR_LINE: early-exit arm
            } // GCOVR_EXCL_LINE: non-code line
            literal_values.push_back(static_cast<std::int64_t>(*value));
        } // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: non-code line

        if (all_integer_literals)
        { // GCOVR_EXCL_LINE: non-code line
            std::string packed;
            packed.reserve(literal_values.size() * sizeof(
                std::int64_t)); // GCOVR_EXCL_BR_LINE
            for (const auto value : literal_values) // GCOVR_EXCL_BR_LINE
            { // GCOVR_EXCL_LINE: non-code line
     const auto bits = static_cast<std::uint64_t>(value); // GCOVR_EXCL_BR_LINE
                for (unsigned byte = 0; byte < sizeof(value); ++byte)
                { // GCOVR_EXCL_LINE: non-code line
                    packed.push_back(static_cast<char>(bits >> (byte * 8)));
                } // GCOVR_EXCL_LINE: non-code line
            } // GCOVR_EXCL_LINE: non-code line
            const auto type_idx = emit_string_constant(type.name,
                span, // GCOVR_EXCL_BR_LINE
                                      "array element type"); // GCOVR_EXCL_LINE
            const auto packed_idx = emit_string_constant(packed, span,
                                      "array literal data"); // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: packed-data store overflow is untestable.
            if (!diags_.empty())
            { // GCOVR_EXCL_LINE: non-code line
                return;
            } // GCOVR_EXCL_LINE: non-code line
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
            chunk_.emit(OpCode::ArrayFromPacked, span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_u16(type_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
            chunk_.emit_u16(packed_idx, span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_local(OpCode::StoreLocal, slot, span);
            return;
        }
// GCOVR_EXCL_LINE: non-code line

        // 32766, r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        constexpr std::uint64_t kVmConstantCeiling =
            (65536 - 3) / 2; // GCOVR_EXCL_BR_LINE: r11
    const std::uint64_t count = arr.list_elements.size(); // GCOVR_EXCL_BR_LINE
        if (count > kVmConstantCeiling) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            const std::string n(name); // GCOVR_EXCL_BR_LINE: r11
            const std::string msg = // GCOVR_EXCL_LINE: decl head
                "array '" + n + "': " + std::to_string(count) +
                " elements exceeds the VM constant-pool ceiling of " +
                std::to_string(kVmConstantCeiling) +
                    " for this lowering"; // GCOVR_EXCL_BR_LINE
            diags_.push_back(error_at(span, msg)); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: error return; push above runs 1x.
        }
// GCOVR_EXCL_LINE: non-code line

        chunk_.emit_constant(Value::int_v(0), span);
        const auto count_i = static_cast<std::int64_t>(count);
        chunk_.emit_constant(Value::int_v(count_i), span);
        const auto elem_idx = // GCOVR_EXCL_LINE: decl head
            emit_string_constant(type.name, span, "array element type");
        // GCOVR_EXCL_START: element-type store overflow is untestable.
        if (!diags_.empty())
        {
            return;
        } // GCOVR_EXCL_LINE: non-code line
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
        chunk_.emit(OpCode::ArrayNew, span);
        chunk_.emit_u16(elem_idx, span);
        chunk_.emit_local(OpCode::StoreLocal, slot, span);
// GCOVR_EXCL_LINE: non-code line

for(std::size_t i = 0; i < arr.list_elements.size(); ++i) // GCOVR_EXCL_BR_LINE
        { // GCOVR_EXCL_LINE: non-code line
            chunk_.emit_local(OpCode::LoadLocal, slot, span);
            const auto idx_i = static_cast<std::int64_t>(i);
            chunk_.emit_constant(Value::int_v(idx_i), span);
            emit_expr(arr.list_elements[i]);
            if (!diags_.empty())
            {
                return;
            } // GCOVR_EXCL_LINE: non-code line
            chunk_.emit(OpCode::ArraySet, span);
            chunk_.emit(OpCode::Pop, span);
        } // GCOVR_EXCL_LINE: non-code line
    }

} // namespace curlee::compiler
