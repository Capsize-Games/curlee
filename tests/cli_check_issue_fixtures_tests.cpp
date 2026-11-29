// SPDX-License-Identifier: Apache-2.0
//
// End-to-end `curlee check` over the issue fixtures (issues #263-#266,
// #287, #305): the positive fixtures must verify cleanly through the full
// parse -> resolve -> type-check -> verify pipeline, and each negative
// fixture must fail with its documented diagnostic. Wiring the fixtures
// here (instead of only parsing them) drives the verifier paths the
// inline unit tests do not reach.
#include <cstdlib>
#include <curlee/cli/cli.h>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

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
                            const std::string& needle,
                            const std::string& what)
{
    if (haystack.find(needle) == std::string::npos)
    {
        fail("expected " + what + " to contain '" + needle + "'\n---\n" + haystack + "\n---");
    }
}

static void check_passes(const std::string& fixture)
{
    const std::string path = std::string("tests/fixtures/") + fixture;
    const auto run = run_cli_capture({"curlee", "check", path});
    if (run.rc != 0)
    {
        fail("expected check to pass for " + fixture + ":\n" + run.err);
    }
}

static void check_fails_with(const std::string& fixture, const std::string& needle)
{
    const std::string path = std::string("tests/fixtures/") + fixture;
    const auto run = run_cli_capture({"curlee", "check", path});
    if (run.rc != 1)
    {
        fail("expected check to fail for " + fixture);
    }
    expect_contains(run.err, needle, fixture + " stderr");
}

int main()
{
    // Typestate chains verify end to end (issue #263 M4).
    check_passes("check_state_open_read_close_ok.curlee");
    check_passes("check_state_predicate.curlee");
    check_passes("check_static_state.curlee");

    // Exactly-once linearity verifies (issue #263 M4).
    check_passes("check_linear_consume_ok.curlee");

    // Relational equivalences verify (issues #264-#266), including the
    // stateful-transfer and ghost-function shapes.
    check_passes("check_equiv_straightline_ok.curlee");
    check_passes("check_equiv_stateful_transfer_ok.curlee");
    check_passes("check_equiv_ensures_ghost_fn_ok.curlee");

    // Float contracts over linear state verify (issue #305 phase F3).
    check_passes("check_float_contract_linear.curlee");

    // Bitwise and modulo verification verifies (issue #270). These
    // fixtures were previously exercised only by scripts/smoke.sh, so
    // a verifier regression here did not fail ctest.
    check_passes("check_bitwise_ops.curlee");
    check_passes("check_bitwise_modulo.curlee");
    check_passes("check_bitwise_equivalence.curlee");

    // A closed file passed to a reader fails closed at type-check time.
    check_fails_with("check_state_close_then_read.curlee", "use-in-wrong-state");

    // Reading after a transition without rebinding fails closed.
    check_fails_with("check_state_use_after_transition.curlee", "use-after-transition");

    // A double-consumed linear value is rejected.
    check_fails_with("check_linear_double_use.curlee", "used 2 times");

    // An unconsumed linear value is rejected.
    check_fails_with("check_linear_not_consumed.curlee", "never consumed");

    // An off-by-one equivalence fails with a counterexample model.
    check_fails_with("check_equiv_off_by_one.curlee", "does not hold");

    // A loop-bearing equivalence fails closed (outside the relational fragment).
    check_fails_with("check_equiv_loop_unsupported.curlee", "straight-line");

    // A ghost-function equivalence whose own contract fails is rejected.
    check_fails_with("check_equiv_ensures_ghost_fn_fail.curlee", "ensures clause not satisfied");

    // A call violating a callee requires clause fails (this fixture
    // was previously referenced by no test harness).
    check_fails_with("check_requires_fail.curlee",
                     "requires clause not satisfied");

    // A contract over module-level mutable state is opaque (issue #287).
    check_fails_with("check_static_contract_global.curlee",
                     "cannot prove ensures on module-level mutable state");

    // A `forall`-bound variable is not visible inside `old(...)` (issue
    // #320 known gap): per-element framing cannot be written, and checking
    // fails closed instead of accepting silently.
    check_fails_with("check_forall_old_rejected.curlee",
                     "unknown predicate name");

    // Provenance-preserving `addr_of` derefs (issue #340, slice 1):
    // in-bounds offset chains verify, constant and symbolic out-of-bounds
    // accesses fail with a span-precise diagnostic naming the object.
    check_passes("check_ptr_provenance_ok.curlee");
    check_fails_with("check_ptr_provenance_oob_read.curlee",
                     "physical memory read out of bounds for 'q'");
    check_fails_with("check_ptr_provenance_oob_write.curlee",
                     "physical memory write out of bounds for 'q' (object size 8 bytes)");
    check_fails_with("check_ptr_provenance_unproved.curlee",
                     "physical memory read out of bounds for 'q'");

    // Checked `Ptr<T>` provenance (issue #340, first fragment): element-unit
    // offset arithmetic proves within bounds (one-past forms but never
    // reads), same-object comparison/difference proves, and cross-object,
    // scope-exit and join-erased uses fail with span-precise diagnostics.
    check_passes("check_ptr_ok.curlee");
    check_fails_with("check_ptr_oob_read.curlee",
                     "pointer read out of bounds for 'q' (0 <= offset < 16 elements)");
    check_fails_with("check_ptr_oob_arith.curlee",
                     "pointer arithmetic out of bounds for 'q' (0 <= offset <= 16 elements)");
    check_fails_with("check_ptr_unproved.curlee",
                     "pointer read out of bounds for 'q'");
    check_fails_with("check_ptr_cross_object.curlee",
                     "cannot compare pointers into different objects ('a' and 'b')");
    check_fails_with("check_ptr_scope_escape.curlee",
                     "pointer into 'q' outlives its owner (the array's scope has exited)");
    check_fails_with("check_ptr_join_forget.curlee",
                     "cannot determine provenance of pointer read of");

    std::cout << "OK\n";
    return 0;
}
