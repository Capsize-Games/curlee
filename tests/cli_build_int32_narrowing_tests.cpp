// SPDX-License-Identifier: Apache-2.0
//
// i386 Int32 narrowing (issue #358): when the verifier proves a scalar
// `let x: Int` stays in the signed 32-bit range for every value it can
// hold, an i386 freestanding build emits `int32_t` storage (and the
// `int32_t` divisor-guard variant for proven `/`/`%` sites) instead of
// `int64_t`. Every test builds the same program twice: once for i386
// (narrowing active) and, for the core shapes, once for x86-64 (output
// byte-identical to the pre-narrowing compiler).
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

struct CapturedRun
{
    int rc = 0;
    std::string out;
    std::string err;
};

static CapturedRun run_cli_capture(const std::vector<std::string>& args_in)
{
    std::ostringstream captured_out;
    std::ostringstream captured_err;

    std::streambuf* old_out = std::cout.rdbuf(captured_out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(captured_err.rdbuf());

    std::vector<std::string> args = args_in;
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& s : args)
    {
        argv.push_back(s.data());
    }

    CapturedRun result;
    result.rc = curlee::cli::run(static_cast<int>(argv.size()), argv.data());

    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);

    result.out = captured_out.str();
    result.err = captured_err.str();
    return result;
}

static void expect_contains(const std::string& haystack,
                            const std::string& needle, const std::string& what)
{
    if (haystack.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle + "'\n---\n" +
            haystack + "\n---");
    }
}

static void expect_not_contains(const std::string& haystack,
                                const std::string& needle,
                                const std::string& what)
{
    if (haystack.find(needle) != std::string::npos)
    {
        fail("expected " + what + " NOT to contain '" + needle + "'\n---\n" +
            haystack + "\n---");
    }
}

static void write_file(const fs::path& path, const std::string& contents)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec)
    {
        fail("failed to create directories for: " + path.string() + ": " +
            ec.message());
    }

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f)
    {
        fail("failed to open file: " + path.string());
    }

    f << contents;
    if (!f)
    {
        fail("failed to write file: " + path.string());
    }
}

static fs::path test_dir(const std::string& name)
{
    const auto pid = static_cast<unsigned long>(::getpid());
    return fs::temp_directory_path() /
           ("curlee_cli_int32_narrowing_" + name + "_" + std::to_string(pid));
}

static std::string build_i386(const fs::path& dir, const char* program,
                              const char* what)
{
    write_file(dir / "t.curlee", program);
    const auto built = run_cli_capture({"curlee", "build", "--target",
                                        "freestanding-c", "--arch", "i386",
                                        "-o", "-", (dir / "t.curlee").string()});
    if (built.rc != 0)
    {
        fail(std::string("expected i386 build to succeed for ") + what +
            ":\n" + built.err);
    }
    return built.out;
}

static std::string build_x64(const fs::path& dir, const char* program,
                             const char* what)
{
    write_file(dir / "t.curlee", program);
    const auto built = run_cli_capture({"curlee", "build", "--target",
                                        "freestanding-c", "-o", "-",
                                        (dir / "t.curlee").string()});
    if (built.rc != 0)
    {
        fail(std::string("expected x86-64 build to succeed for ") + what +
            ":\n" + built.err);
    }
    return built.out;
}

// A constant-initialized binding narrows; the x86-64 output is untouched.
static const char* kSimple =
    "fn main() -> Int {\n"
    "  let x: Int = 5;\n"
    "  return x;\n"
    "}\n";

static void check_simple()
{
    const fs::path dir = test_dir("simple");
    const std::string i386 = build_i386(dir, kSimple, "a constant let");
    expect_contains(i386, "int32_t x = 5;", "i386 C");
    expect_contains(i386, "int64_t curlee_main(void)", "i386 C");

    const std::string x64 = build_x64(dir, kSimple, "a constant let");
    expect_not_contains(x64, "int32_t", "x86-64 C");
    expect_contains(x64, "int64_t x = 5;", "x86-64 C");
}

// A binding fed by an unconstrained parameter never narrows, and a store
// of an unconstrained value drops a previously proven binding.
static const char* kUnproven =
    "fn f(a: Int) -> Int {\n"
    "  let y: Int = a;\n"
    "  y = 3;\n"
    "  let x: Int = 5;\n"
    "  x = a;\n"
    "  return x + y;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f(5);\n"
    "}\n";

