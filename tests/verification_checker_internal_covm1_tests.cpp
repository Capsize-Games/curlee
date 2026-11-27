// SPDX-License-Identifier: Apache-2.0

#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
#include <curlee/verification/predicate_lowering.h>
#include "../src/verification/total_expr_totality.h"
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

#include <fstream>
#include <sstream>
#define private public
#include "../src/verification/checker.cpp"
#undef private

static void check_int_literal_gap_forms()
{
    using curlee::verification::int_literal_to_decimal;
    if (int_literal_to_decimal("0XAB") != "171")
    {
        fail("expected 0XAB to convert to 171");
    }
    if (int_literal_to_decimal("0xF_F") != "255")
    {
        fail("expected 0xF_F to convert to 255");
    }
    if (int_literal_to_decimal("1_000") != "1000")
    {
        fail("expected 1_000 to convert to 1000");
    }
    if (int_literal_to_decimal("0") != "0")
    {
        fail("expected 0 to convert to 0");
    }
    if (int_literal_to_decimal("0x").has_value())
    {
        fail("expected bare 0x to not convert");
    }
    if (int_literal_to_decimal("0X").has_value())
    {
        fail("expected bare 0X to not convert");
    }
    if (int_literal_to_decimal("12a").has_value())
    {
        fail("expected 12a to not convert");
    }
}

int main()
{
    check_int_literal_gap_forms();
    std::cout << "verification_checker_internal_covm1_tests: all passed\n";
    return 0;
}
