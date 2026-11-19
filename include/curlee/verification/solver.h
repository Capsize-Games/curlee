// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <optional>
#include <string>
#include <vector>
#include <z3++.h>

/**
 * @file solver.h
 * @brief Thin wrapper around Z3 used by the verification subsystem.
 */

namespace curlee::verification
{

/** @brief Check result from the solver. */
enum class CheckResult
{
    Sat,
    Unsat,
    Unknown,
};

/**
 * @brief Opt-in exact float path (issue #309, phase F4).
 *
 * True when `CURLEE_VERIFY_FP` is `1` (also accepts `true` / `on`, mirroring
 * the archived `CURLEE_VERIFY_HIGHER_POWER` convention). With the variable
 * unset the solver behaves byte-for-byte as the F3 default path: no logic and
 * no timeout are configured.
 */
[[nodiscard]] bool fp_exact_enabled();

/**
 * @brief Solver timeout applied only on the opt-in exact float path.
 *
 * Milliseconds of Z3 time per `check()` while `fp_exact_enabled()`. The
 * default path configures no timeout at all, so this constant must only be
 * referenced behind that gate.
 */
inline constexpr unsigned kFpExactTimeoutMs = 5000;

/** @brief Single entry of a model (variable name and value as string). */
struct ModelEntry
{
    std::string name;
    std::string value;
};

/** @brief Model returned by the solver, as a collection of entries. */
struct Model
{
    std::vector<ModelEntry> entries;
};

/** @brief Solver wrapper exposing a minimal API used by the verifier. */
class Solver
{
  public:
    Solver();

    [[nodiscard]] z3::context& context();
    void add(const z3::expr& constraint);
    void push();
    void pop();
    [[nodiscard]] CheckResult check();
    [[nodiscard]] std::optional<Model> model_for(const std::vector<z3::expr>& vars) const;
    [[nodiscard]] static std::string format_model(const Model& model);

    // Bound every subsequent check to `ms` milliseconds (`0` disables
    // the bound again). Used to keep the larger relational
    // (`QF_UF`) queries diagnosable instead of hanging a `check`.
    // Never enabled globally: each caller restores via clear_timeout()
    // (the Z3 default is unbounded).
    void set_timeout_ms(unsigned ms);
    [[nodiscard]] unsigned timeout_ms() const;
    void clear_timeout();

    // Track one named assumption for the next check_with_assumptions
    // call. Assumptions are checked alongside the asserted facts but
    // stay out of the permanent assertion stack, so an Unsat answer
    // can name the tracked subset that drove it (see unsat_core).
    void assume(const z3::expr& constraint);
    void clear_assumptions();

    // Check under the tracked assumptions; records the result and
    // model exactly like check() does.
    [[nodiscard]] CheckResult check_with_assumptions();

    // Names of the tracked assumptions that drove the last Unsat
    // result; empty unless the last Unsat check either ran under tracked
    // assumptions (issue #264) or followed enable_unsat_core (issue #266).
    // Never throws: without a tracked or enabled Unsat there is no core.
    [[nodiscard]] std::vector<std::string> unsat_core() const;

    // Unsat-core extraction for diagnosability (issue #264 M5): after
    // enable_unsat_core, a subsequent `check()` records the core and
    // the non-const unsat_core() renders it as strings. A check run
    // under tracked assumptions records its core without this opt-in
    // (see assume); empty when the last result was not `Unsat`, or an
    // assumption-free Unsat ran without the opt-in.
    void enable_unsat_core();
    [[nodiscard]] std::vector<std::string> unsat_core();

    // The solver's own reason for the last Unknown answer (for
    // example "timeout"); only meaningful after Unknown.
    [[nodiscard]] std::string reason_unknown() const;

  private:
    [[nodiscard]] CheckResult record(z3::check_result res);

    z3::context ctx_;
    z3::solver solver_;
    std::optional<CheckResult> last_result_;
    std::optional<z3::model> last_model_;
    unsigned timeout_ms_ = 0;
    std::vector<z3::expr> assumptions_;
    bool unsat_core_enabled_ = false;
    // True when the most recent check ran under tracked assumptions, so a
    // resulting Unsat names them even without enable_unsat_core.
    bool last_check_used_assumptions_ = false;
};

} // namespace curlee::verification
