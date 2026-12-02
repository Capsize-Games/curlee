// SPDX-License-Identifier: Apache-2.0
//
// Unit tests for the trust-manifest codec (issue #381): the
// bundle-proof encoding round-trips every field kind, and malformed
// proofs fail closed (decode returns nullopt).
#include <curlee/cli/trust_manifest.h>
#include <curlee/verification/checker.h>
#include <cstdlib>
#include <iostream>
#include <string>

namespace cli = curlee::cli;
namespace verification = curlee::verification;

[[noreturn]] static void fail(const std::string& msg)
{
    std::cerr << "FAIL: " << msg << "\n";
    std::exit(1);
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

static curlee::source::Span span(std::size_t start, std::size_t end)
{
    return curlee::source::Span{.start = start, .end = end};
}

static bool same_spans(const std::vector<curlee::source::Span>& lhs,
                       const std::vector<curlee::source::Span>& rhs)
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i)
    {
        if (lhs[i].start != rhs[i].start || lhs[i].end != rhs[i].end)
        {
            return false;
        }
    }
    return true;
}

static cli::TrustManifest full_manifest()
{
    cli::TrustManifest manifest;
    manifest.externs.push_back(verification::ExternBoundary{
        .kind = "fn", .function = "boot_setup", .span = span(10, 66),
        .has_contracts = true});
    manifest.externs.push_back(verification::ExternBoundary{
        .kind = "static", .function = "boot_ptr", .span = span(7, 32),
        .has_contracts = false});
    manifest.unproven_accesses.push_back(span(83, 92));
    manifest.narrowing_stores.push_back(
        verification::UnprovenNarrowingStore{.span = span(100, 109)});
    manifest.overflow_mode = verification::StrictOverflowMode::Warn;
    manifest.overflow_reliance.push_back(span(40, 45));
    manifest.opaque_values.push_back(verification::OpaqueValue{
        .span = span(0, 24), .kind = "global", .name = "counter"});
    manifest.opaque_values.push_back(verification::OpaqueValue{
        .span = span(120, 147), .kind = "addr-of", .name = "addr"});
    return manifest;
}

static void check_round_trip(const cli::TrustManifest& manifest)
{
    const std::string proof = cli::encode_trust_proof(manifest);
    const auto decoded = cli::decode_trust_proof(proof);
    if (!decoded.has_value())
    {
        fail("expected proof to decode: " + proof);
    }
    if (decoded->externs.size() != manifest.externs.size() ||
        !same_spans(decoded->unproven_accesses, manifest.unproven_accesses) ||
        decoded->overflow_mode != manifest.overflow_mode ||
        !same_spans(decoded->overflow_reliance, manifest.overflow_reliance) ||
        decoded->opaque_values.size() != manifest.opaque_values.size() ||
        decoded->narrowing_stores.size() != manifest.narrowing_stores.size())
    {
        fail("round-trip changed the manifest: " + proof);
    }
    for (std::size_t i = 0; i < manifest.externs.size(); ++i)
    {
        const auto& want = manifest.externs[i];
        const auto& got = decoded->externs[i];
        if (got.kind != want.kind || got.function != want.function ||
            got.span.start != want.span.start ||
            got.span.end != want.span.end ||
            got.has_contracts != want.has_contracts)
        {
            fail("round-trip changed an extern boundary: " + proof);
        }
    }
    for (std::size_t i = 0; i < manifest.opaque_values.size(); ++i)
    {
        const auto& want = manifest.opaque_values[i];
        const auto& got = decoded->opaque_values[i];
        if (got.kind != want.kind || got.name != want.name ||
            got.span.start != want.span.start ||
            got.span.end != want.span.end)
        {
            fail("round-trip changed an opaque value: " + proof);
        }
    }
    for (std::size_t i = 0; i < manifest.narrowing_stores.size(); ++i)
    {
        if (decoded->narrowing_stores[i].span.start !=
                manifest.narrowing_stores[i].span.start ||
            decoded->narrowing_stores[i].span.end !=
                manifest.narrowing_stores[i].span.end)
        {
            fail("round-trip changed a narrowing span: " + proof);
        }
    }
}

static void expect_malformed(const std::string& proof)
{
    if (cli::decode_trust_proof(proof).has_value())
    {
        fail("expected malformed proof to fail closed: " + proof);
    }
}

