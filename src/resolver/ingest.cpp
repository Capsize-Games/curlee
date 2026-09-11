// SPDX-License-Identifier: MIT
#include <cstdint>
#include <curlee/interop/npy_reader.h>
#include <curlee/resolver/ingest.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace curlee::resolver
{
namespace
{

namespace fs = std::filesystem;

// Documented MVP ceilings (spec §3.3), stated in elements AND bytes:
// the element cap protects the pipeline, and the byte cap is the binding one
// for the widest accepted dtype (65536 x 8 bytes == 512 KiB).
constexpr std::uint64_t kElementCap = 65536;
constexpr std::uint64_t kByteCap = 512 * 1024; // 524288

// The existing `Int` -> `U64` construction gate (issue #277) admits only
// `0 <= value < 2^32`; ingested `<u8` payloads are held to the same domain so
// the reader never imports data the rest of the pipeline would reject.
constexpr std::uint64_t kU64ConstructionLimit = 4294967296ULL; // 2^32
// The VM stores array elements as `int64_t`, so a payload value >= 2^63 is not
// representable on the `curlee run` path.
constexpr std::uint64_t kInt64Limit = 9223372036854775808ULL; // 2^63

[[nodiscard]] std::optional<curlee::diag::Diagnostic> fail(curlee::source::Span span,
                                                           const std::string& message)
{
    curlee::diag::Diagnostic d;
    d.severity = curlee::diag::Severity::Error;
    d.message = message;
    d.span = span;
    return d;
}

// The accepted descriptor -> declared element kind mapping (spec §3.2). The
// kind must match *exactly*: a matched-width-but-wrong-kind blob is a hard
// error, never a silent widening.
[[nodiscard]] std::optional<interop::NpyKind> kind_for_element_name(std::string_view name)
{
    if (name == "U8")
    {
        return interop::NpyKind::U8;
    }
    if (name == "U16")
    {
        return interop::NpyKind::U16;
    }
    if (name == "U32")
    {
        return interop::NpyKind::U32;
    }
    if (name == "U64")
    {
        return interop::NpyKind::U64;
    }
    if (name == "Int")
    {
        return interop::NpyKind::I64;
    }
    return std::nullopt;
}

// The declared `N` as a decimal value. The parser folds `--define` build
// constants and keeps the source literal otherwise (underscores and all).
[[nodiscard]] std::optional<std::uint64_t> parse_declared_length(std::string_view lexeme)
{
    std::string digits;
    digits.reserve(lexeme.size());
    for (const char c : lexeme)
    {
        if (c != '_')
        {
            digits.push_back(c);
        }
    }
    if (digits.empty() || digits.size() > 19)
    {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    for (const char c : digits)
    {
        if (c < '0' || c > '9')
        {
            return std::nullopt;
        }
        value = value * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return value;
}

// A build-time path, resolved like import root #1: relative to the declaring
// source file's directory, with no network resolution and no environment
// expansion. Absolute paths, `..` segments, `~`, `$`, drive letters and
// backslashes are rejected outright. This is the LEXICAL half of the path
// rule; the canonical containment check below is the filesystem half (a
// symlink whose target escapes the declaring directory passes this check but
// is caught there).
[[nodiscard]] bool is_unsafe_path(const std::string& path)
{
    if (path.empty())
    {
        return true;
    }
    for (const char c : path)
    {
        if (c == '\\' || c == '~' || c == '$' || c == ':')
        {
            return true;
        }
    }
    const fs::path candidate(path);
    if (candidate.is_absolute())
    {
        return true;
    }
    for (const auto& part : candidate)
    {
        if (part == "..")
        {
            return true;
        }
    }
    return false;
}

// Any byte the platform could reinterpret when the path reaches `open(2)`:
// NUL truncates the string (so `"inside\0.npy"` would read a DIFFERENT file
// with no diagnostic), and other C0/DEL control bytes are never legitimate in
// a build-time path. Rejected before any filesystem call touches the string.
[[nodiscard]] bool has_control_char(std::string_view path)
{
    for (const char c : path)
    {
        const unsigned char b = static_cast<unsigned char>(c);
        if (b < 0x20 || b == 0x7F)
        {
            return true;
        }
    }
    return false;
}

// True when canonical path `child` is `parent` or lies beneath it, comparing
// components (so `/a/bc` is not treated as inside `/a/b`). Both paths must
// already be canonical/absolute.
[[nodiscard]] bool path_within(const fs::path& child, const fs::path& parent)
{
    auto c = child.begin();
    auto p = parent.begin();
    for (; p != parent.end(); ++p, ++c)
    {
        if (c == child.end() || *c != *p)
        {
            return false;
        }
    }
    return true;
}

// The declared type as it appears in diagnostics, e.g. `[U8; 65536]`.
[[nodiscard]] std::string declared_display(const parser::TypeName& type, std::uint64_t length)
{
    return "[" + std::string(type.name) + "; " + std::to_string(length) + "]";
}

// Shared value-domain rule for `[U64; N]` (spec §3.2). The 64-bit-signed check
// comes first so the most extreme payloads report the VM-representability
// reason rather than the (equally violated) construction gate.
[[nodiscard]] std::optional<curlee::diag::Diagnostic>
check_u64_domain(const std::vector<std::uint64_t>& values, const std::string& path,
                 const std::string& display, curlee::source::Span span)
{
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (values[i] >= kInt64Limit)
        {
            return fail(span, "ingest element " + std::to_string(i) + " of '" + path +
                                  "' exceeds the VM's 64-bit signed range for " + display +
                                  " (value >= 2^63)");
        }
        if (values[i] >= kU64ConstructionLimit)
        {
            return fail(span, "ingest element " + std::to_string(i) + " of '" + path +
                                  "' is out of range for " + display +
                                  ": U64 out of range: Int -> U64 widening requires 0 <= value < "
                                  "2^32 (4294967296)");
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<curlee::diag::Diagnostic> ingest_one(parser::StaticVarDecl& decl,
                                                                 const fs::path& source_dir)
{
    auto* arr = std::get_if<parser::ArrayLiteralExpr>(&decl.value.node);
    if (arr == nullptr || !arr->is_ingest)
    {
        return std::nullopt;
    }
    const curlee::source::Span span = decl.value.span;

    // Defense in depth: the parser only produces this node for a module-level
    // `static` array, so these are unreachable in practice.
    if (!decl.type.is_array() || !decl.type.array_len.has_value())
    {
        return fail(span, "ingest is only allowed as a module-level static array initializer");
    }
    if (is_unsafe_path(arr->ingest_path))
    {
        return fail(span, "ingest path must be relative and must not contain '..'");
    }
    // A NUL (or any other control byte) in the literal must never reach
    // `open(2)`: a NUL silently truncates the string, so a DIFFERENT file
    // would be read with no diagnostic.
    if (has_control_char(arr->ingest_path))
    {
        return fail(span, "ingest path must not contain control characters");
    }
    const auto length = parse_declared_length(*decl.type.array_len);
    if (!length.has_value())
    {
        return fail(span, "ingest: invalid declared array length '" + *decl.type.array_len + "'");
    }

    // Filesystem half of the path rule: canonicalise the resolved path and
    // require it to stay inside the declaring source file's canonical
    // directory. The lexical `..`/absolute checks above are not enough — a
    // symlink whose TARGET escapes the directory (or an absolute symlink)
    // passes them. A legitimate symlink whose target stays in the directory is
    // still accepted.
    std::error_code ec;
    const fs::path source_canon = fs::weakly_canonical(source_dir, ec);
    if (ec)
    {
        return fail(span, "ingest: cannot resolve the declaring directory for '" +
                              arr->ingest_path + "'");
    }
    const fs::path resolved_canon = fs::weakly_canonical(source_dir / arr->ingest_path, ec);
    if (ec)
    {
        return fail(span, "ingest: cannot resolve '" + arr->ingest_path + "'");
    }
    if (!path_within(resolved_canon, source_canon))
    {
        return fail(span, "ingest path resolves outside the declaring directory: '" +
                              arr->ingest_path + "'");
    }
    // Reject a directory / FIFO / device BEFORE reading: `std::ifstream` opens
    // a directory successfully on Linux and the `istreambuf_iterator` read
    // then throws `std::ios_base::failure`, which used to terminate the
    // process (SIGABRT).
    const fs::file_status status = fs::status(resolved_canon, ec);
    if (!ec && !fs::is_regular_file(status))
    {
        return fail(span, "ingest: cannot open '" + arr->ingest_path + "' (not a regular file)");
    }

    std::vector<std::uint8_t> bytes;
    {
        std::ifstream in(resolved_canon, std::ios::binary);
        if (!in)
        {
            return fail(span, "ingest: cannot open '" + arr->ingest_path + "'");
        }
        try
        {
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        catch (const std::exception&)
        {
            // Defense in depth: the regular-file check above should make this
            // unreachable, but no ingest input may ever abort the process.
            return fail(span, "ingest: cannot read '" + arr->ingest_path + "'");
        }
        if (in.bad())
        {
            return fail(span, "ingest: cannot read '" + arr->ingest_path + "'");
        }
    }

    const auto header = interop::parse_npy_header(bytes);
    if (!header.has_value())
    {
        return fail(span, header.error());
    }
    const std::string display = declared_display(decl.type, *length);

    const auto declared_kind = kind_for_element_name(decl.type.name);
    if (!declared_kind.has_value() || *declared_kind != header->kind)
    {
        return fail(span, "ingest element type mismatch: blob is '" + header->descr +
                              "', declared " + display);
    }
    if (header->element_count != *length)
    {
        return fail(span, "ingest shape mismatch: blob has " +
                              std::to_string(header->element_count) + " elements, declared " +
                              display);
    }
    if (header->payload_bytes > kByteCap)
    {
        return fail(span, "ingest oversized: " + std::to_string(header->payload_bytes) +
                              " payload bytes exceeds the 524288-byte (512 KiB) limit");
    }
    if (header->element_count > kElementCap)
    {
        return fail(span, "ingest oversized: " + std::to_string(header->element_count) +
                              " elements exceeds the 65536-element limit");
    }
    // Length exactness last: the ceilings above are decidable from the header,
    // so an oversized blob reports the ceiling rather than a truncation, and a
    // truncated/over-long blob that is inside the ceilings reports its length.
    if (auto size_err = interop::verify_npy_payload_size(bytes, *header))
    {
        return fail(span, *size_err);
    }

    auto elements = interop::read_npy_elements(bytes, *header);
    if (!elements.has_value())
    {
        return fail(span, elements.error());
    }
    if (*declared_kind == interop::NpyKind::U64)
    {
        if (auto err = check_u64_domain(*elements, arr->ingest_path, display, span))
        {
            return err;
        }
    }

    arr->ingest_elements = std::move(*elements);
    arr->count_lexeme = std::to_string(*length);
    return std::nullopt;
}

} // namespace

std::optional<curlee::diag::Diagnostic> apply_ingest(parser::Program& program,
                                                     const curlee::source::SourceFile& source)
{
    const fs::path source_dir = fs::path(source.path).parent_path();
    for (auto& decl : program.statics)
    {
        if (auto err = ingest_one(decl, source_dir))
        {
            return err;
        }
    }
    return std::nullopt;
}

} // namespace curlee::resolver
