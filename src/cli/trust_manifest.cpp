// SPDX-License-Identifier: Apache-2.0
#include <curlee/cli/trust_manifest.h>

#include <charconv>
#include <cstdint>
#include <sstream>
#include <system_error>

namespace curlee::cli
{

std::string span_text(const curlee::source::Span& span)
{
    return std::to_string(span.start) + "-" + std::to_string(span.end);
}

std::string overflow_mode_text(
    curlee::verification::StrictOverflowMode mode)
{
    using curlee::verification::StrictOverflowMode;
    // If-chain (not switch): every arm below is covered by tests, so no
    // exclusion marker is needed for the fallthrough default.
    if (mode == StrictOverflowMode::Warn)
    {
        return "warn";
    }
    if (mode == StrictOverflowMode::Error)
    {
        return "error";
    }
    return "off";
}

std::string format_trust_manifest(const TrustManifest& manifest)
{
    std::ostringstream out;
    out << "curlee trust manifest:\n";
    for (const auto& boundary : manifest.externs)
    {
        out << "extern " << boundary.kind << " " << boundary.function
            << " @" << span_text(boundary.span)
            << ": contract assumed, not verified";
        if (boundary.has_contracts)
        {
            out << " (carries assumed contracts)";
        }
        out << "\n";
    }
    for (const auto& span : manifest.unproven_accesses)
    {
        out << "unproven-access @" << span_text(span)
            << ": array index not proven in bounds for every loop "
               "iteration\n";
    }
    for (const auto& store : manifest.narrowing_stores)
    {
        out << "unproven-narrowing-store @" << span_text(store.span)
            << ": value not proven in range for every loop iteration\n";
    }
    if (manifest.overflow_mode !=
        curlee::verification::StrictOverflowMode::Off)
    {
        out << "overflow mode=" << overflow_mode_text(manifest.overflow_mode)
            << " reliance=" << manifest.overflow_reliance.size() << "\n";
    }
    for (const auto& span : manifest.overflow_reliance)
    {
        out << "overflow-reliance @" << span_text(span)
            << ": possible integer overflow relies on unbounded "
               "arithmetic\n";
    }
    for (const auto& opaque : manifest.opaque_values)
    {
        out << "opaque " << opaque.kind << " " << opaque.name << " @"
            << span_text(opaque.span) << ": value is uninterpreted\n";
    }
    return out.str();
}

namespace trust_proof
{

// Single-line bundle-proof encoding of a TrustManifest. Format:
//   trust/v1;extern=KIND:NAME@START-END[!],...;access=START-END,...;
//   narrow=START-END,...;overflow=MODE;reliance=START-END,...;
//   opaque=KIND:NAME@START-END,...
// Empty lists encode as empty fields. Names come from verified source
// identifiers (never containing `;`, `,`, `:`, `@` or `!`), and spans
// are decimal offsets, so the encoding is unambiguous. A trailing `!`
// on an extern item records `has_contracts`.
constexpr std::string_view kPrefix = "trust/v1";

void append_spans(std::string& out, const char* key,
                  const std::vector<curlee::source::Span>& spans)
{
    out += key;
    out += "=";
    for (std::size_t i = 0; i < spans.size(); ++i)
    {
        if (i > 0)
        {
            out.push_back(',');
        }
        out += std::to_string(spans[i].start);
        out.push_back('-');
        out += std::to_string(spans[i].end);
    }
    out.push_back(';');
}

std::optional<curlee::source::Span> parse_span(std::string_view text)
{
    const auto dash = text.find('-');
    if (dash == std::string_view::npos || dash == 0 ||
        dash + 1 >= text.size())
    {
        return std::nullopt;
    }
    std::uint64_t start = 0;
    std::uint64_t end = 0;
    const auto start_text = text.substr(0, dash);
    const auto end_text = text.substr(dash + 1);
    const auto start_end = start_text.data() + start_text.size();
    const auto end_end = end_text.data() + end_text.size();
    const auto start_rc =
        std::from_chars(start_text.data(), start_end, start);
    const auto end_rc = std::from_chars(end_text.data(), end_end, end);
    if (start_rc.ec != std::errc{} || start_rc.ptr != start_end ||
        end_rc.ec != std::errc{} || end_rc.ptr != end_end)
    {
        return std::nullopt;
    }
    return curlee::source::Span{.start = static_cast<std::size_t>(start),
                                .end = static_cast<std::size_t>(end)};
}

bool parse_span_list(std::string_view text,
                     std::vector<curlee::source::Span>& spans)
{
    spans.clear();
    if (text.empty())
    {
        return true;
    }
    // The loop always returns (a non-empty item either ends the list or
    // advances past its comma), so no exclusion marker is needed after
    // it: `for (;;)` documents the intentional infinite loop.
    std::size_t pos = 0;
    for (;;)
    {
        const auto comma = text.find(',', pos);
        const auto item = (comma == std::string_view::npos)
                              ? text.substr(pos)
                              : text.substr(pos, comma - pos);
        if (item.empty())
        {
            return false;
        }
        const auto span = parse_span(item);
        if (!span.has_value())
        {
            return false;
        }
        spans.push_back(*span);
        if (comma == std::string_view::npos)
        {
            return true;
        }
        pos = comma + 1;
    }
}

void push_named_item(TrustManifest& manifest, bool is_extern,
                     std::string kind, std::string name,
                     curlee::source::Span span, bool bang)
{
    if (is_extern)
    {
        manifest.externs.emplace_back();
        auto& e = manifest.externs.back();
        e.kind = std::move(kind);
        e.function = std::move(name);
        e.span = span;
        e.has_contracts = bang;
        return;
    }
    manifest.opaque_values.emplace_back();
    auto& o = manifest.opaque_values.back();
    o.span = span;
    o.kind = std::move(kind);
    o.name = std::move(name);
}

} // namespace trust_proof

std::string encode_trust_proof(const TrustManifest& manifest)
{
    using namespace trust_proof;
    std::string out(kPrefix);
    out.push_back(';');
    out += "extern=";
    for (std::size_t i = 0; i < manifest.externs.size(); ++i)
    {
        if (i > 0)
        {
            out.push_back(',');
        }
        const auto& boundary = manifest.externs[i];
        out += boundary.kind;
        out.push_back(':');
        out += boundary.function;
        out.push_back('@');
        out += std::to_string(boundary.span.start);
        out.push_back('-');
        out += std::to_string(boundary.span.end);
        if (boundary.has_contracts)
        {
            out.push_back('!');
        }
    }
    out.push_back(';');
    append_spans(out, "access", manifest.unproven_accesses);
    out += "narrow=";
    for (std::size_t i = 0; i < manifest.narrowing_stores.size(); ++i)
    {
        if (i > 0)
        {
            out.push_back(',');
        }
        out += std::to_string(manifest.narrowing_stores[i].span.start);
        out.push_back('-');
        out += std::to_string(manifest.narrowing_stores[i].span.end);
    }
    out.push_back(';');
    out += "overflow=";
    out += overflow_mode_text(manifest.overflow_mode);
    out.push_back(';');
    append_spans(out, "reliance", manifest.overflow_reliance);
    out += "opaque=";
    for (std::size_t i = 0; i < manifest.opaque_values.size(); ++i)
    {
        if (i > 0)
        {
            out.push_back(',');
        }
        const auto& opaque = manifest.opaque_values[i];
        out += opaque.kind;
        out.push_back(':');
        out += opaque.name;
        out.push_back('@');
        out += std::to_string(opaque.span.start);
        out.push_back('-');
        out += std::to_string(opaque.span.end);
    }
    out.push_back(';');
    return out;
}

std::optional<TrustManifest> decode_trust_proof(const std::string& proof)
{
    using namespace trust_proof;
    const std::string_view text(proof);
    if (!text.starts_with(kPrefix))
    {
        return std::nullopt;
    }
    TrustManifest manifest;
    // A named item is `KIND:NAME@START-END` with an optional
    // trailing `!` (extern `has_contracts`). Returns false for any
    // other shape so a forged proof is rejected, not misread.
    const auto parse_named_item =
        [](std::string_view item, bool allow_bang, std::string& kind,
           std::string& name, curlee::source::Span& span,
           bool& bang) -> bool
    {
        const auto colon = item.find(':');
        const auto at = item.find('@');
        if (colon == std::string_view::npos ||
            at == std::string_view::npos || colon == 0 || at <= colon + 1)
        {
            return false;
        }
        std::string_view span_text = item.substr(at + 1);
        bang = false;
        if (!span_text.empty() && span_text.back() == '!')
        {
            if (!allow_bang)
            {
                return false;
            }
            bang = true;
            span_text.remove_suffix(1);
        }
        const auto parsed = parse_span(span_text);
        if (!parsed.has_value())
        {
            return false;
        }
        kind = std::string(item.substr(0, colon));
        name = std::string(item.substr(colon + 1, at - (colon + 1)));
        span = *parsed;
        return true;
    };
    // Fields are `;key=value` pairs after the prefix: the encoder emits
    // exactly one `;` between fields, which each iteration consumes as
    // the previous value's terminator.
    std::size_t pos = kPrefix.size();
    if (pos >= text.size() || text[pos] != ';')
    {
        return std::nullopt;
    }
    ++pos;
    while (pos < text.size())
    {
        const auto eq = text.find('=', pos);
        if (eq == std::string_view::npos)
        {
            return std::nullopt;
        }
        const auto key = text.substr(pos, eq - pos);
        const auto semi = text.find(';', eq + 1);
        if (semi == std::string_view::npos)
        {
            return std::nullopt;
        }
        const auto value = text.substr(eq + 1, semi - (eq + 1));
        pos = semi + 1;
        if (key == "extern" || key == "opaque")
        {
            if (value.empty())
            {
                continue;
            }
            std::size_t item_pos = 0;
            for (;;)
            {
                const auto comma = value.find(',', item_pos);
                const auto item =
                    (comma == std::string_view::npos)
                        ? value.substr(item_pos)
                        : value.substr(item_pos, comma - item_pos);
                std::string kind;
                std::string name;
                curlee::source::Span span{};
                bool bang = false;
                if (item.empty() ||
                    !parse_named_item(item, /*allow_bang=*/key == "extern",
                                      kind, name, span, bang))
                {
                    return std::nullopt;
                }
                push_named_item(manifest, key == "extern", std::move(kind),
                                std::move(name), span, bang);
                if (comma == std::string_view::npos)
                {
                    break;
                }
                item_pos = comma + 1;
            }
            continue;
        }
        if (key == "narrow")
        {
            // Narrowing stores gate denial: parse spans exactly.
            std::vector<curlee::source::Span> spans;
            if (!parse_span_list(value, spans))
            {
                return std::nullopt;
            }
            for (const auto& span : spans)
            {
                manifest.narrowing_stores.push_back(
                    curlee::verification::UnprovenNarrowingStore{
                        .span = span});
            }
            continue;
        }
        if (key == "access")
        {
            if (!parse_span_list(value, manifest.unproven_accesses))
            {
                return std::nullopt;
            }
            continue;
        }
        if (key == "overflow")
        {
            if (value == "off")
            {
                manifest.overflow_mode =
                    curlee::verification::StrictOverflowMode::Off;
            }
            else if (value == "warn")
            {
                manifest.overflow_mode =
                    curlee::verification::StrictOverflowMode::Warn;
            }
            else if (value == "error")
            {
                manifest.overflow_mode =
                    curlee::verification::StrictOverflowMode::Error;
            }
            else
            {
                return std::nullopt;
            }
            continue;
        }
        if (key == "reliance")
        {
            if (!parse_span_list(value, manifest.overflow_reliance))
            {
                return std::nullopt;
            }
            continue;
        }
        return std::nullopt;
    }
    return manifest;
}

TrustManifest make_trust_manifest(
    const std::vector<curlee::verification::ExternBoundary>& externs,
    const std::vector<curlee::source::Span>& unproven_accesses,
    const std::vector<curlee::verification::UnprovenNarrowingStore>&
        narrowing_stores,
    curlee::verification::StrictOverflowMode overflow_mode,
    const std::vector<curlee::source::Span>& overflow_reliance,
    const std::vector<curlee::verification::OpaqueValue>& opaque_values)
{
    TrustManifest m;
    m.externs = externs;
    m.unproven_accesses = unproven_accesses;
    m.narrowing_stores = narrowing_stores;
    m.overflow_mode = overflow_mode;
    m.overflow_reliance = overflow_reliance;
    m.opaque_values = opaque_values;
    return m;
}

void store_trust_manifest(
    TrustManifest* out_trust,
    const std::vector<curlee::verification::ExternBoundary>& externs,
    const std::vector<curlee::source::Span>& unproven_accesses,
    const std::vector<curlee::verification::UnprovenNarrowingStore>&
        narrowing_stores,
    curlee::verification::StrictOverflowMode overflow_mode,
    const std::vector<curlee::source::Span>& overflow_reliance,
    const std::vector<curlee::verification::OpaqueValue>& opaque_values)
{
    if (out_trust != nullptr)
    {
        *out_trust = make_trust_manifest(externs, unproven_accesses,
                                         narrowing_stores, overflow_mode,
                                         overflow_reliance, opaque_values);
    }
}

} // namespace curlee::cli
