// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
//
// Focused VM coverage for the F32/F64 opcodes (issue #305 phase F2). The F2
// verification review found that the committed suite never exercised F32 `-`,
// `*` or `/`, any float comparison *result*, the ToF32/ToF64 round-to-nearest-
// even tie cases, the F32-vs-F64 width-mismatch errors, or the non-finite
// display branch of include/curlee/base/float_format.h — a float comparison
// cannot be observed through the language today (its Bool result is consumed by
// the verifier-error `if`/`while` path), so the opcodes are driven directly
// through the VM API: a Chunk is assembled from Constant/opcode/Return
// instructions and run with curlee::vm::VM, making the operand widths and the
// IEEE-754 semantics observable bit for bit.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <curlee/source/span.h>
#include <curlee/vm/bytecode.h>
#include <curlee/vm/value.h>
#include <curlee/vm/vm.h>
#include <iostream>
#include <limits>
#include <string>

namespace
{

void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

void expect(bool cond, const std::string& what)
{
    if (!cond)
    {
        fail(what);
    }
}

std::uint32_t bits32(float v)
{
    std::uint32_t out = 0;
    std::memcpy(&out, &v, sizeof(out));
    return out;
}

std::uint64_t bits64(double v)
{
    std::uint64_t out = 0;
    std::memcpy(&out, &v, sizeof(out));
    return out;
}

std::string hex32(std::uint32_t b)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", b);
    return buf;
}

std::string hex64(std::uint64_t b)
{
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%016llX", static_cast<unsigned long long>(b));
    return buf;
}

using curlee::vm::Chunk;
using curlee::vm::OpCode;
using curlee::vm::Value;
using curlee::vm::ValueKind;
using curlee::vm::VM;
using curlee::vm::VmResult;

VmResult run_binary(const Value& a, const Value& b, OpCode op)
{
    Chunk chunk;
    chunk.emit_constant(a);
    chunk.emit_constant(b);
    chunk.emit(op);
    chunk.emit(OpCode::Return);
    VM vm;
    return vm.run(chunk);
}

VmResult run_unary(const Value& a, OpCode op)
{
    Chunk chunk;
    chunk.emit_constant(a);
    chunk.emit(op);
    chunk.emit(OpCode::Return);
    VM vm;
    return vm.run(chunk);
}

Value run_ok(const VmResult& r, const std::string& what)
{
    if (!r.ok)
    {
        fail(what + ": VM error: " + r.error);
    }
    return r.value;
}

void expect_f32(const Value& v, float expected, const std::string& what)
{
    expect(v.kind == ValueKind::F32, what + ": expected an F32 result");
    const auto got = bits32(static_cast<float>(v.float_value));
    const auto want = bits32(expected);
    if (got != want)
    {
        fail(what + ": F32 bits " + hex32(got) + " != " + hex32(want));
    }
}

void expect_f64(const Value& v, double expected, const std::string& what)
{
    expect(v.kind == ValueKind::F64, what + ": expected an F64 result");
    const auto got = bits64(v.float_value);
    const auto want = bits64(expected);
    if (got != want)
    {
        fail(what + ": F64 bits " + hex64(got) + " != " + hex64(want));
    }
}

void expect_bool(const Value& v, bool expected, const std::string& what)
{
    expect(v.kind == ValueKind::Bool, what + ": expected a Bool result");
    expect(v.bool_value == expected, what + ": wrong Bool result");
}

void expect_error(const VmResult& r, const std::string& expected, const std::string& what)
{
    expect(!r.ok, what + ": expected a VM error");
    if (r.error != expected)
    {
        fail(what + ": error '" + r.error + "' != '" + expected + "'");
    }
}

// --- F32 arithmetic --------------------------------------------------------

