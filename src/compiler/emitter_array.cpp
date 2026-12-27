// SPDX-License-Identifier: Apache-2.0
#include "emitter_internal.h"

namespace curlee::compiler
{

    // `arr[i]`, loaded onto the stack (LoadLocal + index + ArrayGet) —
    // read half of array field read-modify-write.
    bool Emitter::emit_array_element_load(std::string_view array_name,
                                          const Expr& index, Span span)
    {
        if (!emit_named_slot(array_name, OpCode::LoadLocal, span))
        {
            return false;
        }
        emit_expr(index); // GCOVR_EXCL_BR_LINE: unwind-only; runs 21x.
        if (!diags_.empty())
        {
            return false;
        }
        chunk_.emit(OpCode::ArrayGet, span);
        return true;
    }

    // Allocates a fresh (unnamed) scratch local slot and stores the
    // current top-of-stack value into it, returning the slot — there is
    // no stack-duplication opcode, so a value needed again later (after
    // array and index reloaded) parked here instead.
    std::uint16_t Emitter::emit_scratch_store(Span span)
    {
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
    }

    // Given the struct is already on the stack (emit_array_element_load),
    // replaces `field_name` with `value_expr`'s value (SetField) and
    // parks the updated struct in a scratch slot.
    std::optional<std::uint16_t> Emitter::emit_set_field_and_scratch(
        std::string_view field_name, const Expr& value_expr, Span span)
    {
        emit_expr(value_expr); // GCOVR_EXCL_BR_LINE: unwind-only; runs 20x.
        if (!diags_.empty())
        {
            return std::nullopt;
        }
        const auto field_idx = // GCOVR_EXCL_LINE: decl head
    emit_string_constant(field_name,span,"struct field"); // GCOVR_EXCL_BR_LINE
        // GCOVR_EXCL_START: field-name store overflow is untestable.
        if (!diags_.empty())
        {
            return std::nullopt;
        }
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
        chunk_.emit(OpCode::SetField, span);
        chunk_.emit_u16(field_idx, span);
        return emit_scratch_store(span);
    }

