// SPDX-License-Identifier: Apache-2.0
#include <curlee/verification/solver.h>
#include <iostream>
#include <string>

static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
}

int main()
{
    using namespace curlee::verification;

    // model_for before any check should return nullopt
    {
        Solver s;
        auto& ctx = s.context();
        z3::expr x = ctx.int_const("x");
        const auto maybe = s.model_for({x});
        if (maybe.has_value())
        {
            fail("expected no model before check");
        }
    }

    // SAT model and formatting (also checks sorting)
    {
        Solver s;
        auto& ctx = s.context();
        z3::expr a = ctx.int_const("a");
        z3::expr b = ctx.int_const("b");
        s.add(a == 1);
        s.add(b == 2);

        const auto res = s.check();
        if (res != CheckResult::Sat)
        {
            fail("expected satisfiable result");
        }

        const auto maybe = s.model_for({b, a});
        if (!maybe.has_value())
        {
            fail("expected model to be present after SAT");
        }
        const auto model = *maybe;
        if (model.entries.size() < 2)
        {
            fail("expected at least two entries in model");
        }

        const auto fmt = Solver::format_model(model);
        // Should be sorted by name: a then b
        if (fmt != "a = 1\nb = 2")
        {
            fail(std::string("unexpected model formatting: ") + fmt);
        }
    }

    // UNSAT case should return Unsat and model_for should be nullopt
    {
        Solver s;
        auto& ctx = s.context();
        z3::expr x = ctx.int_const("x");
        s.add(x == 1);
        s.add(x == 2);

        const auto res = s.check();
        if (res != CheckResult::Unsat)
        {
            fail("expected unsatisfiable result");
        }

        const auto maybe = s.model_for({x});
        if (maybe.has_value())
        {
            fail("expected no model for UNSAT");
        }
    }

    // Timeout control (issues #264, #385): the default is the #385
    // resource-policy bound, setting a tighter bound records it, a
    // bounded check still decides easy queries, and clear_timeout()
    // falls back to the policy default — never to unbounded.
    {
        Solver s;
        if (s.timeout_ms() != kDefaultTimeoutMs)
        {
            fail("expected the solver timeout to default to the policy bound");
        }
        s.set_timeout_ms(60000);
        if (s.timeout_ms() != 60000)
        {
            fail("expected the solver timeout to record the bound");
        }
        auto& ctx = s.context();
        z3::expr x = ctx.int_const("x");
        s.add(x > 0);
        s.add(x < 2);
        if (s.check() != CheckResult::Sat)
        {
            fail("expected a bounded check to stay decidable");
        }
        // Bad: after tightening, clearing must restore the policy bound,
        // not leak an unbounded solver.
        s.set_timeout_ms(5000);
        s.clear_timeout();
        if (s.timeout_ms() != kDefaultTimeoutMs)
        {
            fail("expected clear_timeout to restore the policy bound");
        }
        s.set_timeout_ms(0);
        if (s.timeout_ms() != 0)
        {
            fail("expected the solver timeout to disable again");
        }
    }

    // Sad (issue #385): a heavy nonlinear query through the default
    // policy bound terminates instead of hanging. The 200 independent
    // quadratics are jointly unsatisfiable (most i + 1 are not perfect
    // squares), so a bounded solver must decide Unsat rather than drift.
    {
        Solver s;
        auto& ctx = s.context();
        z3::expr goal = ctx.bool_val(true);
        for (int i = 0; i < 200; ++i)
        {
            z3::expr xi =
                ctx.int_const(("policy_n" + std::to_string(i)).c_str());
            goal = goal && ((xi * xi) == (i + 1));
        }
        s.add(goal);
        if (s.check() != CheckResult::Unsat)
        {
            fail("expected the heavy query to stay decidable");
        }
    }

    // Assumptions with an unsat core (issue #264): the tracked subset
    // driving Unsat is extractable, and the core is empty otherwise.
    {
        Solver s;
        auto& ctx = s.context();
        z3::expr x = ctx.int_const("x");
        z3::expr assume_eq = (x == 1);
        s.add(x == 2);
        s.assume(assume_eq);
        if (s.check_with_assumptions() != CheckResult::Unsat)
        {
            fail("expected Unsat under a conflicting assumption");
        }
        const auto core = s.unsat_core();
        if (core.empty())
        {
            fail("expected a non-empty unsat core");
        }
        bool names_assumption = false;
        for (const auto& entry : core)
        {
            if (entry.find("x") != std::string::npos)
            {
                names_assumption = true;
            }
        }
        if (!names_assumption)
        {
            fail("expected the unsat core to name the assumption");
        }
        s.clear_assumptions();
        if (s.check() != CheckResult::Sat)
        {
            fail("expected Sat without the conflicting assumption");
        }
        if (!s.unsat_core().empty())
        {
            fail("expected no core without a tracked Unsat");
        }
    }

    // A reason string is readable after a check (issue #264): after a
    // decided (Sat) check there is no Unknown reason, so the string
    // must be empty. Unknown production itself is covered
    // deterministically at the checker level via rlimit forcing.
    {
        Solver s;
        s.set_timeout_ms(60000);
        auto& ctx = s.context();
        z3::expr x = ctx.int_const("x");
        s.add(x > 0);
        if (s.check() != CheckResult::Sat)
        {
            fail("expected Sat before reading the reason");
        }
        if (!s.reason_unknown().empty())
        {
            fail("expected no Unknown reason after a Sat check");
        }
    }

    // The const unsat_core() overload after a Sat check is empty
    // (issue #266): the not-Unsat arm returns before touching the solver.
    {
        Solver s;
        auto& ctx = s.context();
        z3::expr y = ctx.int_const("y");
        s.add(y == 1);
        if (s.check() != CheckResult::Sat)
        {
            fail("expected Sat for the const-core probe");
        }
        const Solver& view = s;
        if (!view.unsat_core().empty())
        {
            fail("expected no core after Sat through const access");
        }
    }

    // The const overload with enable_unsat_core reports the tracked core
    // (issue #266): the enabled arm proceeds past the gate.
    {
        Solver s;
        auto& ctx = s.context();
        z3::expr z = ctx.int_const("z");
        s.enable_unsat_core();
        s.assume(z == 1);
        s.assume(z == 2);
        if (s.check_with_assumptions() != CheckResult::Unsat)
        {
            fail("expected Unsat for the const enabled-core probe");
        }
        const Solver& view = s;
        if (view.unsat_core().empty())
        {
            fail("expected the tracked core through const access when enabled");
        }
    }

    std::cout << "OK\n";
    return 0;
}
