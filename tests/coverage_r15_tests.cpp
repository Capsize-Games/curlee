// SPDX-License-Identifier: Apache-2.0
// Coverage round 15: the one remaining counted function,
// Verifier::declare_struct_array_var (checker.cpp). Direct calls
// drive it with a registered struct, an unknown struct, the
// global flag and a symbolic length; public programs re-drive
// its three call sites (struct-array let, struct-array static,
// struct-array parameter) through the verify API.
#include <cstdlib>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/ast.h>
#include <curlee/parser/parser.h>
#include <curlee/types/type.h>
#include <curlee/verification/checker.h>
#include <iostream>
#include <string>
#include <string_view>

#include "verification_checker_test_support.h"

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}
static void check(bool v, const char* what)
{
    if (!v)
    {
        fail(what);
    }
}

#include <fstream>
#include <sstream>
#define private public
#include "../src/verification/checker.cpp"
#undef private

static void expect_any(std::string_view src, const char* what)
{
    (void)checker_test_support::verify_program(src, what);
}

static void check_declare_struct_array_var()
{
    curlee::types::TypeInfo type_info;
    curlee::verification::Verifier v(type_info);
    auto& ctx = v.lower_ctx_.ctx;
    curlee::parser::StructDecl pt;
    pt.name = "Pt";
    curlee::parser::StructDeclField fx;
    fx.name = "x";
    pt.fields.push_back(fx);
    curlee::parser::StructDeclField fy;
    fy.name = "y";
    pt.fields.push_back(fy);
    v.struct_decls_.emplace("Pt", &pt);
    v.declare_struct_array_var("sa", "Pt", 2);
    check(v.array_meta_.contains("sa"), "r15 struct array declared");
    check(v.lower_ctx_.array_field_vars.contains("sa"),
          "r15 struct array fields");
    check(v.array_meta_.at("sa").len == 2, "r15 struct array len");
    v.declare_struct_array_var("sb", "NoSuchStruct", 3, true);
    check(v.array_meta_.contains("sb"), "r15 unknown struct array");
    check(v.array_meta_.at("sb").global, "r15 global flag");
    v.declare_struct_array_var("sc", "Pt", 0, false,
                               ctx.int_val(4));
    check(v.array_meta_.at("sc").symbolic_len.has_value(),
          "r15 symbolic len");
}

static void check_public_callers()
{
    expect_any(
        "struct Pt { x: Int; y: Int; }\n"
        "fn main() -> Int {\n"
        "  let a: [Pt; 2] = [Pt{ x: 3, y: 4 }; 2];\n"
        "  return a[0].x + a[1].y;\n}\n",
        "r15 struct array let caller");
    expect_any(
        "struct Pt { x: Int; y: Int; }\n"
        "static a: [Pt; 2] = [Pt{ x: 1, y: 2 }; 2];\n"
        "fn main() -> Int { return a[0].x + a[1].y; }\n",
        "r15 struct array static caller");
    expect_any(
        "struct Pt { x: Int; y: Int; }\n"
        "fn f(a: &[Pt; 2]) -> Int { return a[0].x; }\n"
        "fn main() -> Int { return 0; }\n",
        "r15 struct array param caller");
}

int main()
{
    check_declare_struct_array_var();
    check_public_callers();
    std::cout << "coverage_r15_tests: OK\n";
    return 0;
}
