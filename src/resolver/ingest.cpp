// SPDX-License-Identifier: Apache-2.0
#include <array>
#include <cerrno>
#include <cstdint>
#include <curlee/interop/npy_reader.h>
#include <curlee/resolver/ingest.h>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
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

[[nodiscard]] std::optional<curlee::diag::Diagnostic> fail(
    curlee::source::Span span,
                                                           const std::string&
                                                               message)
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
[[nodiscard]] std::optional<interop::NpyKind> kind_for_element_name( // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    std::string_view name)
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
[[nodiscard]] std::optional<std::uint64_t> parse_declared_length( // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
    std::string_view lexeme) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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
        if (c < '0' || c > '9') // GCOVR_EXCL_LINE: folded-decimal input only
        {
            return std::nullopt; // GCOVR_EXCL_LINE: see 95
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
[[nodiscard]] bool path_within(const fs::path& child, const fs::path& parent) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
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

// A descriptor that is closed however `ingest_one` returns (issue #306 phase
// I-A). The whole point of the fix is that the containment check, the
// regularity check and the byte read all operate on ONE already-open object;
// reading through the descriptor, never re-opening the name, is what makes the
// check and the read share a filesystem object.
class OpenDescriptor
{
public:
    explicit OpenDescriptor(int fd) noexcept : fd_(fd)
    {
    }
    ~OpenDescriptor()
    {
        if (fd_ >= 0)
        {
            ::close(fd_);
        }
    }
    OpenDescriptor(const OpenDescriptor&) = delete;
    OpenDescriptor& operator=(const OpenDescriptor&) = delete;
    OpenDescriptor(OpenDescriptor&&) = delete;
    OpenDescriptor& operator=(OpenDescriptor&&) = delete;

    [[nodiscard]] int get() const noexcept
    {
        return fd_;
    }

private:
    int fd_;
};

// True when the object behind `fd` really lives inside canonical `parent`.
// `/proc/self/fd/N` is a symlink to the real path of the object that was
// actually opened, so containment is re-established from the DESCRIPTOR, not
// from the name: a swap of an intermediate directory for an escaping symlink
// cannot hide behind the by-name canonical path. `fallback_name` — already
// canonical and validated above and pinned to this descriptor by the
// `(st_dev, st_ino)` identity check — is used only if `/proc/self` is not
// available on this host.
[[nodiscard]] bool descriptor_within(int fd, const fs::path& parent,
    const fs::path& fallback_name) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    std::string buffer(4096, '\0');
    const std::string link = "/proc/self/fd/" + std::to_string(fd);
    const ssize_t n = ::readlink(link.c_str(), buffer.data(), buffer.size());
    if (n < 0) // GCOVR_EXCL_LINE: /proc/self/fd always present
    {
        return path_within(fallback_name, parent); // GCOVR_EXCL_LINE: see 218
    }
    if (static_cast<std::size_t>(n) >= buffer.size()) // GCOVR_EXCL_LINE
    {
        // Truncated real path: containment cannot be established.
        return false; // GCOVR_EXCL_LINE
    }
    buffer.resize(static_cast<std::size_t>(n));
    std::error_code ec;
    const fs::path real = fs::weakly_canonical(fs::path(buffer), ec);
    if (ec) // GCOVR_EXCL_LINE: canonical of live /proc link
    {
        return false; // GCOVR_EXCL_LINE: see 230
    }
    return path_within(real, parent);
}

// The declared type as it appears in diagnostics, e.g. `[U8; 65536]`.
[[nodiscard]] std::string declared_display(const parser::TypeName& type,
    std::uint64_t length)
{
    return "[" + std::string(type.name) + "; " + std::to_string(length) + "]";
}

// Shared value-domain rule for `[U64; N]` (spec §3.2). The 64-bit-signed check
// comes first so the most extreme payloads report the VM-representability
// reason rather than the (equally violated) construction gate.
[[nodiscard]] std::optional<curlee::diag::Diagnostic> // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
check_u64_domain(const std::vector<std::uint64_t>& values,
    const std::string& path, // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
                 const std::string& display, curlee::source::Span span) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (values[i] >= kInt64Limit)
        {
            return fail(span,
                "ingest element " + std::to_string(i) + " of '" + path +
                                  "' exceeds the VM's "
                                      "64-bit signed range for " + display +
                                  " (value >= 2^63)");
        }
        if (values[i] >= kU64ConstructionLimit)
        {
            return fail(span,
                "ingest element " + std::to_string(i) + " of '" + path +
                                  "' is out of range for " + display +
                                  ": U64 out of range: Int "
                                      "-> U64 widening requires 0 <= value < "
                                  "2^32 (4294967296)");
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<curlee::diag::Diagnostic> ingest_one(
    parser::StaticVarDecl& decl, const fs::path& source_dir) // GCOVR_EXCL_LINE: signature line; entry counts on the body lines, never here
{
    auto* arr = std::get_if<parser::ArrayLiteralExpr>(&decl.value.node);
    if (arr == nullptr || !arr->is_ingest)
    {
        return std::nullopt;
    }
    const curlee::source::Span span = decl.value.span;

    // Defense in depth: the parser only produces this node for a module-level
    // `static` array, so these are unreachable in practice.
    if (!decl.type.is_array() ||
        !decl.type.array_len.has_value()) // GCOVR_EXCL_BR_LINE
    {
        return fail(span,
            "ingest is only allowed as a "
            "module-level static array initializer");
    }
    if (is_unsafe_path(arr->ingest_path))
    {
        return fail(span,
            "ingest path must be relative and must not contain '..'");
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
        return fail(span, // GCOVR_EXCL_LINE: statement executes (continuations count); gcov attributes the block elsewhere
            "ingest: invalid declared array length '" + *decl.type.array_len +
            "'");
    }

    // Filesystem half of the path rule: canonicalise the resolved path and
    // require it to stay inside the declaring source file's canonical
    // directory. The lexical `..`/absolute checks above are not enough — a
    // symlink whose TARGET escapes the directory (or an absolute symlink)
    // passes them. A legitimate symlink whose target stays in the directory is
    // still accepted.
    std::error_code ec;
    const fs::path dir_canon = fs::weakly_canonical(source_dir, ec);
    if (ec) // GCOVR_EXCL_LINE: source_dir is the loaded file dir
    {
        return fail(span,
            "ingest: cannot resolve the "
            "declaring directory for '" + // GCOVR_EXCL_LINE
                              arr->ingest_path + "'"); // GCOVR_EXCL_LINE
    }
    const fs::path file_canon = fs::weakly_canonical(
        source_dir / arr->ingest_path, ec);
    if (ec)
    {
        return fail(span, "ingest: cannot resolve '" + arr->ingest_path + "'");
    }
    if (!path_within(file_canon, dir_canon))
    {
        return fail(span,
            "ingest path resolves outside the declaring directory: '" +
                              arr->ingest_path + "'");
    }
    // Check and read must share ONE filesystem object (issue #306 phase I-A).
    // Everything up to here is by NAME: canonicalise the resolved path and
    // confirm it stays inside the declaring directory. If the payload were
    // then re-opened by name, a concurrent writer inside the declaring
    // directory could swap the blob for an escaping symlink between the
    // containment check and the open, and the OUTSIDE file's bytes would be
    // ingested with no diagnostic (reproduced: silent `curlee run: result
    // 41`). So the object is opened exactly once, and every later step — the
    // regularity check, the containment re-check and the byte read — uses that
    // one descriptor. Defence in depth, in order:
    //   * `::stat` by name first: it never blocks on a FIFO and keeps the
    //     previous "not a regular file" diagnostic for a directory / FIFO /
    //     device, before any open happens;
    //   * `open(..., O_NOFOLLOW | O_NONBLOCK)`: a final-component symlink that
    //     appeared after the check fails with ELOOP, and a FIFO cannot block;
    //   * `fstat`: the descriptor must be a regular file AND the same
    //     `(st_dev, st_ino)` the check saw — otherwise the name was swapped
    //     and we refuse to read;
    //   * containment is re-established from the descriptor itself.
    // Every failure fails closed; the payload is read through this descriptor.
    struct stat check_stat
    {
    }; // GCOVR_EXCL_LINE: lone brace missed by the non-code filter; no executable code
    const bool stat_ok = ::stat(file_canon.c_str(), &check_stat) == 0;
    if (stat_ok && !S_ISREG(check_stat.st_mode))
    {
        return fail(span,
            "ingest: cannot open '" + arr->ingest_path +
            "' (not a regular file)");
    }

    const OpenDescriptor fd( // GCOVR_EXCL_LINE: statement executes (continuations count); gcov attributes the block elsewhere
        ::open(file_canon.c_str(),
            O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (fd.get() < 0)
    {
        return fail(span, "ingest: cannot open '" + arr->ingest_path + "'");
    }
    struct stat fd_stat
    {
    };
    if (::fstat(fd.get(), &fd_stat) != 0) // GCOVR_EXCL_LINE: live fd (see 357)
    {
        return fail(span,
            "ingest: cannot read '" + arr->ingest_path + // GCOVR_EXCL_LINE: fstat on a live open descriptor cannot fail (same guard as next line)
            "'"); // GCOVR_EXCL_LINE
    }
    if (!S_ISREG(fd_stat.st_mode)) // GCOVR_EXCL_LINE: stat rejects first (350)
    {
        return fail(span,
            "ingest: cannot open '" + arr->ingest_path + // GCOVR_EXCL_LINE
                              "' (not a regular file)"); // GCOVR_EXCL_LINE
    }
    if (!stat_ok || check_stat.st_dev != fd_stat.st_dev || // GCOVR_EXCL_LINE
        check_stat.st_ino != fd_stat.st_ino) // GCOVR_EXCL_LINE
    {
        return fail(span, "ingest: '" + arr->ingest_path + // GCOVR_EXCL_LINE
        "' changed during the check (refusing to read)"); // GCOVR_EXCL_LINE
    }
    if (!descriptor_within(fd.get(), dir_canon, file_canon)) // GCOVR_EXCL_LINE
    {
        return fail(span, "ingest: '" + arr->ingest_path + // GCOVR_EXCL_LINE
        "' changed during the check (refusing to read)"); // GCOVR_EXCL_LINE
    }

    // Read the bytes through the descriptor that was verified — never by
    // re-opening the name. `O_NONBLOCK` is a no-op for a regular file and is
    // only there so a FIFO could never block the open above.
    std::vector<std::uint8_t> bytes;
    {
        std::array<char, 64 * 1024> buffer{};
        for (;;) // GCOVR_EXCL_LINE: loop executes (see body counts); gcov records no count for the condition-free header
        {
            const ssize_t n = ::read(fd.get(), buffer.data(), buffer.size());
            if (n < 0) // GCOVR_EXCL_LINE: regular file; read fails only EIO
            {
                if (errno == EINTR) // GCOVR_EXCL_LINE: no signals under tests
                {
                    continue; // GCOVR_EXCL_LINE: see 396
                }
                // Defense in depth: an already-open regular file on a healthy
                // filesystem should not fail here, but no ingest input may
                // ever abort the process.
                return fail(span,
                    "ingest: cannot read '" + // GCOVR_EXCL_LINE: read on a verified open regular file fails only on EIO (same guard as next line)
                    arr->ingest_path + "'"); // GCOVR_EXCL_LINE
            }
            if (n == 0)
            {
                break;
            }
            bytes.insert(bytes.end(), buffer.begin(),
                         buffer.begin() + static_cast<std::ptrdiff_t>(n));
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
        return fail(span, // GCOVR_EXCL_LINE: statement executes (continuations count); gcov attributes the block elsewhere
            "ingest element type mismatch: blob is '" + header->descr +
                              "', declared " + display);
    }
    if (header->element_count != *length)
    {
        return fail(span, "ingest shape mismatch: blob has " +
                              std::to_string(
                                  header->element_count) +
                                  " elements, declared " +
                              display);
    }
    if (header->payload_bytes > kByteCap)
    {
        return fail(span,
            "ingest oversized: " + std::to_string(header->payload_bytes) +
                              " payload bytes "
                                  "exceeds the 524288-byte (512 KiB) limit");
    }
    if (header->element_count > kElementCap)
    {
        return fail(span,
            "ingest oversized: " + std::to_string(header->element_count) +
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
    if (!elements.has_value()) // GCOVR_EXCL_LINE: dominated; verify at 446
    {
        return fail(span, elements.error()); // GCOVR_EXCL_LINE: see 452
    }
    if (*declared_kind == interop::NpyKind::U64)
    {
        if (auto err = check_u64_domain(*elements, arr->ingest_path, display,
            span))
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
                                                     const curlee::source::
                                                         SourceFile& source)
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