static void check_unproven()
{
    const fs::path dir = test_dir("unproven");
    const std::string i386 = build_i386(dir, kUnproven, "param-fed lets");
    expect_contains(i386, "int64_t y = a;", "i386 C");
    expect_contains(i386, "int64_t x = 5;", "i386 C");
    expect_not_contains(i386, "int32_t", "i386 C");
}

// The loop kernel: bounds and the induction variable narrow (their proof
// comes from the desugared loop invariants), while the unconstrained
// accumulator stays wide — so `/`/`%` keep the 64-bit guard here.
static const char* kLoop =
    "fn kernel(p: Int) -> Int {\n"
    "  let acc: Int = 1;\n"
    "  let z: Int = p;\n"
    "  let flag: Bool = true;\n"
    "  for (i in 1..64) {\n"
    "    acc = (acc + i * 3) % (i + 1);\n"
    "    z = z + 1;\n"
    "    flag = false;\n"
    "  }\n"
    "  return acc + z;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return kernel(0);\n"
    "}\n";

static void check_loop()
{
    const fs::path dir = test_dir("loop");
    const std::string i386 = build_i386(dir, kLoop, "the loop kernel");
    expect_contains(i386, "int32_t __for_lo = 1;", "i386 C");
    expect_contains(i386, "int32_t __for_hi = 64;", "i386 C");
    expect_contains(i386, "int32_t i = __for_lo;", "i386 C");
    expect_contains(i386, "int64_t acc = 1;", "i386 C");
    expect_contains(i386, "int64_t z = p;", "i386 C");
    expect_contains(i386, "curlee_divmod_guard(", "i386 C");
    expect_not_contains(i386, "curlee_divmod_guard32", "i386 C");

    const std::string x64 = build_x64(dir, kLoop, "the loop kernel");
    expect_not_contains(x64, "int32_t", "x86-64 C");
}

// User range invariants let the accumulator narrow too; the fully
// narrowed loop divides in 32 bits with no 64-bit helpers.
static const char* kInvariant =
    "fn kernel() -> Int {\n"
    "  let acc: Int = 1;\n"
    "  for (i in 1..64) [ invariant 0 <= acc; invariant acc <= 100; ] {\n"
    "    acc = (acc + i * 3) % (i + 1);\n"
    "  }\n"
    "  return acc;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return kernel();\n"
    "}\n";

static void check_invariant()
{
    const fs::path dir = test_dir("invariant");
    const std::string i386 = build_i386(dir, kInvariant, "an annotated loop");
    expect_contains(i386, "int32_t acc = 1;", "i386 C");
    expect_contains(i386, "int32_t i = __for_lo;", "i386 C");
    expect_contains(i386, "curlee_divmod_guard32(", "i386 C");
    expect_contains(i386, "static inline int32_t curlee_divmod_guard32(",
                   "i386 C");
    expect_not_contains(i386, "static inline int64_t curlee_divmod_guard(",
                        "i386 C");
}

// A proven division site selects the 32-bit guard as well.
static const char* kDivision =
    "fn f() -> Int {\n"
    "  let x: Int = 100;\n"
    "  let q: Int = x / 7;\n"
    "  return q + x;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f();\n"
    "}\n";

static void check_division()
{
    const fs::path dir = test_dir("division");
    const std::string i386 = build_i386(dir, kDivision, "a proven division");
    expect_contains(i386, "int32_t x = 100;", "i386 C");
    expect_contains(i386, "int32_t q = curlee_divmod_guard32(", "i386 C");
    expect_not_contains(i386, "static inline int64_t curlee_divmod_guard(",
                        "i386 C");
}

// Shadowing a disqualified binding does not resurrect narrowing for the
// inner scope: the name stays out for the rest of the function.
static const char* kShadow =
    "fn f(a: Int) -> Int {\n"
    "  let x: Int = a;\n"
    "  if (a > 0) {\n"
    "    let x: Int = 5;\n"
    "    return x + 1;\n"
    "  }\n"
    "  return x;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f(1);\n"
    "}\n";

static void check_shadow()
{
    const fs::path dir = test_dir("shadow");
    const std::string i386 =
        build_i386(dir, kShadow, "shadowing a disqualified binding");
    expect_contains(i386, "int64_t x = a;", "i386 C");
    expect_contains(i386, "int64_t x = 5;", "i386 C");
    expect_not_contains(i386, "int32_t", "i386 C");
}

// A contract-less loop proves only its entry state: stores and arithmetic
// inside it can never narrow.
static const char* kSinglePass =
    "fn f(c: Bool, y: Int) -> Int {\n"
    "  let i: Int = 0;\n"
    "  while (c) {\n"
    "    i = y + 1;\n"
    "  }\n"
    "  return i;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f(true, 41);\n"
    "}\n";

