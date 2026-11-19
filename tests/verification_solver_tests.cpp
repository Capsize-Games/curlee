// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <cstdlib>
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

    // model_for() before any check() should return nullopt.
    {
        Solver solver;
        auto& ctx = solver.context();
        auto x = ctx.int_const("x");

        if (solver.model_for({x}).has_value())
        {
            fail("expected no model before check()");
        }
    }

    {
        Solver solver;
        auto& ctx = solver.context();
        auto x = ctx.int_const("x");
        solver.add(x > 0);
        solver.add(x < 2);

        if (solver.check() != CheckResult::Sat)
        {
            fail("expected satisfiable constraints");
        }

        auto model = solver.model_for({x});
        if (!model.has_value())
        {
            fail("expected model for satisfiable constraints");
        }

        const auto rendered = Solver::format_model(*model);
        if (rendered != "x = 1")
        {
            fail("expected deterministic model output for x");
        }
    }

    {
        Solver solver;
        auto& ctx = solver.context();
        auto x = ctx.int_const("x");
        solver.add(x > 0);
        solver.add(x < 0);

        if (solver.check() != CheckResult::Unsat)
        {
            fail("expected unsatisfiable constraints");
        }

        if (solver.model_for({x}).has_value())
        {
            fail("expected no model for unsatisfiable constraints");
        }
    }

    {
        Solver solver;
        auto& ctx = solver.context();
        auto x = ctx.int_const("x");
        auto y = ctx.int_const("y");
        solver.add(x == 7);
        solver.add(y == 3);

        if (solver.check() != CheckResult::Sat)
        {
            fail("expected satisfiable constraints for formatting");
        }

        auto model = solver.model_for({x, y});
        if (!model.has_value())
        {
            fail("expected model for formatting");
        }

        const auto rendered = Solver::format_model(*model);
        if (rendered != "x = 7\ny = 3")
        {
            fail("expected deterministic model formatting order");
        }
    }

    // push()/pop() should clear cached results and models.
    {
        Solver solver;
        auto& ctx = solver.context();
        auto x = ctx.int_const("x");
        solver.add(x == 1);

        if (solver.check() != CheckResult::Sat)
        {
            fail("expected satisfiable constraints for push/pop test");
        }

        if (!solver.model_for({x}).has_value())
        {
            fail("expected model before push()");
        }

        solver.push();
        if (solver.model_for({x}).has_value())
        {
            fail("expected no model after push() (cache cleared)");
        }

        solver.pop();
        if (solver.model_for({x}).has_value())
        {
            fail("expected no model after pop() (cache cleared)");
        }
    }

    // Issue #309 opt-in flag: `1` / `true` / `on` enable the exact float
    // path, anything else (including unset) keeps the default path.
    {
        const char* old = std::getenv("CURLEE_VERIFY_FP");
        const bool had_old = old != nullptr;
        const std::string saved = had_old ? old : "";
        ::unsetenv("CURLEE_VERIFY_FP");
        if (fp_exact_enabled())
        {
            fail("expected default path with CURLEE_VERIFY_FP unset");
        }

        const char* enabled[] = {"1", "true", "on"};
        for (const char* spelling : enabled)
        {
            ::setenv("CURLEE_VERIFY_FP", spelling, 1);
            if (!fp_exact_enabled())
            {
                fail("expected exact path for CURLEE_VERIFY_FP");
            }
            // The timeout applies only on this path: a trivial check still
            // discharges through the configured solver.
            Solver gated;
            auto& gated_ctx = gated.context();
            auto x = gated_ctx.int_const("x");
            gated.add(x == 1);
            if (gated.check() != CheckResult::Sat)
            {
                fail("expected satisfiable constraints on exact path");
            }
        }

        const char* disabled[] = {"0", "", "yes"};
        for (const char* spelling : disabled)
        {
            ::setenv("CURLEE_VERIFY_FP", spelling, 1);
            if (fp_exact_enabled())
            {
                fail("expected default path for CURLEE_VERIFY_FP value");
            }
        }

        if (had_old)
        {
            ::setenv("CURLEE_VERIFY_FP", saved.c_str(), 1);
        }
        else
        {
            ::unsetenv("CURLEE_VERIFY_FP");
        }
    }

    std::cout << "OK\n";
    return 0;
}