void check_f32_arithmetic()
{
    const Value a = Value::f32_v(1.5F);
    const Value b = Value::f32_v(0.25F);
    expect_f32(run_ok(run_binary(a, b, OpCode::AddFloat), "f32 add"), 1.75F, "f32 add");
    expect_f32(run_ok(run_binary(a, b, OpCode::SubFloat), "f32 sub"), 1.25F, "f32 sub");
    expect_f32(run_ok(run_binary(a, b, OpCode::MulFloat), "f32 mul"), 0.375F, "f32 mul");
    expect_f32(run_ok(run_binary(a, b, OpCode::DivFloat), "f32 div"), 6.0F, "f32 div");
    expect_f32(run_ok(run_unary(a, OpCode::NegFloat), "f32 neg"), -1.5F, "f32 neg");

    // Bit-exact single-rounded results: 1.0f/3.0f is 0x3EAAAAAB (binary32), and
    // the sum of two F32 operands is rounded once at binary32, not at F64.
    expect_f32(run_ok(run_binary(Value::f32_v(1.0F), Value::f32_v(3.0F), OpCode::DivFloat),
                      "f32 one-third"),
               1.0F / 3.0F, "f32 one-third");
    expect(bits32(static_cast<float>(
               run_ok(run_binary(Value::f32_v(1.0F), Value::f32_v(3.0F), OpCode::DivFloat),
                      "f32 one-third bits")
                   .float_value)) == 0x3EAAAAABU,
           "f32 1/3 bit pattern");

    // 2^24 + 1 is not representable in binary32: the F32 add must round it away.
    expect_f32(run_ok(run_binary(Value::f32_v(16777216.0F), Value::f32_v(1.0F), OpCode::AddFloat),
                      "f32 ulp absorption"),
               16777216.0F, "f32 ulp absorption");
}

// --- F64 arithmetic --------------------------------------------------------

void check_f64_arithmetic()
{
    const Value a = Value::f64_v(1.5);
    const Value b = Value::f64_v(0.25);
    expect_f64(run_ok(run_binary(a, b, OpCode::AddFloat), "f64 add"), 1.75, "f64 add");
    expect_f64(run_ok(run_binary(a, b, OpCode::SubFloat), "f64 sub"), 1.25, "f64 sub");
    expect_f64(run_ok(run_binary(a, b, OpCode::MulFloat), "f64 mul"), 0.375, "f64 mul");
    expect_f64(run_ok(run_binary(a, b, OpCode::DivFloat), "f64 div"), 6.0, "f64 div");
    expect_f64(run_ok(run_unary(a, OpCode::NegFloat), "f64 neg"), -1.5, "f64 neg");

    // Bit-exact: 0.1 + 0.2 == 0x3FD3333333333334 (0.30000000000000004) and
    // 1.0/3.0 == 0x3FD5555555555555 — the single-rounded binary64 results an
    // 80-bit x87 computation would not reproduce.
    expect(bits64(run_ok(run_binary(Value::f64_v(0.1), Value::f64_v(0.2), OpCode::AddFloat),
                         "f64 0.1+0.2 bits")
                      .float_value) == 0x3FD3333333333334ULL,
           "f64 0.1+0.2 bit pattern");
    expect(bits64(run_ok(run_binary(Value::f64_v(1.0), Value::f64_v(3.0), OpCode::DivFloat),
                         "f64 one-third bits")
                      .float_value) == 0x3FD5555555555555ULL,
           "f64 1/3 bit pattern");
}

// --- the six comparisons, NaN and signed zero ------------------------------

struct CmpCase
{
    OpCode op;
    double lhs;
    double rhs;
    bool expected;
};

void check_comparisons()
{
    const CmpCase cases[] = {
        {OpCode::EqualFloat, 1.0, 2.0, false},       {OpCode::EqualFloat, 2.0, 2.0, true},
        {OpCode::NotEqualFloat, 1.0, 2.0, true},     {OpCode::NotEqualFloat, 2.0, 2.0, false},
        {OpCode::LessFloat, 1.0, 2.0, true},         {OpCode::LessFloat, 2.0, 1.0, false},
        {OpCode::LessEqualFloat, 2.0, 2.0, true},    {OpCode::LessEqualFloat, 3.0, 2.0, false},
        {OpCode::GreaterFloat, 3.0, 2.0, true},      {OpCode::GreaterFloat, 2.0, 3.0, false},
        {OpCode::GreaterEqualFloat, 2.0, 2.0, true}, {OpCode::GreaterEqualFloat, 1.0, 2.0, false},
    };
    for (const auto& c : cases)
    {
        expect_bool(run_ok(run_binary(Value::f64_v(c.lhs), Value::f64_v(c.rhs), c.op), "f64 cmp"),
                    c.expected, "f64 comparison");
        expect_bool(run_ok(run_binary(Value::f32_v(static_cast<float>(c.lhs)),
                                      Value::f32_v(static_cast<float>(c.rhs)), c.op),
                           "f32 cmp"),
                    c.expected, "f32 comparison");
    }
}

