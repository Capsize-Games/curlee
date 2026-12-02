// SPDX-License-Identifier: Apache-2.0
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
 * unset the solver runs the default path: the issue #385 resource policy
 * below (default timeout, no pinned logic).
 */
[[nodiscard]] bool fp_exact_enabled();

/**
 * @brief Solver timeout applied only on the opt-in exact float path.
 *
 * Milliseconds of Z3 time per `check()` while `fp_exact_enabled()`. This
 * constant must only be referenced behind that gate; the default path uses
 * `kDefaultTimeoutMs` instead.
 */
inline constexpr unsigned kFpExactTimeoutMs = 5000;

/**
 * @brief Default solver resource policy (issue #385).
 *
 * Milliseconds of Z3 time per `check()` on every solver, set in the
 * constructor so no obligation can hang a `check()` unboundedly. Hot
 * per-query paths may tighten the bound with `set_timeout_ms()` (restored
 * afterwards with `clear_timeout()`, which falls back to this default,
 * never to unbounded).
 *
 * Deliberately generous, not tight: legitimate bit-vector obligations take
 * tens of seconds of wall clock under load (the pinned
 * `tests/audit/joeos_05_bitwise_pack_pci.curlee` round-trip burns ~50 s
 * wall time on a heavily loaded box, and its header documents >30 s even
 * for a 16-bit bound), so a tight default would turn load into `Unknown`
 * failures. Calibration: ~6x headroom over the slowest legitimate query
 * observed; only truly pathological queries ever reach it.
 *
 * No Z3 logic is pinned: obligations span several theories (linear integer
 * arithmetic, arrays, uninterpreted functions, opt-in floating point), so a
 * single `(set-logic ...)` would reject legal queries. The bound above is
 * the policy; a timed-out or otherwise undecided query reports `Unknown`,
 * which the checker always treats as a hard error, never a pass.
 */
inline constexpr unsigned kDefaultTimeoutMs = 300000;

/**
 * @brief Per-obligation budget for strict-overflow proofs (issue #393).
 *
 * The shift/div/mod round-trip query behind `ok_shift_left_bounded`
 * costs ~4.4-4.8 s of Z3 time (measured on system Z3 4.13.3), so the
 * historical 5000 ms bound left ~160 ms of headroom and any CPU
 * contention flipped the proof to `Unknown` (which fails closed).
 * 15000 ms keeps ~3x headroom while staying far below the default
 * policy bound; a timeout still fails closed as a hard error.
 */
inline constexpr unsigned kStrictOverflowTimeoutMs = 15000;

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
    [[nodiscard]] std::optional<Model>
         model_for(const std::vector<z3::expr>& vars) const;
    [[nodiscard]] static std::string format_model(const Model& model);

    // Tighten the bound for subsequent checks to `ms` milliseconds
    // (`0` disables the bound again; reserved for callers that prove a
    // query decidable without it — the checker never does this). Used to
    // keep the larger relational queries diagnosable instead of consuming
    // the whole default budget. Each caller restores via clear_timeout().
    void set_timeout_ms(unsigned ms);
    [[nodiscard]] unsigned timeout_ms() const;
    // Restore the issue #385 default bound (`kDefaultTimeoutMs`), never
    // unbounded: scoped per-query tightening always falls back to the
    // global policy.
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
    // unsat_core() renders it as strings. A check run
    // under tracked assumptions records its core without this opt-in
    // (see assume); empty when the last result was not `Unsat`, or an
    // assumption-free Unsat ran without the opt-in.
    void enable_unsat_core();

    // The solver's own reason for the last Unknown answer (for
    // example "timeout"); only meaningful after Unknown.
    [[nodiscard]] std::string reason_unknown() const;

  private:
    [[nodiscard]] CheckResult record(z3::check_result res);

    z3::context ctx_;
    z3::solver solver_;
    std::optional<CheckResult> last_result_;
    std::optional<z3::model> last_model_;
    unsigned timeout_ms_ = kDefaultTimeoutMs;
    std::vector<z3::expr> assumptions_;
    bool unsat_core_enabled_ = false;
    // True when the most recent check ran under tracked assumptions, so a
    // resulting Unsat names them even without enable_unsat_core.
    bool last_check_used_assumptions_ = false;
};

} // namespace curlee::verification