static void check_single_pass()
{
    const fs::path dir = test_dir("single_pass");
    const std::string i386 =
        build_i386(dir, kSinglePass, "a contract-less loop");
    expect_contains(i386, "int64_t i = 0;", "i386 C");
    expect_not_contains(i386, "int32_t", "i386 C");
}

// A wide hex literal computes in 32-bit unsigned C arithmetic, so it
// poisons the bindings it touches; a past-`int64_t` decimal literal is
// skipped as promoting instead. An uppercase hex literal in range is an
// ordinary C `int` and narrows like a decimal one, in either letter case.
static const char* kHex =
    "fn f() -> Int {\n"
    "  let i: Int = 3;\n"
    "  let u: Int = 0X10;\n"
    "  let v: Int = 0x7fffffff;\n"
    "  let m: Int = i + 0x7fffffff;\n"
    "  let w: Int = i + 18446744073709551616;\n"
    "  let h: Int = i + 0x80000000;\n"
    "  let xh: Int = i + 0xFFFFFFFFF;\n"
    "  let oh: Int = i + 0X1F;\n"
    "  return u;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f();\n"
    "}\n";

static void check_hex()
{
    const fs::path dir = test_dir("hex");
    const std::string i386 =
        build_i386(dir, kHex, "wide and uppercase hex literals");
    expect_contains(i386, "int32_t u = 0X10;", "i386 C");
    expect_contains(i386, "int32_t v = 0x7fffffff;", "i386 C");
    expect_contains(i386, "int64_t m = ", "i386 C");
    expect_contains(i386, "int64_t i = 3;", "i386 C");
    expect_contains(i386, "int64_t w = ", "i386 C");
    expect_contains(i386, "int64_t h = ", "i386 C");
    expect_contains(i386, "int64_t xh = ", "i386 C");
    expect_contains(i386, "int32_t oh = (i + 0X1F);", "i386 C");
}

// Mixing a tracked binding with an untracked one (here a parameter)
// promotes the operation to 64 bits: the tracked binding keeps its proof.
static const char* kMixed =
    "fn f(p: Int) -> Int {\n"
    "  let i: Int = 3;\n"
    "  let m: Int = i + p;\n"
    "  return m;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f(10);\n"
    "}\n";

static void check_mixed()
{
    const fs::path dir = test_dir("mixed");
    const std::string i386 =
        build_i386(dir, kMixed, "a parameter-mixed addition");
    expect_contains(i386, "int32_t i = 3;", "i386 C");
    expect_contains(i386, "int64_t m = ", "i386 C");
}

// Grouping is transparent to the range probe: parenthesized narrow leaves
// still narrow.
static const char* kGroup =
    "fn f() -> Int {\n"
    "  let i: Int = 3;\n"
    "  let g: Int = (i) + (1);\n"
    "  return g;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f();\n"
    "}\n";

static void check_group()
{
    const fs::path dir = test_dir("group");
    const std::string i386 =
        build_i386(dir, kGroup, "parenthesized operands");
    expect_contains(i386, "int32_t i = 3;", "i386 C");
    expect_contains(i386, "int32_t g = ", "i386 C");
}

// Nested arithmetic is checked at every level: each node's own value must
// fit, not just the outermost one.
static const char* kNested =
    "fn f() -> Int {\n"
    "  let i: Int = 3;\n"
    "  let n: Int = (i + 1) + 2;\n"
    "  return n;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f();\n"
    "}\n";

static void check_nested()
{
    const fs::path dir = test_dir("nested");
    const std::string i386 = build_i386(dir, kNested, "nested additions");
    expect_contains(i386, "int32_t i = 3;", "i386 C");
    expect_contains(i386, "int32_t n = ", "i386 C");
}

// Unary minus is checked like any other inline op.
static const char* kUnary =
    "fn f() -> Int {\n"
    "  let i: Int = 3;\n"
    "  let u: Int = -i;\n"
    "  return u;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f();\n"
    "}\n";

static void check_unary()
{
    const fs::path dir = test_dir("unary");
    const std::string i386 = build_i386(dir, kUnary, "a negation");
    expect_contains(i386, "int32_t i = 3;", "i386 C");
    expect_contains(i386, "int32_t u = ", "i386 C");
}

// An intermediate that leaves the range poisons the bindings it mentions,
// even when the final stored value would fit: the C computation wraps
// before the store.
static const char* kOverflowUse =
    "fn f() -> Int {\n"
    "  let i: Int = 60;\n"
    "  let o: Int = i * 1000000000;\n"
    "  return o;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f();\n"
    "}\n";