void check_nan_and_signed_zero()
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const float nanf = std::numeric_limits<float>::quiet_NaN();

    // IEEE: NaN is unordered — only != is true.
    expect_bool(
        run_ok(run_binary(Value::f64_v(nan), Value::f64_v(nan), OpCode::EqualFloat), "f64 nan =="),
        false, "f64 NaN == NaN");
    expect_bool(run_ok(run_binary(Value::f64_v(nan), Value::f64_v(nan), OpCode::NotEqualFloat),
                       "f64 nan !="),
                true, "f64 NaN != NaN");
    expect_bool(
        run_ok(run_binary(Value::f64_v(nan), Value::f64_v(1.0), OpCode::LessFloat), "f64 nan <"),
        false, "f64 NaN < 1.0");
    expect_bool(run_ok(run_binary(Value::f64_v(nan), Value::f64_v(1.0), OpCode::LessEqualFloat),
                       "f64 nan <="),
                false, "f64 NaN <= 1.0");
    expect_bool(
        run_ok(run_binary(Value::f64_v(nan), Value::f64_v(1.0), OpCode::GreaterFloat), "f64 nan >"),
        false, "f64 NaN > 1.0");
    expect_bool(run_ok(run_binary(Value::f64_v(1.0), Value::f64_v(nan), OpCode::GreaterEqualFloat),
                       "f64 nan >="),
                false, "f64 1.0 >= NaN");
    expect_bool(run_ok(run_binary(Value::f32_v(nanf), Value::f32_v(nanf), OpCode::EqualFloat),
                       "f32 nan =="),
                false, "f32 NaN == NaN");
    expect_bool(run_ok(run_binary(Value::f32_v(nanf), Value::f32_v(nanf), OpCode::NotEqualFloat),
                       "f32 nan !="),
                true, "f32 NaN != NaN");

    // IEEE: -0.0 == 0.0, and neither is less than nor greater than the other.
    expect_bool(run_ok(run_binary(Value::f64_v(0.0), Value::f64_v(-0.0), OpCode::EqualFloat),
                       "f64 +0 == -0"),
                true, "f64 0.0 == -0.0");
    expect_bool(
        run_ok(run_binary(Value::f64_v(0.0), Value::f64_v(-0.0), OpCode::LessFloat), "f64 +0 < -0"),
        false, "f64 0.0 < -0.0");
    expect_bool(run_ok(run_binary(Value::f64_v(0.0), Value::f64_v(-0.0), OpCode::LessEqualFloat),
                       "f64 +0 <= -0"),
                true, "f64 0.0 <= -0.0");
    expect_bool(run_ok(run_binary(Value::f64_v(0.0), Value::f64_v(-0.0), OpCode::GreaterEqualFloat),
                       "f64 +0 >= -0"),
                true, "f64 0.0 >= -0.0");
    expect_bool(run_ok(run_binary(Value::f32_v(0.0F), Value::f32_v(-0.0F), OpCode::EqualFloat),
                       "f32 +0 == -0"),
                true, "f32 0.0f == -0.0f");
    expect_bool(run_ok(run_binary(Value::f32_v(0.0F), Value::f32_v(-0.0F), OpCode::GreaterFloat),
                       "f32 +0 > -0"),
                false, "f32 0.0f > -0.0f");
}

// --- conversions (ToF32/ToF64) ---------------------------------------------

void check_conversions()
{
    // Int -> F32/F64.
    expect_f32(run_ok(run_unary(Value::int_v(7), OpCode::ToF32), "int->f32"), 7.0F, "int->f32");
    expect_f64(run_ok(run_unary(Value::int_v(7), OpCode::ToF64), "int->f64"), 7.0, "int->f64");

    // F32 -> F64 widening is exact and re-tags the width.
    {
        const Value widened =
            run_ok(run_unary(Value::f32_v(0.1F), OpCode::ToF64), "f32->f64 widening");
        expect_f64(widened, static_cast<double>(0.1F), "f32->f64 widening");
    }

    // F64 -> F32 narrowing: round-to-nearest, ties-to-even at binary32.
    // 1 + 2^-25 is a quarter ULP above 1 -> 1.0f exactly.
    {
        const double quarter_ulp = 1.0 + std::ldexp(1.0, -25);
        expect_f32(run_ok(run_unary(Value::f64_v(quarter_ulp), OpCode::ToF32), "rna below tie"),
                   1.0F, "f64->f32 quarter ULP");
    }
    // 1 + 3*2^-25 is three quarters of an ULP above 1 -> 1 + 2^-23.
    {
        const double three_quarter_ulp = 1.0 + 3.0 * std::ldexp(1.0, -25);
        const Value narrowed =
            run_ok(run_unary(Value::f64_v(three_quarter_ulp), OpCode::ToF32), "rne above tie");
        expect_f32(narrowed, 1.0F + std::ldexp(1.0F, -23), "f64->f32 three-quarter ULP");
        expect(bits32(static_cast<float>(narrowed.float_value)) == 0x3F800001U,
               "f64->f32 three-quarter ULP bit pattern");
    }
    // The deliberate lossy narrowing of 1.0/3.0.
    expect_f32(run_ok(run_unary(Value::f64_v(1.0 / 3.0), OpCode::ToF32), "f64->f32 1/3"),
               1.0F / 3.0F, "f64->f32 one-third");
    // F32 -> F32 is the identity.
    expect_f32(run_ok(run_unary(Value::f32_v(2.5F), OpCode::ToF32), "f32->f32"), 2.5F, "f32->f32");
}

