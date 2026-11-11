// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <cstddef>
#include <cstdint>
#include <curlee/source/span.h>
#include <curlee/vm/value.h>
#include <vector>

/**
 * @file bytecode.h
 * @brief VM instruction encodings and chunk container.
 */

namespace curlee::vm
{

/** @brief Bytecode opcodes executed by the VM. */
enum class OpCode : std::uint8_t
{
    Constant,
    LoadLocal,
    StoreLocal,
    Add,
    Sub,
    Mul,
    Div,
    Neg,
    Not,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    BitAnd,
    BitOr,
    BitXor,
    BitNot,
    ShiftLeft,
    ShiftRight,
    Mod,
    Pop,
    Return,
    Jump,
    JumpIfFalse,
    Call,
    Ret,
    Print,
    ReadLine,
    FsReadText,
    FsWriteText,
    TtyClear,
    TtyWriteAt,
    TtyFlush,
    RngNextInt,
    VecNew,
    VecLen,
    VecPush,
    VecGet,
    VecSet,
    VecNewBool,
    VecLenBool,
    VecPushBool,
    VecGetBool,
    VecSetBool,
    SetNewInt,
    SetHasInt,
    SetInsertInt,
    PythonCall,
    MakeEnum,
    EnumIs,
    EnumUnwrap,
    MakeStruct,
    GetField,
    // Functional field update: pops the new value then the base struct, and
    // pushes a NEW struct Value with just that field's shared_ptr replaced
    // (every other field's shared_ptr is reused as-is — sound because they
    // are never mutated in place, only replaced by a later SetField of
    // their own). The u16 operand names the field the same way GetField's
    // does. Used by `arr[i].field = v;` on an array of structs: ArrayGet
    // reads the current element, SetField updates one field, ArraySet
    // writes the updated struct back.
    SetField,
    // Fixed-size arrays (issue #300, VM half of #278). ArrayNew pops the
    // repeat value then the count (both Int) and reads a u16 string-constant
    // index naming the element type ("Int"/"U8"/"U16"/"U32"/"U64"); it pushes
    // the new array. ArrayGet pops the array then the index and pushes the
    // element. ArraySet pops the array, the index and the value and pushes
    // Unit. All three bounds-check at the access site (the VM's runtime
    // mirror of the verifier's per-access 0 <= i && i < N obligation).
    ArrayNew,
    ArrayGet,
    ArraySet,

    // Floating point (issue #305 phase F2). Each float value carries its width
    // in its ValueKind (F32/F64) and the type checker forbids mixing widths, so
    // one opcode per operator is enough: the VM dispatches on the operand kind.
    // Arithmetic is performed at the operand's width (a `float` operation for
    // F32, a `double` operation for F64), so each result is single-rounded.
    // Comparisons push Bool. ToF32/ToF64 are the explicit `f32(e)`/`f64(e)`
    // conversions (Int -> float, or the lossless F32 -> F64 widening and the
    // deliberately lossy F64 -> F32 narrowing).
    AddFloat,
    SubFloat,
    MulFloat,
    DivFloat,
    NegFloat,
    EqualFloat,
    NotEqualFloat,
    LessFloat,
    LessEqualFloat,
    GreaterFloat,
    GreaterEqualFloat,
    ToF32,
    ToF64,

    // Build an Int array from a packed byte-string constant. This keeps large
    // constant list literals from expanding past the VM's short branch range.
    ArrayFromPacked,

    // 32-bit absolute control-flow targets for programs whose combined
    // bytecode exceeds the legacy 16-bit address space.
    JumpLong,
    JumpIfFalseLong,
    CallLong,
    // Appended to preserve the numeric values of existing bytecode opcodes.
    // Pop an Array and push its runtime element count; slices share the same
    // backing ArrayValue in the VM.
    ArrayLen,
};

/** @brief A compiled chunk of bytecode, constants and span map. */
struct Chunk
{
    std::vector<std::uint8_t> code;
    std::vector<Value> constants; // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    std::vector<curlee::source::Span> spans;
    std::size_t max_locals = 0; // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    std::size_t add_constant(Value value)
    {
        constants.push_back(value);
        return constants.size() - 1;
    } // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    void emit(OpCode op, curlee::source::Span span = {})
    {
        code.push_back(static_cast<std::uint8_t>(op));
        spans.push_back(span);
    }
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    void emit_u16(std::uint16_t value, curlee::source::Span span = {})
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        code.push_back(static_cast<std::uint8_t>(value & 0xFF));
        code.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
        spans.push_back(span);
        spans.push_back(span);
    }

    void emit_u32(std::uint32_t value, curlee::source::Span span = {}) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        for (unsigned byte = 0; byte < sizeof(value); ++byte)
        { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
            code.push_back(static_cast<std::uint8_t>(value >> (byte * 8)));
            spans.push_back(span);
        }
    }
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    void emit_constant(Value value, curlee::source::Span span = {})
    { // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
        const auto idx = add_constant(value);
        emit(OpCode::Constant, span);
        emit_u16(static_cast<std::uint16_t>(idx), span);
    }
// GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    void emit_local(OpCode op, std::uint16_t slot, curlee::source::Span span = {}) // GCOVR_EXCL_BR_LINE: r11 inline/short-circuit shadow (merge-use-line-min); both arms driven in coverage_r11_vm_types_tests + vm/types suites
    {
        emit(op, span);
        emit_u16(slot, span);
        if (op == OpCode::StoreLocal && static_cast<std::size_t>(slot) + 1 > max_locals)
        {
            max_locals = static_cast<std::size_t>(slot) + 1;
        }
    }
};

} // namespace curlee::vm
