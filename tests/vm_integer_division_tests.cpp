// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <array>
#include <cstdint>
#include <cstdlib>
#include <curlee/vm/vm.h>
#include <iostream>
#include <limits>
#include <string_view>

namespace
{
using curlee::vm::OpCode;
constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
constexpr auto kMax = std::numeric_limits<std::int64_t>::max();
constexpr curlee::source::Span kOperationSpan{20, 21};

[[noreturn]] void fail(std::string_view message)
{
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

curlee::vm::VmResult execute(OpCode op, std::int64_t lhs, std::int64_t rhs)
{
    curlee::vm::Chunk chunk;
    chunk.emit_constant(curlee::vm::Value::int_v(lhs));
    chunk.emit_constant(curlee::vm::Value::int_v(rhs));
    chunk.emit(op, kOperationSpan);
    chunk.emit(OpCode::Return);
    curlee::vm::VM vm;
    return vm.run(chunk, std::size_t{10});
}

void invalid_operations_return_diagnostics()
{
    struct Case
    {
        OpCode op;
        std::int64_t lhs;
        std::int64_t rhs;
        std::string_view message;
    };
    const std::array cases{
        Case{OpCode::Div, 7, 0, "divide by zero"},
        Case{OpCode::Mod, 7, 0, "modulo by zero"},
        Case{OpCode::Div, kMin, -1, "integer division overflow"},
        Case{OpCode::Mod, kMin, -1, "integer modulo overflow"},
    };
    for (const auto& test : cases)
    {
        const auto result = execute(test.op, test.lhs, test.rhs);
        if (result.ok || result.error != test.message ||
            !result.error_span.has_value() ||
            result.error_span->start != kOperationSpan.start ||
            result.error_span->end != kOperationSpan.end)
        {
            fail("invalid Int division must return its diagnostic and span");
        }
    }
}

void nearby_valid_boundaries_keep_truncation()
{
    struct Case
    {
        OpCode op;
        std::int64_t lhs;
        std::int64_t rhs;
        std::int64_t expected;
    };
    const std::array cases{
        Case{OpCode::Div, kMin, 1, kMin},
        Case{OpCode::Mod, kMin, 1, 0},
        Case{OpCode::Div, kMax, -1, -kMax},
        Case{OpCode::Mod, kMin, kMin, 0},
        Case{OpCode::Div, -7, 3, -2},
        Case{OpCode::Mod, 7, -3, 1},
    };
    for (const auto& test : cases)
    {
        const auto result = execute(test.op, test.lhs, test.rhs);
        if (!result.ok || result.value.int_value != test.expected ||
            result.profile.fuel_used != 4 ||
            result.profile.fuel_remaining != 6)
        {
            fail("valid boundary division must preserve value and profile");
        }
    }
}
} // namespace

int main()
{
    invalid_operations_return_diagnostics();
    nearby_valid_boundaries_keep_truncation();
}
