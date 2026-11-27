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

using V = curlee::verification::Verifier;

static void check_checker_internal_cov_45()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    auto force_unknown = [](V& target)
    {
        z3::params p(target.solver_.context());
        p.set("rlimit", static_cast<unsigned>(1));
        target.solver_.solver_.set(p);
    };
    auto heavy_goal = [](V& target)
    {
        auto& ctx = target.solver_.context();
        z3::expr goal = ctx.bool_val(true);
        for (int i = 0; i < 200; ++i)
        {
            const std::string name =
                "gap_n" + std::to_string(i);
            z3::expr xi = ctx.int_const(name.c_str());
            goal = goal && ((xi * xi) == (i + 1));
        }
        return goal;
    };
    auto expect_diag = [&](V& target,
                           const std::string& what,
                           const std::string& needle)
    {
        if (target.diags_.empty())
        {
            fail("expected diagnostic for " + what);
        }
        if (target.diags_.back().message.find(needle) ==
            std::string::npos)
        {
            fail("wrong diagnostic for " + what + ": " +
                 target.diags_.back().message);
        }
    };
    // check_read_in_bounds under exhaustion reports the
    // contract-bounds failure with the Unknown suffix.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        force_unknown(vx);
        vx.facts_.push_back(heavy_goal(vx));
        z3::expr idx =
            vx.solver_.context().int_const("rb_gap_i");
        z3::expr elt =
            vx.solver_.context().int_const("rb_gap_e");
        curlee::verification::ArrayRead read{
            "rb_gap", s, idx, elt,
            vx.solver_.context().bool_val(true),
            std::vector<z3::expr>{}};
        curlee::verification::ArrayMeta meta;
        meta.len = 4;
        vx.check_read_in_bounds(read, meta, {});
        expect_diag(vx, "unknown contract read",
                    "array index out of bounds for 'rb_gap' "
                    "in a contract (array length 4)");
        expect_diag(vx, "unknown contract read suffix",
                    "(solver returned unknown)");
    }
    // The symbolic-length diagnostic names the required len() guard and
    // retains the solver-unknown suffix through the same production mapper.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        z3::expr idx = vx.solver_.context().int_const("slice_gap_i");
        z3::expr elt = vx.solver_.context().int_const("slice_gap_e");
        curlee::verification::ArrayRead read{
            "slice_gap", s, idx, elt,
            vx.solver_.context().bool_val(true),
            std::vector<z3::expr>{}};
        curlee::verification::ArrayMeta meta;
        meta.elem_kind = curlee::types::TypeKind::Int;
        meta.symbolic_len =
            vx.solver_.context().int_const("slice_gap_len");
        vx.report_read_out_of_bounds(read, meta,
                                     curlee::verification::CheckResult::Unknown);
        expect_diag(vx, "unknown symbolic contract read",
                    "slice length is not sufficient");
        if (vx.diags_.back().message.find("(solver returned unknown)") ==
            std::string::npos)
        {
            fail("symbolic contract read omitted the solver-unknown suffix");
        }
        if (vx.diags_.back().notes.empty() ||
            vx.diags_.back().notes.back().message.find(
                "len(slice_gap)") == std::string::npos)
        {
            fail("symbolic contract read did not suggest a len() guard");
        }
    }
}

static void check_checker_internal_cov_46()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    auto force_unknown = [](V& target)
    {
        z3::params p(target.solver_.context());
        p.set("rlimit", static_cast<unsigned>(1));
        target.solver_.solver_.set(p);
    };
    auto heavy_goal = [](V& target)
    {
        auto& ctx = target.solver_.context();
        z3::expr goal = ctx.bool_val(true);
        for (int i = 0; i < 200; ++i)
        {
            const std::string name =
                "gap_n" + std::to_string(i);
            z3::expr xi = ctx.int_const(name.c_str());
            goal = goal && ((xi * xi) == (i + 1));
        }
        return goal;
    };
    auto expect_diag = [&](V& target,
                           const std::string& what,
                           const std::string& needle)
    {
        if (target.diags_.empty())
        {
            fail("expected diagnostic for " + what);
        }
        if (target.diags_.back().message.find(needle) ==
            std::string::npos)
        {
            fail("wrong diagnostic for " + what + ": " +
                 target.diags_.back().message);
        }
    };
    // A float obligation the solver cannot close reports
    // the Unknown suffix rather than passing silently.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        force_unknown(vx);
        vx.check_float_obligation(
            s, heavy_goal(vx), "gap floor failed", {});
        expect_diag(vx, "unknown float obligation",
                    "gap floor failed "
                    "(solver returned unknown)");
    }
}

