// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <curlee/verification/solver.h>
#include <limits>
#include <string>

namespace curlee::verification
{

bool fp_exact_enabled()
{
    const char* raw = std::getenv("CURLEE_VERIFY_FP");
    if (raw == nullptr)
    {
        return false;
    }
    const std::string value(raw);
    return value == "1" || value == "true" || value == "on";
}

Solver::Solver() : solver_(ctx_)
{
    solver_.set("unsat_core", true);
    // Issue #309: the timeout exists only on the opt-in exact float path.
    // The default path configures no logic and no timeout at all.
    if (fp_exact_enabled())
    {
        z3::params timeout(ctx_);
        timeout.set(":timeout", kFpExactTimeoutMs);
        solver_.set(timeout);
    }
}

CheckResult Solver::record(z3::check_result res)
{
    switch (res)
    {
    case z3::sat:
        last_result_ = CheckResult::Sat;
        last_model_ = solver_.get_model();
        return CheckResult::Sat;
    case z3::unsat:
        last_result_ = CheckResult::Unsat;
        last_model_.reset();
        return CheckResult::Unsat;
    default:
        last_result_ = CheckResult::Unknown;
        last_model_.reset();
        return CheckResult::Unknown;
    }
}

z3::context& Solver::context()
{
    return ctx_;
}

void Solver::add(const z3::expr& constraint)
{
    solver_.add(constraint);
}

void Solver::push()
{
    solver_.push();
    last_result_.reset();
    last_model_.reset();
}

void Solver::pop()
{
    solver_.pop();
    last_result_.reset();
    last_model_.reset();
}

CheckResult Solver::check()
{
    last_check_used_assumptions_ = false;
    return record(solver_.check());
}

void Solver::set_timeout_ms(unsigned ms)
{
    timeout_ms_ = ms;
    solver_.set("timeout", ms);
}

unsigned Solver::timeout_ms() const
{
    return timeout_ms_;
}

void Solver::assume(const z3::expr& constraint)
{
    assumptions_.push_back(constraint);
}

void Solver::clear_assumptions()
{
    assumptions_.clear();
}

CheckResult Solver::check_with_assumptions()
{
    last_check_used_assumptions_ = true;
    z3::expr_vector tracked(ctx_);
    for (const auto& assumption : assumptions_)
    {
        tracked.push_back(assumption);
    }
    return record(solver_.check(tracked));
}

std::vector<std::string> Solver::unsat_core() const
{
    std::vector<std::string> core;
    if (!last_result_.has_value() || *last_result_ != CheckResult::Unsat ||
        (!unsat_core_enabled_ && !last_check_used_assumptions_))
    {
        return core;
    }
    const z3::expr_vector raw = solver_.unsat_core();
    core.reserve(raw.size());
    for (unsigned i = 0; i < raw.size(); ++i)
    {
        core.push_back(raw[i].to_string());
    }
    return core;
}

std::string Solver::reason_unknown() const
{
    return solver_.reason_unknown();
}

std::optional<Model> Solver::model_for(const std::vector<z3::expr>& vars) const
{
    if (!last_result_.has_value() || *last_result_ != CheckResult::Sat)
    {
        return std::nullopt;
    }

    // ASSERT_INVARIANT: solver.sat-has-model
    assert(last_model_.has_value()); // GCOVR_EXCL_LINE

    Model model;
    model.entries.reserve(vars.size());

    for (const auto& var : vars)
    {
        const auto name = var.decl().name().str();
        const auto value = last_model_->eval(var, true).to_string();
        model.entries.push_back({name, value});
    }

    return model;
}

void Solver::clear_timeout()
{
    z3::params p(ctx_);
    p.set("timeout", std::numeric_limits<unsigned>::max());
    solver_.set(p);
}

void Solver::enable_unsat_core()
{
    z3::params p(ctx_);
    p.set("unsat_core", true);
    solver_.set(p);
    unsat_core_enabled_ = true;
}

std::vector<std::string> Solver::unsat_core()
{
    std::vector<std::string> out;
    if (!last_result_.has_value() || *last_result_ != CheckResult::Unsat ||
        (!unsat_core_enabled_ && !last_check_used_assumptions_))
    {
        return out;
    }
    const z3::expr_vector core = solver_.unsat_core();
    out.reserve(core.size());
    for (unsigned i = 0; i < core.size(); ++i)
    {
        out.push_back(core[i].to_string());
    }
    return out;
}

std::string Solver::format_model(const Model& model)
{
    std::string out;
    auto entries = model.entries;
    std::sort(entries.begin(), entries.end(),
              [](const ModelEntry& a, const ModelEntry& b) { return a.name < b.name; });

    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        if (i > 0)
        {
            out.append("\n");
        }
        out.append(entries[i].name);
        out.append(" = ");
        out.append(entries[i].value);
    }
    return out;
}

} // namespace curlee::verification
