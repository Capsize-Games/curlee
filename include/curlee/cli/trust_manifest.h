// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/source/span.h>
#include <curlee/verification/checker.h>
#include <optional>
#include <string>
#include <vector>

/**
 * @file trust_manifest.h
 * @brief Trust manifest (issue #381): assumed/unproven verification items.
 *
 * Pure data + codec with no CLI or diagnostic dependencies, so the
 * encoding is unit-testable in isolation. `check`/`run`/`build` print
 * the rendered manifest to stdout when non-empty; `bundle build`
 * embeds the encoded proof in the bundle manifest so `run --bundle
 * --deny-unproven` can enforce it without source.
 */

namespace curlee::cli
{

/** @brief The assumed/unproven items verification surfaced for one program. */
struct TrustManifest
{
    std::vector<curlee::verification::ExternBoundary> externs;
    std::vector<curlee::source::Span> unproven_accesses;
    std::vector<curlee::verification::UnprovenNarrowingStore> narrowing_stores;
    curlee::verification::StrictOverflowMode overflow_mode =
        curlee::verification::StrictOverflowMode::Off;
    std::vector<curlee::source::Span> overflow_reliance;
    std::vector<curlee::verification::OpaqueValue> opaque_values;

    [[nodiscard]] bool empty() const
    {
        return externs.empty() && unproven_accesses.empty() &&
               narrowing_stores.empty() && overflow_reliance.empty() &&
               opaque_values.empty();
    }

    // Unproven soundness gaps: array accesses and narrowing stores the
    // verifier could not prove for every loop iteration.
    // `--deny-unproven` fails on a non-empty list; `build` otherwise
    // guards each site at runtime.
    [[nodiscard]] bool has_unproven() const
    {
        return !unproven_accesses.empty() || !narrowing_stores.empty();
    }
};

[[nodiscard]] std::string span_text(const curlee::source::Span& span);

[[nodiscard]] std::string overflow_mode_text(
    curlee::verification::StrictOverflowMode mode);

// Render the manifest as human-readable `curlee trust manifest:` lines.
// Purely informational: diagnostics (and any gate failure) still go to
// stderr with file context.
[[nodiscard]] std::string format_trust_manifest(const TrustManifest& manifest);

// Single-line bundle-proof encoding of a TrustManifest (see the .cpp
// for the format). This is integrity material, not a secret: the
// bundle manifest hash detects any tampering, including an edit that
// claims fewer unproven items than the bundled bytecode was built with.
[[nodiscard]] std::string encode_trust_proof(const TrustManifest& manifest);

// Decode a bundle proof back into a manifest. Returns nullopt when the
// proof is missing, has the wrong prefix, or is malformed: callers fail
// closed (a bundle that hides or garbles its trust metadata cannot
// pass `--deny-unproven`).
[[nodiscard]] std::optional<TrustManifest> decode_trust_proof(
    const std::string& proof);

[[nodiscard]] TrustManifest make_trust_manifest(
    const std::vector<curlee::verification::ExternBoundary>& externs,
    const std::vector<curlee::source::Span>& unproven_accesses,
    const std::vector<curlee::verification::UnprovenNarrowingStore>&
        narrowing_stores,
    curlee::verification::StrictOverflowMode overflow_mode,
    const std::vector<curlee::source::Span>& overflow_reliance,
    const std::vector<curlee::verification::OpaqueValue>& opaque_values);

void store_trust_manifest(
    TrustManifest* out_trust,
    const std::vector<curlee::verification::ExternBoundary>& externs,
    const std::vector<curlee::source::Span>& unproven_accesses,
    const std::vector<curlee::verification::UnprovenNarrowingStore>&
        narrowing_stores,
    curlee::verification::StrictOverflowMode overflow_mode,
    const std::vector<curlee::source::Span>& overflow_reliance,
    const std::vector<curlee::verification::OpaqueValue>& opaque_values);

} // namespace curlee::cli
