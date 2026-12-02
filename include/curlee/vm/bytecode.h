// SPDX-License-Identifier: Apache-2.0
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

    // Floating point (issue #305 phase F2). Each float value carries its
    // width in its ValueKind (F32/F64) and the type checker forbids mixing
    // widths, so one opcode per operator is enough: the VM dispatches on the
    // operand kind.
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
    // Single-owner heap arrays (issue #351), appended like ArrayLen.
    // BoxNew pops the initial value then the length and reads a u16
    // string-constant index naming the element type; it pushes the new
    // owner (an Array-backed value whose box_ok flag records allocation
    // success). BoxOk pops an owner and pushes its success flag; BoxFree
    // pops an owner and pushes Unit.
    BoxNew,
    BoxOk,
    BoxFree,
    // General hosted containers (issue #390), appended like BoxNew. The
    // constructor and typed-access opcodes (VecNewT/VecLenT/VecPushT/
    // VecGetT/VecSetT, OptionSome/OptionNone, ResultOk/ResultErr,
    // MapNew/MapGet/MapSet) read one u16 string-constant operand naming
    // the element type ("Int"/"Bool"/"String"/"U8"/"U16"/"U32"/"U64"/
    // "F32"/"F64"); the kind-agnostic observers (OptionIsSome/
    // OptionIsNone/OptionUnwrap, ResultIsOk/ResultIsErr/ResultUnwrap/
    // ResultUnwrapErr, MapLen/MapHas/MapRemove) dispatch on the runtime
    // value instead. VecNewT pops max_len and pushes the empty handle;
    // VecLenT pops a handle and pushes its length; VecPushT pops value
    // then handle and pushes Unit; VecGetT pops index then handle and
    // pushes the element; VecSetT pops value, index then handle and
    // pushes Unit. Unsigned stores re-check the width (Int-carried, like
    // ArrayNew); out-of-range indices, kind mismatches and over-capacity
    // pushes are runtime errors, never silent.
    VecNewT,
    VecLenT,
    VecPushT,
    VecGetT,
    VecSetT,
    // `Option<T>` (issue #390). OptionSome pops the payload and pushes
    // Some; OptionNone reads the u16 element-type operand and pushes None;
    // OptionIsSome/OptionIsNone pop a value and push its presence flag;
    // OptionUnwrap pops Some and pushes the payload (runtime error on
    // None or on a non-Option).
    OptionSome,
    OptionNone,
    OptionIsSome,
    OptionIsNone,
    OptionUnwrap,
    // `Result<T>` (issue #390). ResultOk pops the payload and pushes Ok;
    // ResultErr reads the u16 element-type operand, pops the message and
    // pushes Err; ResultIsOk/ResultIsErr pop a value and push its status
    // flag; ResultUnwrap pops Ok and pushes the payload (runtime error on
    // Err, reporting the message); ResultUnwrapErr pops Err and pushes the
    // message (runtime error on Ok).
    ResultOk,
    ResultErr,
    ResultIsOk,
    ResultIsErr,
    ResultUnwrap,
    ResultUnwrapErr,
    // String-keyed `Map<V>` (issue #390). MapNew reads the u16 value-type
    // operand, pops max size and pushes the empty handle; MapLen pops a
    // handle and pushes its entry count; MapHas pops key then handle and
    // pushes whether the key is present; MapGet pops key then handle and
    // pushes the value (runtime error on a missing key); MapSet pops
    // value, key then handle, inserts or replaces, and pushes Unit;
    // MapRemove pops key then handle, erases, and pushes whether a key
    // was removed. Keys must be String; over-capacity inserts are runtime
    // errors, never silent.
    MapNew,
    MapLen,
    MapHas,
    MapGet,
    MapSet,
    MapRemove,
};

/** @brief A compiled chunk of bytecode, constants and span map. */
struct Chunk
{
    std::vector<std::uint8_t> code;
    std::vector<Value> constants; // GCOVR_EXCL_LINE: non-code
    std::vector<curlee::source::Span> spans;
    std::size_t max_locals = 0; // GCOVR_EXCL_LINE: non-code
    std::size_t add_constant(Value value)
    {
        constants.push_back(value);
        return constants.size() - 1;
    }
    void emit(OpCode op, curlee::source::Span span = {})
    {
        code.push_back(static_cast<std::uint8_t>(op));
        spans.push_back(span);
    }
    void emit_u16(std::uint16_t value, curlee::source::Span span = {})
    {
        code.push_back(static_cast<std::uint8_t>(value & 0xFF));
        code.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
        spans.push_back(span);
        spans.push_back(span);
    }

    void emit_u32(std::uint32_t value, // GCOVR_EXCL_BR_LINE: r11 shadow
                    curlee::source::Span span = {})
    {
        for (unsigned byte = 0; byte < sizeof(value); ++byte)
        {
            code.push_back(static_cast<std::uint8_t>(value >> (byte * 8)));
            spans.push_back(span);
        }
    }
    void emit_constant(Value value, curlee::source::Span span = {})
    {
        const auto idx = add_constant(value);
        emit(OpCode::Constant, span);
        emit_u16(static_cast<std::uint16_t>(idx), span);
    }
    void emit_local(OpCode op, // GCOVR_EXCL_BR_LINE: r11 shadow
                    std::uint16_t slot, curlee::source::Span span = {})
    {
        emit(op, span);
        emit_u16(slot, span);
        if (op == OpCode::StoreLocal &&
            static_cast<std::size_t>(slot) + 1 > max_locals)
        {
            max_locals = static_cast<std::size_t>(slot) + 1;
        }
    }
};

} // namespace curlee::vm