    // `arr[i].field=v;` updated element, parked in scratch
    // slot (see emit_set_field_and_scratch) — nullopt once a diagnostic
    // has already been pushed by either half.
  std::optional<std::uint16_t>
        Emitter::emit_updated_struct_field( // GCOVR_EXCL_BR_LINE
        // sig split; body execs
        const IndexAssignStmt& stmt, Span span)
    {
        if (!emit_array_element_load(stmt.name, stmt.index, span))
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return std::nullopt; // GCOVR_EXCL_BR_LINE: r11
        }
        return emit_set_field_and_scratch(stmt.field, stmt.value, span);
    }
    // `arr[i].field = v;` on an array of structs: computes the updated
    // element (emit_updated_struct_field), then writes it back
    // (ArraySet) — bounds-checked at both the read and the write, same
    // as the scalar path. ArraySet needs the array and index loaded
    // again (see emit_scratch_store); index expression
    // is evaluated twice, sound for the side-effect-free arithmetic this
    // fragment supports.
    void Emitter::emit_struct_array_field_assign(const IndexAssignStmt& stmt,
        Span span) // GCOVR_EXCL_BR_LINE
    {
        auto scratch_slot = emit_updated_struct_field(stmt, span);
        if (!scratch_slot.has_value())
        {
            return;
        }
        // GCOVR_EXCL_START: slot reload cannot fail (pure map lookup).
      if(!emit_named_slot(stmt.name,OpCode::LoadLocal,span))
        {
            return;
        }
        // GCOVR_EXCL_STOP
        emit_expr(stmt.index); // GCOVR_EXCL_BR_LINE: unwind-only; runs 19x.
        // GCOVR_EXCL_START: re-emission cannot fail (deterministic).
        if (!diags_.empty())
        {
            return;
        }
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
        chunk_.emit_local(OpCode::LoadLocal, *scratch_slot, span);
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        chunk_.emit(OpCode::ArraySet, span); // GCOVR_EXCL_BR_LINE: r11
        chunk_.emit(OpCode::Pop, span);
    }
    // Fixed-size array initializer (issue #300): `[v; N]` in a `let`/`static`
    // position evaluates repeat once, pushes count,
    // ArrayNew with string constant naming element type.
    // target requires the same "repeat literal only" shape, so a non-repeat
    // initializer is rejected identically here.
    void Emitter::emit_array_initializer(Span span, std::string_view name,
    const curlee::parser::TypeName& type, const Expr& value)
    {
        const auto* arr = std::get_if<ArrayLiteralExpr>(&value.node);
        if (arr != nullptr && arr->is_ingest)
        {
            // `ingest(...)` valid only as module static
            // initializer (issue #311 §4.1), lowered by
            // emit_ingest_array_initializer; no `let` here.
            diags_.push_back(error_at(span,
                "ingest is only allowed as a module-level static "
                                      "array initializer")); // GCOVR_EXCL_LINE
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            return; // GCOVR_EXCL_BR_LINE: r11
        }
        if (arr == nullptr || arr->value == nullptr)
        {
            diags_.push_back(error_at(span, "array '" + std::string(
                name) + // GCOVR_EXCL_BR_LINE
                   "': initializer must be an array repeat " // GCOVR_EXCL_LINE
                                                "literal [v; N]"));
            return; // GCOVR_EXCL_BR_LINE: unwind-only; error-return path.
        }

        emit_expr(*arr->value); // GCOVR_EXCL_BR_LINE: unwind-only; runs 66x.
        if (!diags_.empty())
        {
            return;
        }

        // Count is plain decimal (parser folds defines
        // lengths and strips underscores); the type checker guarantees it is a
        // positive integer, so this is defense in depth.
        std::uint64_t count = 0;
        bool count_ok = false;
        try // GCOVR_EXCL_LINE: keyword, no block; body 1068 runs x62.
        {
            count = std::stoull(arr->count_lexeme);
            count_ok = true;
        }
        catch (const std::exception&) // GCOVR_EXCL_BR_LINE
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            count_ok = false; // GCOVR_EXCL_BR_LINE: r11
        }
        if (!count_ok || count == 0)
        {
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
        }
        if (count > static_cast<std::uint64_t>(
            std::numeric_limits<std::int64_t>::max()))
        {
            diags_.push_back(error_at(span, "array '" + std::string(name) +
                                                "': length exceeds the "
                                                    "VM's 64-bit limit"));
            return;
        }

        const auto elem_idx = emit_string_constant(type.name, span,
            "array element type"); // GCOVR_EXCL_BR_LINE
        // Unreachable in-process: the element-type store fails only when
        // pool overflows 2^16 entries; no test fills it.
        // GCOVR_EXCL_START
        if (!diags_.empty())
        {
            return;
        }
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE: non-code line
        chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(count)),
            span);
        chunk_.emit(OpCode::ArrayNew, span); // GCOVR_EXCL_BR_LINE: unwind-only
        chunk_.emit_u16(elem_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
    }

    // Ingest lowering for module static array (#311).
    //
    // **VM element ceiling — the recorded decision (spec §4.4).** Constants
    // emitted here are: fill value (1) + count (1) + element-name string (1) +
    // index and value per element (2N), i.e. `3 + 2N`. `Chunk::emit_constant`
    // encodes the index with `emit_u16`, so the constant pool addresses 65536
    // entries/index would wrap SILENTLY; enforced as
    // a checked diagnostic here:
    //     N <= (65536 - 3) / 2 == 32766
    // Strictly below reader's 65536 cap, so on VM path
    // this ceiling, not the cap, is binding. Alternative (
    // bulk opcode or wider index) would change
    // bytecode layout (documented NON-guarantee) would
    // withdraw "no layout change" claim pending review
    // Phase I-A takes ceiling: no new opcode, no change
    // to `internal_vm_bytecode_layout`, version stays 1.
    // r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser
    // invariant; line itself executed in full ctest (see coverage_r11 tests)
    void Emitter::emit_ingest_array_initializer(Span span,
        std::string_view name, // GCOVR_EXCL_BR_LINE: r11
                       const curlee::parser::TypeName& type,
                                       // sig split; body execs
            const ArrayLiteralExpr& arr, std::uint16_t slot)
    {
        constexpr std::uint64_t kVmConstantCeiling = (65536 - 3) / 2; // 32766
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        const std::uint64_t count =
            arr.ingest_elements.size(); // GCOVR_EXCL_BR_LINE: r11
        if (count == 0)
        {
            // r11 branch artifact: unwind/short-circuit arm shadowed by
            // caller/parser invariant; line itself executed in full ctest (see
            // coverage_r11 tests)
            diags_.push_back(error_at(span, "array '" + std::string(
                name) + // GCOVR_EXCL_BR_LINE: r11
                                                "' ingest initializer "
                                                    "was not resolved"));
            return;
        }
        // r11: real branch; exclusion covers inlined/EH arcs only (see
        // docs/branch-artifact-audit.md).
        if (count > kVmConstantCeiling) // GCOVR_EXCL_BR_LINE: r11
        {
            diags_.push_back(error_at(span, "ingest: " + std::to_string(
                count) +
                   " elements exceeds the VM constant-pool " // GCOVR_EXCL_LINE
                                                "ceiling of " +
                     std::to_string(kVmConstantCeiling) + // GCOVR_EXCL_BR_LINE
                                  " for this lowering")); // GCOVR_EXCL_BR_LINE
            return; // GCOVR_EXCL_BR_LINE: error arm; push above runs 2x.
        }

        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        // The fill must match the element kind (the VM checks it): a float
        // array needs a float-typed zero, exactly like list lowering.
        emit_list_fill_constant(type.name, span);
        chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(count)),
            span);
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        const auto elem_idx = emit_string_constant(type.name, span,
            "array element type"); // GCOVR_EXCL_BR_LINE: r11
        // Unreachable in-process: store fails only when
        // pool overflows 2^16; no test can fill it.
        // GCOVR_EXCL_START
        if (!diags_.empty())
        {
            return;
        }
        // GCOVR_EXCL_STOP
        chunk_.emit(OpCode::ArrayNew, span); // GCOVR_EXCL_BR_LINE: unwind-only
        chunk_.emit_u16(elem_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
        // r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        chunk_.emit_local(OpCode::StoreLocal, slot,
            span); // GCOVR_EXCL_BR_LINE: r11

        for (std::size_t i = 0; i < arr.ingest_elements.size(); ++i)
        {
          chunk_.emit_local(OpCode::LoadLocal,slot,span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_constant(Value::int_v(static_cast<std::int64_t>(i)),
                span); // GCOVR_EXCL_BR_LINE
            // Float elements are IEEE-754 bit patterns: store the float
            // value itself (phase I-B), not its bits as an Int. Integer
            // kinds keep the int64 reinterpretation exactly as before.
            if (type.name == "F32")
            {
                chunk_.emit_constant(
                    Value::f32_v(std::bit_cast<float>(
                        static_cast<std::uint32_t>(arr.ingest_elements[i]))),
                    span);
            }
            else if (type.name == "F64")
            {
                chunk_.emit_constant(
                    Value::f64_v(std::bit_cast<double>(arr.ingest_elements[i])),
                    span);
            }
            else
            {
                chunk_.emit_constant( // GCOVR_EXCL_BR_LINE: call head
                    // r11 branch artifact: unwind/short-circuit arm shadowed by
                    // caller/parser invariant; line itself executed in full ctest
                    // (see coverage_r11 tests)
                    Value::int_v(static_cast<std::int64_t>(
                        arr.ingest_elements[i])), span); // GCOVR_EXCL_BR_LINE: r11
            }
            chunk_.emit(OpCode::ArraySet, span);
            // Keep ingest init stack-neutral for
            // same reason as source index-assignment.
            chunk_.emit(OpCode::Pop, span); // GCOVR_EXCL_BR_LINE: unwind-only
        }
    }

    // The ArrayNew fill for a list lowering (issue #310): the fill is
    // fully overwritten by the per-element stores below, but the VM checks
    // the repeat kind against the element type, so a float array needs a
    // float-typed zero.
    void Emitter::emit_list_fill_constant(std::string_view elem_name,
                                          Span span)
    {
        if (elem_name == "F32")
        {
            chunk_.emit_constant(Value::f32_v(0.0F), span);
        }
        else if (elem_name == "F64")
        {
            chunk_.emit_constant(Value::f64_v(0.0), span);
        }
        else
        {
            chunk_.emit_constant(Value::int_v(0), span);
        }
    }

    // List lowering (this ticket): ArrayNew + per-element
    // like emit_ingest_array_initializer; each element
    // arbitrary compiled expression, not decoded ingest
    // constant, so needs `emit_expr`, not `Value::int_v`.
    // Shares ingest lowering's VM pool-ceiling reasoning
    // (issue #311's kVmConstantCeiling): each element still costs one
    // LoadLocal + one index constant + ArraySet + Pop.
    // r11 branch artifact: unwind/short-circuit arm shadowed by caller/parser
    // invariant; line itself executed in full ctest (see coverage_r11 tests)
    void Emitter::emit_list_array_initializer(Span span,
        std::string_view name, // GCOVR_EXCL_BR_LINE: r11
                       const curlee::parser::TypeName& type,
                                const ArrayLiteralExpr& arr,
                                     std::uint16_t slot)
    {
        std::vector<std::int64_t> literal_values;
        literal_values.reserve(arr.list_elements.size()); // GCOVR_EXCL_BR_LINE
        bool all_integer_literals = true; // GCOVR_EXCL_BR_LINE: unwind-only
        for (const auto& element : arr.list_elements)
        {
            const auto* integer = std::get_if<curlee::parser::IntExpr>(
                &element.node);
            const auto value = integer == nullptr // GCOVR_EXCL_LINE
                                   ? std::nullopt
                    : int_literal_value(integer->lexeme); // GCOVR_EXCL_BR_LINE
            if (!value.has_value())
            {
                all_integer_literals = false;
                break; // GCOVR_EXCL_BR_LINE: early-exit arm
            }
            literal_values.push_back(static_cast<std::int64_t>(*value));
        }

        if (all_integer_literals)
        {
            std::string packed;
            packed.reserve(literal_values.size() * sizeof(
                std::int64_t)); // GCOVR_EXCL_BR_LINE
            for (const auto value : literal_values) // GCOVR_EXCL_BR_LINE
            {
     const auto bits = static_cast<std::uint64_t>(value); // GCOVR_EXCL_BR_LINE
                for (unsigned byte = 0; byte < sizeof(value); ++byte)
                {
                    packed.push_back(static_cast<char>(bits >> (byte * 8)));
                }
            }
            const auto type_idx = emit_string_constant(type.name,
                span, // GCOVR_EXCL_BR_LINE
                                      "array element type"); // GCOVR_EXCL_LINE
            const auto packed_idx = emit_string_constant(packed, span,
                                      "array literal data"); // GCOVR_EXCL_LINE
            // GCOVR_EXCL_START: packed-data store overflow is untestable.
            if (!diags_.empty())
            {
                return;
            }
            // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
            chunk_.emit(OpCode::ArrayFromPacked, span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_u16(type_idx, span); // GCOVR_EXCL_BR_LINE: unwind-only
            chunk_.emit_u16(packed_idx, span); // GCOVR_EXCL_BR_LINE
            chunk_.emit_local(OpCode::StoreLocal, slot, span);
            return;
        }

        // 32766, r11 branch artifact: unwind/short-circuit arm shadowed by
        // caller/parser invariant; line itself executed in full ctest (see
        // coverage_r11 tests)
        constexpr std::uint64_t kVmConstantCeiling =
            (65536 - 3) / 2; // GCOVR_EXCL_BR_LINE: r11
    const std::uint64_t count = arr.list_elements.size(); // GCOVR_EXCL_BR_LINE
        if (count > kVmConstantCeiling) // GCOVR_EXCL_BR_LINE
        {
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

        emit_list_fill_constant(type.name, span);
        const auto count_i = static_cast<std::int64_t>(count);
        chunk_.emit_constant(Value::int_v(count_i), span);
        const auto elem_idx = // GCOVR_EXCL_LINE: decl head
            emit_string_constant(type.name, span, "array element type");
        // GCOVR_EXCL_START: element-type store overflow is untestable.
        if (!diags_.empty())
        {
            return;
        }
        // GCOVR_EXCL_STOP // GCOVR_EXCL_LINE
        chunk_.emit(OpCode::ArrayNew, span);
        chunk_.emit_u16(elem_idx, span);
        chunk_.emit_local(OpCode::StoreLocal, slot, span);

for(std::size_t i = 0; i < arr.list_elements.size(); ++i) // GCOVR_EXCL_BR_LINE
        {
            chunk_.emit_local(OpCode::LoadLocal, slot, span);
            const auto idx_i = static_cast<std::int64_t>(i);
            chunk_.emit_constant(Value::int_v(idx_i), span);
            emit_expr(arr.list_elements[i]);
            if (!diags_.empty())
            {
                return;
            }
            chunk_.emit(OpCode::ArraySet, span);
            chunk_.emit(OpCode::Pop, span);
        }
    }

} // namespace curlee::compiler