static void check_overflow_use()
{
    const fs::path dir = test_dir("overflow_use");
    const std::string i386 =
        build_i386(dir, kOverflowUse, "an overflowing intermediate");
    expect_contains(i386, "int64_t i = 60;", "i386 C");
    expect_contains(i386, "int64_t o = ", "i386 C");
    expect_not_contains(i386, "int32_t", "i386 C");
}

// A decimal literal past the range promotes to C `long`: the operation
// stays 64-bit and the tracked binding keeps its proof.
static const char* kDecimalWide =
    "fn f() -> Int {\n"
    "  let i: Int = 3;\n"
    "  let w: Int = i + 5000000000;\n"
    "  return w;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f();\n"
    "}\n";

static void check_decimal_wide()
{
    const fs::path dir = test_dir("decimal_wide");
    const std::string i386 =
        build_i386(dir, kDecimalWide, "a promoting decimal literal");
    expect_contains(i386, "int32_t i = 3;", "i386 C");
    expect_contains(i386, "int64_t w = ", "i386 C");
}

// A call result is 64-bit: mixing one into an operation promotes it, and
// the tracked binding keeps its proof. (A general call never lowers inside
// an expression, so the operation keeps the 64-bit shape by construction.)
static const char* kCallOperand =
    "fn g() -> Int {\n"
    "  return 7;\n"
    "}\n"
    "fn f() -> Int {\n"
    "  let i: Int = 3;\n"
    "  let c: Int = i + g();\n"
    "  return c;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f();\n"
    "}\n";

static void check_call_operand()
{
    const fs::path dir = test_dir("call_operand");
    const std::string i386 =
        build_i386(dir, kCallOperand, "a call-mixed addition");
    expect_contains(i386, "int32_t i = 3;", "i386 C");
    expect_contains(i386, "int64_t c = ", "i386 C");
}

// A `len()` operand lowers but is not a narrow leaf: the operation is
// skipped as 64-bit (promoting), and the tracked binding keeps its proof.
static const char* kLenOperand =
    "fn f() -> Int {\n"
    "  let a: [Int; 4] = [10; 4];\n"
    "  let i: Int = 3;\n"
    "  let c: Int = i + len(a);\n"
    "  return c;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f();\n"
    "}\n";

static void check_len_operand()
{
    const fs::path dir = test_dir("len_operand");
    const std::string i386 =
        build_i386(dir, kLenOperand, "a len()-mixed addition");
    expect_contains(i386, "int32_t i = 3;", "i386 C");
    expect_contains(i386, "int32_t c = ", "i386 C");
}

// A failed lowering still runs the narrowing probe first: the diagnostic
// path is covered with tracking active.
static const char* kError =
    "fn main() -> Int {\n"
    "  let i: Int = 3;\n"
    "  return i + nosuchvar;\n"
    "}\n";

static void check_error()
{
    const fs::path dir = test_dir("error");
    write_file(dir / "t.curlee", kError);
    const auto built = run_cli_capture({"curlee", "build", "--target",
                                        "freestanding-c", "--arch", "i386",
                                        "-o", "-", (dir / "t.curlee").string()});
    if (built.rc == 0)
    {
        fail("expected i386 build to fail for an unknown name");
    }
    expect_contains(built.err, "unknown name 'nosuchvar'", "stderr");
}

// A contracted loop that assigns nothing exercises the loop-carried
// re-proof over an empty set.
static const char* kEmptyLoop =
    "fn f(c: Bool) -> Int {\n"
    "  while (c) [ invariant true; decreases 0; ] {\n"
    "    break;\n"
    "  }\n"
    "  return 0;\n"
    "}\n"
    "fn main() -> Int {\n"
    "  return f(false);\n"
    "}\n";

static void check_empty_loop()
{
    const fs::path dir = test_dir("empty_loop");
    const std::string i386 =
        build_i386(dir, kEmptyLoop, "an empty contracted loop");
    expect_not_contains(i386, "int32_t", "i386 C");
}

int main()
{
    check_simple();
    check_unproven();
    check_loop();
    check_invariant();
    check_division();
    check_shadow();
    check_single_pass();
    check_hex();
    check_mixed();
    check_group();
    check_nested();
    check_unary();
    check_overflow_use();
    check_decimal_wide();
    check_call_operand();
    check_len_operand();
    check_error();
    check_empty_loop();
    return 0;
}