int main()
{
    // Empty manifest: encodes, decodes, reports empty, denies nothing.
    {
        const cli::TrustManifest manifest;
        if (!manifest.empty() || manifest.has_unproven())
        {
            fail("expected a fresh manifest to be empty");
        }
        check_round_trip(manifest);
        const auto decoded =
            cli::decode_trust_proof(cli::encode_trust_proof(manifest));
        if (!decoded.has_value() || !decoded->empty() ||
            decoded->has_unproven())
        {
            fail("expected the empty proof to decode empty");
        }
    }

    // Full manifest round-trips every field kind.
    {
        const cli::TrustManifest manifest = full_manifest();
        if (manifest.empty() || !manifest.has_unproven())
        {
            fail("expected the full manifest to be non-empty");
        }
        check_round_trip(manifest);

        const std::string text =
            cli::format_trust_manifest(manifest);
        expect_contains(text, "curlee trust manifest:", "format");
        expect_contains(text, "extern fn boot_setup @10-66", "format");
        expect_contains(text, "carries assumed contracts", "format");
        expect_contains(text, "extern static boot_ptr @7-32", "format");
        expect_contains(text, "unproven-access @83-92", "format");
        expect_contains(text, "unproven-narrowing-store @100-109", "format");
        expect_contains(text, "overflow mode=warn reliance=1", "format");
        expect_contains(text, "overflow-reliance @40-45", "format");
        expect_contains(text, "opaque global counter @0-24", "format");
        expect_contains(text, "opaque addr-of addr @120-147", "format");
    }

    // Overflow error mode round-trips; the mode line renders.
    {
        cli::TrustManifest manifest;
        manifest.overflow_mode = verification::StrictOverflowMode::Error;
        manifest.overflow_reliance.push_back(span(1, 2));
        check_round_trip(manifest);
        expect_contains(cli::format_trust_manifest(manifest),
                        "overflow mode=error reliance=1", "format");
        const auto decoded = cli::decode_trust_proof(
            cli::encode_trust_proof(manifest));
        if (!decoded.has_value() ||
            decoded->overflow_mode !=
                verification::StrictOverflowMode::Error)
        {
            fail("expected the error mode to round-trip");
        }
    }

    // Helpers render every mode and span shape.
    {
        if (cli::span_text(span(3, 17)) != "3-17")
        {
            fail("expected span_text to render start-end");
        }
        using verification::StrictOverflowMode;
        if (cli::overflow_mode_text(StrictOverflowMode::Off) != "off" ||
            cli::overflow_mode_text(StrictOverflowMode::Warn) != "warn" ||
            cli::overflow_mode_text(StrictOverflowMode::Error) != "error")
        {
            fail("expected all overflow modes to render");
        }
    }

    // Malformed proofs fail closed.
    expect_malformed("");
    expect_malformed("garbage");
    expect_malformed("trust/v2;extern=;");
    expect_malformed("trust/v1");
    expect_malformed("trust/v1x=y;");
    expect_malformed("trust/v1;extern=");
    expect_malformed("trust/v1;=x;");
    expect_malformed("trust/v1;nope=1;");
    expect_malformed("trust/v1;overflow=bogus;");
    expect_malformed("trust/v1;overflow=;");
    expect_malformed("trust/v1;access=83;");
    expect_malformed("trust/v1;access=-92;");
    expect_malformed("trust/v1;access=83-;");
    expect_malformed("trust/v1;access=x-y;");
    expect_malformed("trust/v1;access=83-92-100;");
    expect_malformed("trust/v1;access=83-92,;");
    expect_malformed("trust/v1;access=83-92,,100-109;");
    expect_malformed("trust/v1;narrow=1-2,;");
    expect_malformed("trust/v1;reliance=7;");
    expect_malformed("trust/v1;extern=,;");
    expect_malformed("trust/v1;extern=fn:boot@1-2,;");
    expect_malformed("trust/v1;extern=fn@1-2;");
    expect_malformed("trust/v1;extern=:boot@1-2;");
    expect_malformed("trust/v1;extern=fn:@1-2;");
    expect_malformed("trust/v1;extern=fn:boot@x-y;");
    expect_malformed("trust/v1;opaque=global:c@1-2!;");
    expect_malformed("trust/v1;opaque=global@c;");
    expect_malformed("trust/v1;opaque=global:;");
    expect_malformed("trust/v1;access=83-92");
    expect_malformed("trust/v1;access=83-92;trailing");

    // A multi-item span list decodes to every span.
    {
        const auto decoded =
            cli::decode_trust_proof("trust/v1;access=1-2,3-4;");
        if (!decoded.has_value() || decoded->unproven_accesses.size() != 2 ||
            decoded->unproven_accesses[0].start != 1 ||
            decoded->unproven_accesses[1].end != 4)
        {
            fail("expected a multi-span access list to decode");
        }
    }

    // Well-formed proofs with empty item lists decode to empty manifests.
    for (const char* proof : {"trust/v1;", "trust/v1;extern=;access=;",
                              "trust/v1;opaque=;"})
    {
        const auto decoded = cli::decode_trust_proof(proof);
        if (!decoded.has_value())
        {
            fail(std::string("expected proof to decode: ") + proof);
        }
    }

    return 0;
}