static void check_checker_internal_cov_47()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    auto force_unknown = [](V& target)
    {
        z3::params p(target.solver_.context());
        p.set("rlimit", static_cast<unsigned>(1));
        target.solver_.solver_.set(p);
    };
    auto heavy_goal = [](V& target)
    {
        auto& ctx = target.solver_.context();
        z3::expr goal = ctx.bool_val(true);
        for (int i = 0; i < 200; ++i)
        {
            const std::string name =
                "gap_n" + std::to_string(i);
            z3::expr xi = ctx.int_const(name.c_str());
            goal = goal && ((xi * xi) == (i + 1));
        }
        return goal;
    };
    auto expect_diag = [&](V& target,
                           const std::string& what,
                           const std::string& needle)
    {
        if (target.diags_.empty())
        {
            fail("expected diagnostic for " + what);
        }
        if (target.diags_.back().message.find(needle) ==
            std::string::npos)
        {
            fail("wrong diagnostic for " + what + ": " +
                 target.diags_.back().message);
        }
    };
    // check_array_index_bounds under exhaustion names the
    // index interval with the Unknown suffix.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        force_unknown(vx);
        vx.facts_.push_back(heavy_goal(vx));
        z3::expr idx =
            vx.solver_.context().int_const("ib_gap_i");
        vx.check_array_index_bounds(s, "ib_gap", idx, 4);
        expect_diag(vx, "unknown index bounds",
                    "solver returned unknown; cannot prove "
                    "index in 0..3");
    }
    // The slice-length overload takes the same fail-closed Unknown path.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        force_unknown(vx);
        vx.facts_.push_back(heavy_goal(vx));
        z3::expr idx =
            vx.solver_.context().int_const("slice_index_gap_i");
        z3::expr len =
            vx.solver_.context().int_const("slice_index_gap_len");
        vx.check_array_index_bounds(s, "slice_index_gap", idx, len);
        expect_diag(vx, "unknown symbolic slice index bounds",
                    "solver returned unknown; cannot prove slice index");
    }
}

static void check_checker_internal_cov_48()
{
    const curlee::source::Span s{.start = 0, .end = 1};
    auto force_unknown = [](V& target)
    {
        z3::params p(target.solver_.context());
        p.set("rlimit", static_cast<unsigned>(1));
        target.solver_.solver_.set(p);
    };
    auto heavy_goal = [](V& target)
    {
        auto& ctx = target.solver_.context();
        z3::expr goal = ctx.bool_val(true);
        for (int i = 0; i < 200; ++i)
        {
            const std::string name =
                "gap_n" + std::to_string(i);
            z3::expr xi = ctx.int_const(name.c_str());
            goal = goal && ((xi * xi) == (i + 1));
        }
        return goal;
    };
    auto expect_diag = [&](V& target,
                           const std::string& what,
                           const std::string& needle)
    {
        if (target.diags_.empty())
        {
            fail("expected diagnostic for " + what);
        }
        if (target.diags_.back().message.find(needle) ==
            std::string::npos)
        {
            fail("wrong diagnostic for " + what + ": " +
                 target.diags_.back().message);
        }
    };
    // check_narrowing_store under exhaustion reports the
    // U64 non-negativity rule with the Unknown suffix.
    {
        curlee::types::TypeInfo ti_gap;
        V vx(ti_gap);
        force_unknown(vx);
        vx.facts_.push_back(heavy_goal(vx));
        z3::expr val =
            vx.solver_.context().int_const("nb_gap_v");
        vx.check_narrowing_store(
            s, "nb_gap", val,
            curlee::types::TypeKind::U64);
        expect_diag(vx, "unknown narrowing store",
                    "solver returned unknown; cannot prove "
                    "the value fits U64");
    }
}

int main()
{
    check_checker_internal_cov_45();
    check_checker_internal_cov_46();
    check_checker_internal_cov_47();
    check_checker_internal_cov_48();
    std::cout << "verification_checker_internal_cov11_tests: all passed\n";
    return 0;
}
