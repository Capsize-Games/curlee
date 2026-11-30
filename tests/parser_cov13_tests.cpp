// SPDX-License-Identifier: Apache-2.0
// Coverage round 13 for parser: branch arms in `parse_phys_range_bound`
// (digit separators, uppercase hex markers) and in the `equiv`
// forall-dispatch (equal-length non-`forall` names) that no earlier test
// executes. Each test below drives a previously untaken non-throw branch
// in src/parser/parser.cpp, verified against gcov branch data.
#include "parser_test_support.h"

#include <curlee/parser/parser.h>
#include <iostream>
#include <string>

using namespace parser_test_support;

namespace
{

// `phys[0x1_000..0x1_100]`: separators survive lexing into the bound
// lexeme, so the `c == '_'` skip arm of the cleaning loop runs.
void phys_bound_underscores()
{
    parse_ok("fn f() -> Unit [ modifies phys[0x1_000..0x1_100]; ] {\n"
             "}\n"
             "fn main() -> Unit {\n"
             "}\n",
             "phys bound with digit separators");
    parse_ok("fn f() -> Unit [ modifies phys[4_096..8_192]; ] {\n"
             "}\n"
             "fn main() -> Unit {\n"
             "}\n",
             "decimal phys bound with digit separators");
}

// `phys[0X10..0X20]`: the uppercase `0X` hex marker takes the `'X'` arm
// of the base-16 detection.
void phys_bound_uppercase_hex()
{
    parse_ok("fn f() -> Unit [ modifies phys[0X10..0X20]; ] {\n"
             "}\n"
             "fn main() -> Unit {\n"
             "}\n",
             "phys bound with uppercase hex marker");
}

// `phys[012..020]`: a leading zero without an `x`/`X` marker stays
// decimal, taking the neither-hex-marker arm.
void phys_bound_leading_zero_decimal()
{
    parse_ok("fn f() -> Unit [ modifies phys[012..020]; ] {\n"
             "}\n"
             "fn main() -> Unit {\n"
             "}\n",
             "phys bound with leading-zero decimal");
}

// `equiv f == g foobar;`: `foobar` has the same length as `forall` but
// different content, so the name comparison evaluates the
// equal-length/mismatch arm before reporting `expected 'forall'`.
void equiv_six_char_name_demands_forall()
{
    if (!parse_fails_with("equiv f == g foobar;\n", "expected 'forall'"))
        fail("expected a same-length non-forall name to demand 'forall'");
}

} // namespace

int main()
{
    phys_bound_underscores();
    phys_bound_uppercase_hex();
    phys_bound_leading_zero_decimal();
    equiv_six_char_name_demands_forall();
    std::cout << "parser_cov13_tests: all passed\n";
    return 0;
}
