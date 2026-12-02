// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/source/span.h>
#include <string>
#include <string_view>
#include <vector>

/**
 * @file trust_boundary.h
 * @brief Trust-boundary recorder for the verifier (issue #391).
 *
 * This module owns the two append-only trust surfaces the verifier
 * exposes through `verify()` out-parameters for the CLI trust manifest
 * (issue #381): trusted `extern` declarations assumed without proof,
 * and bindings modeled as uninterpreted values.
 *
 * Boundary contract: the recorder stores entries verbatim in recording
 * order and never clears them (declarations are program scope, so a
 * per-function reset would drop entries). The kind strings live here
 * alone — call sites name a recording method, never a string literal —
 * so a new opaque source cannot drift out of sync with the manifest
 * renderer. The checker (`checker.cpp`) records; the CLI
 * (`src/cli/trust_manifest.cpp`) renders; neither duplicates the
 * other's knowledge.
 */

namespace curlee::verification
{

/**
 * @brief One trusted boundary the verifier assumed without proof (issue #381).
 *
 * `kind` is `"fn"` for an `extern fn` declaration or `"static"` for an
 * `extern static` declaration. `has_contracts` is true when the declaration
 * carries assumed contracts (requires/ensures for functions, invariants for
 * statics). The CLI trust manifest lists every entry. `--deny-unproven`
 * does not reject these: extern trust is declared in source (like `unsafe`),
 * while `--deny-unproven` targets the unproven array-access and
 * narrowing-store out-params (the soundness gap the runtime guards paper
 * over). Extern entries are never silent: each one is an explicit row.
 */
struct ExternBoundary
{
    std::string kind;
    std::string function;
    curlee::source::Span span;
    bool has_contracts = false;
};

/**
 * @brief One value the verifier models as uninterpreted (issue #381).
 *
 * `kind` names the opaque source: `"phys-read"` (a `let` initialized from
 * a Phys read, directly or transitively), `"port-read"` (from a port_in*
 * read), `"addr-of"` (an Int binding derived from `addr_of`), `"global"`
 * (a module-level scalar static, whose mutations no single function can
 * bound), or `"param"` (an opaque unsigned-element parameter). The CLI
 * trust manifest lists every entry with its introduction span.
 */
struct OpaqueValue
{
    curlee::source::Span span;
    std::string kind;
    std::string name;
};

/**
 * @brief Append-only recorder for the verifier's trust surfaces.
 *
 * One instance lives in the checker's per-program `Verifier`; every
 * recording site in `checker.cpp` calls exactly one method below, so
 * the set of recorded kinds is fixed here and the manifest renderer
 * can rely on it. Recording is infallible and order-preserving:
 * entries appear in the manifest in the order the verifier visited
 * them. There is intentionally no `clear()`: entries are program
 * scope (see the `collect_globals`/`check_function` call sites).
 */
class TrustBoundaryRecorder
{
  public:
    /** @brief Record an `extern fn` declaration assumed without proof. */
    void record_extern_fn(std::string_view name, curlee::source::Span at,
                          bool has_contracts);

    /** @brief Record an `extern static` declaration assumed without proof. */
    void record_extern_static(std::string_view name, curlee::source::Span at,
                              bool has_contracts);

    /** @brief Record a `let` initialized from a Phys read. */
    void record_phys_read(std::string_view name, curlee::source::Span at);

    /** @brief Record a `let` initialized from a port_in* read. */
    void record_port_read(std::string_view name, curlee::source::Span at);

    /** @brief Record an Int binding derived from `addr_of`. */
    void record_addr_of(std::string_view name, curlee::source::Span at);

    /** @brief Record a module-level scalar static (never `extern`). */
    void record_global(std::string_view name, curlee::source::Span at);

    /** @brief Record an opaque unsigned-element parameter. */
    void record_opaque_param(std::string_view name, curlee::source::Span at);

    /** @brief Every recorded trusted boundary, in recording order. */
    [[nodiscard]] const std::vector<ExternBoundary>& extern_boundaries() const;

    /** @brief Every recorded opaque value, in recording order. */
    [[nodiscard]] const std::vector<OpaqueValue>& opaque_values() const;

  private:
    std::vector<ExternBoundary> extern_boundaries_;
    std::vector<OpaqueValue> opaque_values_;
};

} // namespace curlee::verification