// --- width mismatch and non-float operand errors ---------------------------

void check_stack_underflows()
{
    // Float ops with too few stack items underflow.
    {
        Chunk one;
        one.emit_constant(Value::f32_v(1.0F));
        one.emit(OpCode::AddFloat);
        one.emit(OpCode::Return);
        VM machine;
        const auto res = machine.run(one);
    expect(!res.ok && res.error == "stack underflow",
           "AddFloat short stack");
    }
    {
        Chunk none;
        none.emit(OpCode::NegFloat);
        none.emit(OpCode::Return);
        VM machine;
        const auto res = machine.run(none);
    expect(!res.ok && res.error == "stack underflow",
           "NegFloat empty stack");
    }
    {
        Chunk one;
        one.emit_constant(Value::f64_v(1.0));
        one.emit(OpCode::EqualFloat);
        one.emit(OpCode::Return);
        VM machine;
        const auto res = machine.run(one);
    expect(!res.ok && res.error == "stack underflow",
           "EqualFloat short stack");
    }
    {
        Chunk none;
        none.emit(OpCode::ToF32);
        none.emit(OpCode::Return);
        VM machine;
        const auto res = machine.run(none);
        expect(!res.ok && res.error == "stack underflow", "ToF32 empty stack");
    }
}

void check_operand_errors()
{
    expect_error(run_binary(Value::f32_v(1.0F), Value::f64_v(1.0), OpCode::AddFloat),
                 "float arithmetic expects two same-width operands", "f32+f64 mismatch");
    expect_error(run_binary(Value::f64_v(1.0), Value::f32_v(1.0F), OpCode::MulFloat),
                 "float arithmetic expects two same-width operands", "f64*f32 mismatch");
    expect_error(run_binary(Value::f32_v(1.0F), Value::f64_v(1.0), OpCode::EqualFloat),
                 "float comparison expects two same-width operands", "f32/f64 compare mismatch");
    expect_error(run_unary(Value::int_v(1), OpCode::NegFloat), "neg expects an F32 or F64 value",
                 "neg on Int");
    expect_error(run_unary(Value::bool_v(true), OpCode::ToF32),
                 "float conversion expects an Int, F32 or F64 value", "ToF32 on Bool");
}

// --- display, including the non-finite branch -----------------------------

void check_display()
{
    using curlee::vm::to_string;
    expect(to_string(Value::f32_v(1.5F)) == "1.5", "f32 display 1.5");
    expect(to_string(Value::f64_v(0.1)) == "0.1", "f64 display 0.1");
    // A value with no '.' or exponent gets ".0" so it is unambiguously a float.
    expect(to_string(Value::f32_v(1.0F)) == "1.0", "f32 display 1.0");
    expect(to_string(Value::f64_v(1.0)) == "1.0", "f64 display 1.0");

    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    expect(to_string(Value::f32_v(std::numeric_limits<float>::infinity())) == "inf",
           "f32 display +inf");
    expect(to_string(Value::f32_v(-std::numeric_limits<float>::infinity())) == "-inf",
           "f32 display -inf");
    expect(to_string(Value::f32_v(std::numeric_limits<float>::quiet_NaN())) == "nan",
           "f32 display nan");
    expect(to_string(Value::f64_v(inf)) == "inf", "f64 display +inf");
    expect(to_string(Value::f64_v(-inf)) == "-inf", "f64 display -inf");
    expect(to_string(Value::f64_v(nan)) == "nan", "f64 display nan");
}

} // namespace

int main()
{
    check_f32_arithmetic();
    check_f64_arithmetic();
    check_comparisons();
    check_nan_and_signed_zero();
    check_conversions();
    check_operand_errors();
    check_stack_underflows();
    check_display();

    std::cout << "OK\n";
    return 0;
}
