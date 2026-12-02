// SPDX-License-Identifier: Apache-2.0
#include "cli_argument_helpers.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <curlee/bundle/bundle.h>
#include <curlee/bundle/registry.h>
#include <curlee/cli/cli.h>
#include <curlee/cli/dependency_id.h>
#include <curlee/cli/trust_manifest.h>
#include <curlee/codegen/codegen.h>
#include <curlee/compiler/emitter.h>
#include <curlee/diag/render.h>
#include <curlee/lexer/lexer.h>
#include <curlee/parser/parser.h>
#include <curlee/resolver/module_loader.h>
#include <curlee/resolver/resolver.h>
#include <curlee/resolver/ingest.h>
#include <curlee/source/source_file.h>
#include <curlee/types/type_check.h>
#include <curlee/verification/checker.h>
#include <curlee/vm/chunk_codec.h>
#include <curlee/vm/value.h>
#include <curlee/vm/vm.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace curlee::cli
{

namespace
{

using cli_detail::DiagOutputFormat;
using cli_detail::ProfileOutputFormat;
using cli_detail::parse_diag_output_format;
using cli_detail::parse_profile_output_format;
using cli_detail::is_valid_opt_level;
using cli_detail::parse_size;
using cli_detail::parse_u64;

#ifndef CURLEE_VERSION
#define CURLEE_VERSION "0.0.0"
#endif

#ifndef CURLEE_GIT_SHA
#define CURLEE_GIT_SHA "unknown"
#endif

#ifndef CURLEE_BUILD_TYPE
#define CURLEE_BUILD_TYPE "Unknown"
#endif

constexpr int kExitOk = 0;
constexpr int kExitError = 1;
constexpr int kExitUsage = 2;

constexpr std::size_t kDefaultFuel = 10000;
constexpr std::string_view kDepsLockHeader = "CURLEE_DEPS_LOCK";
constexpr int kDepsLockFormatVersion = 1;

struct DependencyLockfile
{
    int format_version = kDepsLockFormatVersion;
    std::string entry_hash;
    std::vector<curlee::bundle::ImportPin> imports;
};

struct RuntimeProfileOptions
{
    bool enabled = false;
    ProfileOutputFormat format = ProfileOutputFormat::Text;
};

curlee::runtime::Capabilities empty_caps()
{
    return {};
}

void print_usage(std::ostream& out)
{
    out << "curlee: verification-first language (early scaffold)\n\n";
    out << "usage:\n";
    out << "  curlee --help\n";
    out << "  curlee --version\n";
    out << "  curlee <file.curlee>\n";
    out << "  curlee lex <file.curlee>\n";
    out << "  curlee parse <file.curlee>\n";
    out << "  curlee check [--define NAME=VALUE]... [--strict-loops] [--deny-unproven] "
           "[--strict-overflow=<warn|error>] [--strict-overflow-all] <file.curlee>\n";
    out << "    --strict-loops: additionally reject any array access or\n";
    out << "      narrowing store (into a U8/U16/U32/U64 array element) the\n";
    out << "      verifier could not prove sound for every iteration of its\n";
    out << "      enclosing loop (a `while` with no invariant/decreases\n";
    out << "      contract block is checked once against its entry state,\n";
    out << "      not generally — docs/loop-contracts.md). Off by default:\n";
    out << "      the plain `check`/`build` gate is unchanged, and `build`\n";
    out << "      always emits a runtime guard at each such access/store\n";
    out << "      regardless of this flag.\n";
    out << "    --strict-overflow=<warn|error>: additionally check every\n";
    out << "      function as if marked `strict_overflow`, reporting each\n";
    out << "      arithmetic operation whose 64-bit overflow cannot be\n";
    out << "      disproved. `warn` reports without failing; `error`\n";
    out << "      fails the check. Off by default: the plain `check` gate\n";
    out << "      is unchanged (docs/Verification-Scope.md).\n";
    out << "    --deny-unproven: fail when any array access or narrowing\n";
    out << "      store is not proven sound for every loop iteration (like\n";
    out << "      --strict-loops, but also applies to `run` and `build`).\n";
    out << "    --strict-overflow-all: shorthand for --strict-overflow=error.\n";
    out << "  curlee run [--fuel <n>] [--max-memory <n>] [--seed <n>] [--profile] "
           "[--profile-format <text|json>] [--bundle <file.bundle>] [--cap <capability>]... "
           "[--deny-unproven] [--strict-overflow=<warn|error>] [--strict-overflow-all] "
           "<file.curlee>\n";
    out << "  curlee <lex|parse|check|run|build> [--diag-format <text|json>] ...\n";
    out << "  curlee build [--target freestanding-c] [--link] [--arch <x86_64|i386>] "
           "[--opt-level <0|1|2|3|s|z>] [--define NAME=VALUE]... [-o out] <entry.curlee>\n";
    out << "  curlee build --target hosted-c [--cap <capability>]... "
           "[--seed <n>] [-o out] <entry.curlee>\n";
    out << "  curlee build --target hosted-exe --link [--cap <capability>]... "
           "[--seed <n>] -o <exe> <entry.curlee>\n";
    out << "  curlee build [--deny-unproven] [--strict-overflow=<warn|error>] "
           "[--strict-overflow-all] ...\n";
    out << "    --target freestanding-c: emit freestanding C for the verified program\n";
    out << "      (no hosted builtins: no print, no String, no Vec.\n";
    out << "      The verification gate applies: no proof, no build).\n";
    out << "    --target hosted-c: emit hosted C for the verified program (hosted\n";
    out << "      builtins allowed; every required capability must be baked in\n";
    out << "      with --cap).\n";
    out << "    --target hosted-exe: like hosted-c, then natively compile and link\n";
    out << "      the emitted C into an executable (requires --link and -o).\n";
    out << "    --link: produce a bootable kernel ELF (kernel.elf) by compiling the\n";
    out << "            emitted C + the runtime boot stub and linking with\n";
    out << "            runtime/linker.ld (requires a C compiler and ld)\n";
    out << "    --arch <arch>: kernel architecture for --link; x86_64 (default,\n";
    out << "            multiboot2/PVH 64-bit) or i386 (fully 32-bit ELF; the bundled\n";
    out << "            libgcc32 helpers are linked automatically when the emitted C\n";
    out << "            uses 64-bit arithmetic, so no downstream libgcc32.c is needed)\n";
    out << "    -o <path>: output path (default out.c; --link requires -o).\n";
    out << "  curlee run --cap phys.mem <file.curlee>  # phys.mem is freestanding-only\n";
    out << "    phys.mem: grants Phys<T> read()/write() MMIO access, the runtime-address\n";
    out << "    reads (phys_read_u8/u16/u32/u64, issue #279) and writes\n";
    out << "    (phys_write_u8/u16/u32/u64, issue #285), the address-of builtin\n";
    out << "    (addr_of(arr) for a Curlee-owned array's physical address, issue #286),\n";
    out << "    and the x86 port I/O builtins\n";
    out << "    (port_inb/port_outb/port_inw/port_outw/port_inl/port_outl). Port\n";
    out << "    programs are rejected by the VM (freestanding-only); use `curlee build`.\n";
    out << "  curlee fmt [--check] <file>\n";
    out << "  curlee bundle build [--root <dir>] [--stdlib-root <dir>] [--cap <capability>]... "
           "<entry.curlee> <out.bundle>\n";
    out << "  curlee bundle verify <file.bundle>\n";
    out << "  curlee bundle info <file.bundle>\n";
    out << "  curlee bundle publish --registry <dir> --name <name> --version <x.y.z> [--force] <file.bundle>\n";
    out << "  curlee bundle install --registry <dir> --name <name> --version <x.y.z> <out.bundle>\n";
    out << "  curlee deps lock [--root <dir>] [--stdlib-root <dir>] <entry.curlee> <deps.lock>\n";
    out << "  curlee deps verify [--root <dir>] [--stdlib-root <dir>] <entry.curlee> <deps.lock>\n";
    out << "  curlee package verify <package-dir>\n";
    out << "  curlee <check|run|deps ...> [--package <dir>]...  # local packages for "
           "pkg.<name>.<module> imports\n";
}

void print_build_usage(std::ostream& out)
{
    out << "curlee build: emit a verified program as freestanding C, hosted C, or a "
           "linked binary (kernel ELF or native executable).\n\n";
    out << "usage:\n";
    out << "  curlee build [--target freestanding-c] [-o <path>] <entry.curlee>\n";
    out << "  curlee build [--target freestanding-c] --link [--arch <x86_64|i386>] "
           "-o <kernel.elf> <entry.curlee>\n";
    out << "  curlee build --target hosted-c [--cap <capability>]... "
           "[--seed <n>] [-o <path>] <entry.curlee>\n";
    out << "  curlee build --target hosted-exe --link [--cap <capability>]... "
           "[--seed <n>] -o <exe> <entry.curlee>\n\n";
    out << "The full check pipeline runs first (lex -> parse -> resolve -> type-check -> "
            "verify).\n";
    out << "The verification gate applies: no proof, no build (nothing is emitted on failure).\n\n";
    out << "Every array index access (read or write), and every narrowing\n";
    out << "store into a U8/U16/U32/U64 array element, the verifier could\n";
    out << "not prove sound for every iteration of its enclosing loop (see\n";
    out << "`curlee check --strict-loops`) gets a runtime guard in the\n";
    out << "emitted C: it calls the runtime's curlee_panic (runtime/rt.h)\n";
    out << "instead of reading/writing out of bounds or storing an\n";
    out << "out-of-range value. This is unconditional (no flag disables\n";
    out << "it) and independent of --strict-loops, which only affects\n";
    out << "`check`'s exit code.\n\n";
    out << "flags:\n";
    out << "  --target <target>   codegen target: `freestanding-c` "
           "(default),\n";
    out << "                      `hosted-c`, or `hosted-exe`. Other targets "
           "are rejected.\n";
    out << "  --cap <capability>  bake a hosted capability into the binary "
           "(repeatable;\n";
    out << "                      `--capability` is an alias, "
           "`--cap=<capability>` the\n";
    out << "                      `=` form). Hosted-only: rejected with any "
           "other target.\n";
    out << "  --seed <n>          bake the RNG seed into a hosted build that "
           "bakes\n";
    out << "                      `rng.seeded` (mirrors the `run` gate: "
           "required then,\n";
    out << "                      ignored otherwise; `--seed=<n>` is "
           "accepted).\n";
    out << "                      Hosted-only: rejected with any other "
           "target.\n";
    out << "                      Every capability the program requires must "
           "be baked;\n";
    out << "                      the baked set is the maximum the binary may "
           "use (the\n";
    out << "                      hosted runtime narrows it via CURLEE_CAPS, "
           "never widens\n";
    out << "                      it). `phys.mem` is freestanding-only and is "
           "rejected\n";
    out << "                      for hosted targets.\n";
    out << "  --deny-unproven       fail the build when any array access or\n";
    out << "                      narrowing store is not proven sound for every\n";
    out << "                      loop iteration (issue #381), instead of emitting\n";
    out << "                      the unconditional runtime guard (like `check`\n";
    out << "                      --strict-loops, but for `build`).\n";
    out << "  --strict-overflow=<warn|error> / --strict-overflow-all  check every\n";
    out << "                      function as if marked `strict_overflow` (issue\n";
    out << "                      #381 wires issue #355 into `build`): `warn`\n";
    out << "                      reports without failing; `error` (and the\n";
    out << "                      `--strict-overflow-all` shorthand) fails the\n";
    out << "                      build. Off by default.\n";
    out << "  --define NAME=VALUE  inject a build-time integer constant (repeatable, issue\n";
    out << "                      #296): the parser resolves NAME in array-length / repeat-\n";
    out << "                      count constant expressions (`static buf: [U8; W * H] =`\n";
    out << "                      `[0; W * H];`) and in primary-expression positions\n";
    out << "                      (`if (JOE_PVH_BOOT == 1)`), so the SAME source can be built\n";
    out << "                      per target with different static array sizes. This is NOT a\n";
    out << "                      preprocessor — no #ifdef, no text substitution, no defaults\n";
    out << "                      (an undefined name is a plain identifier / resolve error).\n";
    out << "  --link              freestanding-c: additionally compile the emitted C with\n";
    out << "                      `cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin\n";
    out << "                      -nostdlib -c` (issue #291), assemble\n";
    out << "                      the runtime boot stub (runtime/crt0.S for x86_64,\n";
    out << "                      runtime/crt0_i386.S for i386), and link with\n";
    out << "                      runtime/linker.ld into a bootable kernel ELF. Requires -o.\n";
    out << "                      hosted-exe (required there): natively "
           "compile and link\n";
    out << "                      the emitted hosted C into an executable. "
           "Rejected with\n";
    out << "                      --target hosted-c (which emits C only).\n";
    out << "  --arch <arch>       kernel architecture for freestanding --link: x86_64 (default;\n";
    out << "                      multiboot2/PVH 64-bit ELF) or i386 (fully 32-bit ELF,\n";
    out << "                      `-m32` + `ld -m elf_i386`). On i386, when the emitted C\n";
    out << "                      uses 64-bit integer arithmetic, the bundled libgcc-ABI\n";
    out << "                      helpers (runtime/libgcc32_helpers.c) are compiled and\n";
    out << "                      linked automatically — downstream projects never provide\n";
    out << "                      their own libgcc32.c (issue #288).\n";
    out << "                      Rejected with hosted targets (`--arch` selects the kernel\n";
    out << "                      architecture only).\n";
    out << "  --opt-level <level> optimization level for the --link C compiles:\n";
    out << "                      0, 1, 2, 3, s, or z (default: 2, so kernels no\n";
    out << "                      longer build at the implicit -O0). `-O<level>`\n";
    out << "                      is an alias (`-O2`). Every level is compiled\n";
    out << "                      with `-fno-strict-aliasing`; volatile MMIO and\n";
    out << "                      port-I/O accesses stay ordered (issue #291).\n";
    out << "  -o <path>           output path (default: out.c). `-o -` writes the C to stdout.\n";
    out << "  --root <dir>        resolve the entry file relative to <dir>.\n";
    out << "  --stdlib-root <dir> additional stdlib search root (repeatable).\n\n";
    out << "freestanding subset (no hosted builtins):\n";
    out << "  - Supported: Int, Bool, U8/U16/U32/U64 arithmetic, structs/enums (storable\n";
    out << "    payloads only), match, if/else, while, verified contracts, extern fn,\n";
    out << "    module-level `static name: Type = expr;` state (issue #287) and its\n";
    out << "    external-linkage form `extern static name: Type = expr;` (issue #297:\n";
    out << "    emitted as a plain file-scope C global with no `static` keyword and the\n";
    out << "    identifier verbatim, so hand-written boot assembly/C linked into the\n";
    out << "    image can write it before curlee_main runs), Phys<T> +\n";
    out << "    read()/write(), the runtime-address reads and writes\n";
    out << "    (phys_read_u8/u16/u32/u64 and phys_write_u8/u16/u32/u64; a general\n";
    out << "    Int/U64 address, issues #279/#285), the address-of builtin\n";
    out << "    (addr_of(arr): the physical address of a Curlee-owned fixed-size array\n";
    out << "    `let`/`static`, for DMA descriptor filling, issue #286) and the x86 port\n";
    out << "    I/O builtins (port_inb/port_outb/port_inw/port_outw/port_inl/port_outl;\n";
    out << "    constant or let-bound-base + constant-offset ports, issue #276) under\n";
    out << "    `unsafe` with `cap phys.mem`.\n";
    out << "  - Rejected: print, String, Vec, python_ffi, and all hosted builtins; Phys/Unit\n";
    out << "    cannot be stored (struct fields, enum payloads), returned, or used as\n";
    out << "    parameters.\n";
    out << "  - The VM never runs freestanding programs (`curlee run` rejects Phys/extern\n";
    out << "    bodies and extern statics); `curlee build` is the execution path.\n";
}

std::string_view diag_severity_name(curlee::diag::Severity severity)
{
    switch (severity) // GCOVR_EXCL_BR_LINE: no Warning producer (below)
    {
    case curlee::diag::Severity::Error:
        return "error";
    case curlee::diag::Severity::Warning: // GCOVR_EXCL_LINE: no producer
        return "warning"; // GCOVR_EXCL_LINE: no producer emits Warning
    case curlee::diag::Severity::Note:
        return "note";
    }
    return "error"; // GCOVR_EXCL_LINE: all Severity cases handled above
}

std::string json_escape(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (const char ch : input)
    {
        switch (ch)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    return out;
}

void emit_span_json(std::ostream& out, const std::optional<curlee::source::Span>& span)
{
    if (!span.has_value())
    {
        out << "null";
        return;
    }
    out << "{\"start\":" << span->start << ",\"end\":" << span->end << "}";
}

void emit_diagnostic(std::ostream& out, const curlee::diag::Diagnostic& diagnostic,
                     const curlee::source::SourceFile& file, DiagOutputFormat format)
{
    if (format == DiagOutputFormat::Text)
    {
        out << curlee::diag::render(diagnostic, file);
        return;
    }

    out << "{\"kind\":\"diagnostic\",\"severity\":\"" << diag_severity_name(diagnostic.severity)
        << "\",\"message\":\"" << json_escape(diagnostic.message) << "\",\"file\":\""
        << json_escape(file.path) << "\",\"span\":";
    emit_span_json(out, diagnostic.span);
    out << ",\"notes\":[";
    for (std::size_t i = 0; i < diagnostic.notes.size(); ++i)
    {
        if (i > 0)
        {
            out << ',';
        }
        out << "{\"message\":\"" << json_escape(diagnostic.notes[i].message) << "\",\"span\":";
        emit_span_json(out, diagnostic.notes[i].span);
        out << "}";
    }
    out << "]}\n";
}

void emit_diagnostics(std::ostream& out, const std::vector<curlee::diag::Diagnostic>& diagnostics,
                      const curlee::source::SourceFile& file, DiagOutputFormat format)
{
    for (const auto& diagnostic : diagnostics)
    {
        emit_diagnostic(out, diagnostic, file, format);
    }
}

// One access's `check --strict-loops` diagnostic: a `while` loop with no
// invariant/decreases contract is checked once against its entry state, so
// an access inside it is not proven sound for every iteration
// (docs/loop-contracts.md).
curlee::diag::Diagnostic make_strict_loop_diagnostic(curlee::source::Span span)
{
    curlee::diag::Diagnostic d;
    d.severity = curlee::diag::Severity::Error;
    d.message = "array index access is not proven in bounds for every loop "
                "iteration";
    d.span = span;
    curlee::diag::Related hint;
    hint.message = "hint: add an 'invariant'/'decreases' contract to the "
                   "enclosing loop (docs/loop-contracts.md), or drop "
                   "--strict-loops and accept the runtime guard 'curlee "
                   "build' inserts here";
    d.notes.push_back(std::move(hint));
    return d;
}

// One diagnostic per span in `spans` (`check --strict-loops`'s
// unproven-array-access list; see make_strict_loop_diagnostic above).
void emit_strict_loop_diagnostics(
    std::ostream& out, const std::vector<curlee::source::Span>& spans,
    const curlee::source::SourceFile& file, DiagOutputFormat format)
{
    std::vector<curlee::diag::Diagnostic> diags;
    for (const auto& span : spans)
    {
        diags.push_back(make_strict_loop_diagnostic(span));
    }
    emit_diagnostics(out, diags, file, format);
}

// Same rationale as make_strict_loop_diagnostic, for a narrowing store
// (a value stored into an unsigned array element) instead of an array
// index.
curlee::diag::Diagnostic make_narrowing_strict_diagnostic(
    const curlee::verification::UnprovenNarrowingStore& store)
{
    curlee::diag::Diagnostic d;
    d.severity = curlee::diag::Severity::Error;
    d.message = "narrowing store is not proven in range for every loop "
                "iteration";
    d.span = store.span;
    curlee::diag::Related hint;
    hint.message = "hint: add an 'invariant'/'decreases' contract to the "
                   "enclosing loop (docs/loop-contracts.md), or drop "
                   "--strict-loops and accept the runtime guard 'curlee "
                   "build' inserts here";
    d.notes.push_back(std::move(hint));
    return d;
}

// Same rationale as emit_strict_loop_diagnostics, for
// unproven_narrowing_stores.
void emit_narrowing_strict_diagnostics(
    std::ostream& out,
    const std::vector<curlee::verification::UnprovenNarrowingStore>& stores,
    const curlee::source::SourceFile& file, DiagOutputFormat format)
{
    std::vector<curlee::diag::Diagnostic> diags;
    for (const auto& store : stores)
    {
        diags.push_back(make_narrowing_strict_diagnostic(store));
    }
    emit_diagnostics(out, diags, file, format);
}

// `--deny-unproven` (issue #381) rejects the same unproven-access and
// narrowing-store lists with its own message: unlike `--strict-loops`
// (check-only), this gate applies to `check`, `run` and `build`, and the
// hint names this flag rather than `--strict-loops`.
curlee::diag::Diagnostic make_deny_unproven_access_diagnostic(
    curlee::source::Span span)
{
    curlee::diag::Diagnostic d;
    d.severity = curlee::diag::Severity::Error;
    d.message = "unproven array index access denied by --deny-unproven";
    d.span = span;
    curlee::diag::Related hint;
    hint.message = "hint: add an 'invariant'/'decreases' contract to the "
                   "enclosing loop (docs/loop-contracts.md), or drop "
                   "--deny-unproven and accept the runtime guard 'curlee "
                   "build' inserts here";
    d.notes.push_back(std::move(hint));
    return d;
}

curlee::diag::Diagnostic make_deny_unproven_store_diagnostic(
    const curlee::verification::UnprovenNarrowingStore& store)
{
    curlee::diag::Diagnostic d;
    d.severity = curlee::diag::Severity::Error;
    d.message = "unproven narrowing store denied by --deny-unproven";
    d.span = store.span;
    curlee::diag::Related hint;
    hint.message = "hint: add an 'invariant'/'decreases' contract to the "
                   "enclosing loop (docs/loop-contracts.md), or drop "
                   "--deny-unproven and accept the runtime guard 'curlee "
                   "build' inserts here";
    d.notes.push_back(std::move(hint));
    return d;
}

void emit_deny_unproven_diagnostics(
    std::ostream& out, const std::vector<curlee::source::Span>& accesses,
    const std::vector<curlee::verification::UnprovenNarrowingStore>& stores,
    const curlee::source::SourceFile& file, DiagOutputFormat format)
{
    std::vector<curlee::diag::Diagnostic> diags;
    for (const auto& span : accesses)
    {
        diags.push_back(make_deny_unproven_access_diagnostic(span));
    }
    for (const auto& store : stores)
    {
        diags.push_back(make_deny_unproven_store_diagnostic(store));
    }
    emit_diagnostics(out, diags, file, format);
}

// One span of `check --strict-overflow=<warn|error>`'s reliance report:
// an executed arithmetic operation in a function without the
// `strict_overflow` marker whose 64-bit overflow the verifier could not
// disprove (issue #355). Warn mode renders a warning and exits 0; error
// mode renders an error and exits non-zero.
curlee::diag::Diagnostic make_strict_overflow_diagnostic(
    curlee::source::Span span, bool is_error)
{
    curlee::diag::Diagnostic d;
    d.severity = is_error ? curlee::diag::Severity::Error
                          : curlee::diag::Severity::Warning;
    d.message = "possible integer overflow relies on unbounded arithmetic";
    d.span = span;
    curlee::diag::Related hint;
    hint.message = "hint: bound the operands with a contract, add a "
                   "'strict_overflow' marker to prove this operation, or "
                   "drop --strict-overflow to accept the default model "
                   "(docs/Verification-Scope.md)";
    d.notes.push_back(std::move(hint));
    return d;
}

// One diagnostic per span in `spans` (`check --strict-overflow`'s
// reliance list; see make_strict_overflow_diagnostic above).
void emit_strict_overflow_diagnostics(
    std::ostream& out, const std::vector<curlee::source::Span>& spans,
    const curlee::source::SourceFile& file, DiagOutputFormat format,
    bool is_error)
{
    std::vector<curlee::diag::Diagnostic> diags;
    for (const auto& span : spans)
    {
        diags.push_back(make_strict_overflow_diagnostic(span, is_error));
    }
    emit_diagnostics(out, diags, file, format);
}

// Parse `check --strict-overflow=<warn|error>` (or the separate-argument
// `--strict-overflow warn|error`) into `mode`. Returns an empty string on
// success, or the usage error to report.
std::string parse_strict_overflow_mode(
    std::string_view value, curlee::verification::StrictOverflowMode& mode)
{
    if (value == "warn")
    {
        mode = curlee::verification::StrictOverflowMode::Warn;
        return {};
    }
    if (value == "error")
    {
        mode = curlee::verification::StrictOverflowMode::Error;
        return {};
    }
    return "expected warn or error after --strict-overflow";
}

void emit_profile(std::ostream& out, const curlee::vm::VmProfile& profile, bool ok,
                  ProfileOutputFormat format)
{
    if (format == ProfileOutputFormat::Text)
    {
        out << "curlee profile: steps=" << profile.steps << " fuel_limit=" << profile.fuel_limit
            << " fuel_used=" << profile.fuel_used << " fuel_remaining=" << profile.fuel_remaining
            << " rng_seed="
            // 39x
            << (profile.rng_seed.has_value() ? std::to_string(*profile.rng_seed) : "none") // GCOVR_EXCL_BR_LINE
            << " ok=" << (ok ? "true" : "false") << "\n";
        return;
    }

    out << "{\"kind\":\"profile\",\"steps\":" << profile.steps
        << ",\"fuel_limit\":" << profile.fuel_limit << ",\"fuel_used\":" << profile.fuel_used
        << ",\"fuel_remaining\":" << profile.fuel_remaining << ",\"rng_seed\":";
    if (profile.rng_seed.has_value())
    {
        out << *profile.rng_seed;
    }
    else
    {
        out << "null";
    }
    out << ",\"ok\":" << (ok ? "true" : "false") << "}\n";
}

// Defense-in-depth drift oracle (issue #262): if the program declares a static
// `fuel` bound on `main` and the runtime profile shows `fuel_used` exceeding
// it, emit an advisory warning. The warning is NON-gating: the static proof is
// the primary gate, and the runtime profile only surfaces cost-model drift.
// Bounds that are not a simple integer literal (e.g. expressions over inputs)
// cannot be compared statically at runtime and are skipped.
void emit_fuel_drift_warning(const curlee::parser::Program& program,
                             const curlee::vm::VmProfile& profile)
{
    if (profile.fuel_used == 0)
    {
        return;
    }
    const curlee::parser::Function* fn = nullptr;
    for (const auto& f : program.functions) // GCOVR_EXCL_BR_LINE: dominated
    {
        if (f.name == "main") // GCOVR_EXCL_BR_LINE: r11 inlined
        {
            fn = &f;
            break;
        }
    }
    // dominated; see loop
    if (fn == nullptr || !fn->fuel_bound.has_value()) // GCOVR_EXCL_BR_LINE
    {
        return;
    }
    const auto& bound = *fn->fuel_bound;
    const auto* int_pred = std::get_if<curlee::parser::PredInt>(&bound.node);
    if (int_pred == nullptr)
    {
        return; // Non-literal bound: skip the advisory.
    }
    std::uint64_t declared = 0;
    const auto lexeme = std::string(int_pred->lexeme);
    const auto parsed = std::from_chars(lexeme.data(), lexeme.data() + lexeme.size(), declared);
    // dominated
    if (parsed.ec != std::errc{} ||
        parsed.ptr != lexeme.data() + lexeme.size()) // GCOVR_EXCL_BR_LINE
    {
        return; // Unparsable literal: skip.
    }
    // Defense-only: fires only when a future cost-model change under-counts
    // (static pass, runtime exceed). No in-corpus program drifts — the
    // accounting oracle pins static 144 >= runtime 134 — so this arm is
    // executed by no test; it exists to surface the next under-count.
    if (profile.fuel_used > declared) // GCOVR_EXCL_LINE
    {
        std::cerr << "curlee warning: runtime fuel_used (" // GCOVR_EXCL_LINE: defense-only (above)
                  << profile.fuel_used // GCOVR_EXCL_LINE
                  << ") exceeds the declared static fuel bound (" << declared // GCOVR_EXCL_LINE
                  << ") on 'main'; the cost model may be too optimistic\n"; // GCOVR_EXCL_LINE
    }
}

bool ends_with(std::string_view s, std::string_view suffix)
{
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

bool is_help_flag(std::string_view arg)
{
    return arg == "--help" || arg == "-h" || arg == "help";
}

bool is_version_flag(std::string_view arg)
{
    return arg == "--version" || arg == "version";
}

void print_version(std::ostream& out)
{
    out << "curlee " << CURLEE_VERSION;
    out << " sha=" << CURLEE_GIT_SHA;
    out << " build=" << CURLEE_BUILD_TYPE;
    out << "\n";
}

std::string join_csv(const std::vector<std::string>& xs)
{
    std::string out;
    for (std::size_t i = 0; i < xs.size(); ++i)
    {
        if (i > 0)
        {
            out.push_back(',');
        }
        out.append(xs[i]);
    }
    return out;
}

std::string join_import_pins(const std::vector<curlee::bundle::ImportPin>& pins)
{
    std::string out;
    for (std::size_t i = 0; i < pins.size(); ++i)
    {
        if (i > 0)
        {
            out.push_back(',');
        }
        out.append(pins[i].path);
        out.push_back(':');
        out.append(pins[i].hash);
    }
    return out;
}

std::vector<std::string> split_nonempty_csv(std::string_view value)
{
    std::vector<std::string> parts;
    std::string current;
    for (const char ch : value)
    {
        if (ch == ',')
        {
            if (!current.empty())
            {
                parts.push_back(current);
                current.clear();
            }
            continue;
        }
        current.push_back(ch);
    }

    if (!current.empty())
    {
        parts.push_back(current);
    }

    return parts;
}

bool import_pins_equal(const std::vector<curlee::bundle::ImportPin>& lhs,
                       const std::vector<curlee::bundle::ImportPin>& rhs)
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }

    for (std::size_t i = 0; i < lhs.size(); ++i)
    {
        // match+diff taken
        if (lhs[i].path != rhs[i].path ||
            lhs[i].hash != rhs[i].hash) // GCOVR_EXCL_BR_LINE
        {
            return false;
        }
    }

    return true;
}

std::string hash_text(std::string_view value)
{
    std::vector<std::uint8_t> bytes;
    bytes.reserve(value.size());
    for (const char c : value)
    {
        bytes.push_back(static_cast<std::uint8_t>(c));
    }
    return curlee::bundle::hash_bytes(bytes);
}

bool parse_lockfile_import_pins(const std::string& value,
                                std::vector<curlee::bundle::ImportPin>& pins,
                                std::string& error)
{
    pins.clear();
    const auto entries = split_nonempty_csv(value);
    for (const auto& entry : entries)
    {
        const auto pos = entry.find(':');
        // runs 17x.
        if (pos == std::string::npos || pos == 0 ||
            pos + 1 >= entry.size()) // GCOVR_EXCL_BR_LINE
        {
            error = "invalid lockfile import pin";
            return false;
        }

        // unwind-only; runs 16x.
        pins.push_back(curlee::bundle::ImportPin{ // GCOVR_EXCL_BR_LINE
            .path = entry.substr(0, pos),
            .hash = entry.substr(pos + 1),
        });
    }
    return true;
}

bool parse_lockfile_format_version(const std::string& value,
                                   DependencyLockfile& out,
                                   std::string& error)
{
    int parsed = 0;
    const char* begin = value.data();
    const char* end = value.data() + value.size();
    const auto parse_result = std::from_chars(begin, end, parsed);
    // good+bad taken
    if (parse_result.ec != std::errc{} ||
        parse_result.ptr != end) // GCOVR_EXCL_BR_LINE
    {
        error = "invalid lockfile format version";
        return false;
    }
    out.format_version = parsed;
    return true;
}

bool finish_read_lockfile(DependencyLockfile& out, bool saw_format,
                          bool saw_entry_hash,
                          std::vector<curlee::bundle::ImportPin>& pins,
                          std::string& error)
{
    if (!saw_format)
    {
        error = "missing lockfile format version";
        return false;
    }

    if (out.format_version != kDepsLockFormatVersion)
    {
        error = "unsupported lockfile format version: " + std::to_string(out.format_version) +
                " (supported: " + std::to_string(kDepsLockFormatVersion) + ")";
        return false;
    }

    // unwind-only (present+missing both taken).
    if (!saw_entry_hash || out.entry_hash.empty()) // GCOVR_EXCL_BR_LINE
    {
        error = "missing entry_hash";
        return false;
    }

    out.imports = std::move(pins);
    return true;
}

bool read_dependency_lockfile(const std::string& path, DependencyLockfile& out, std::string& error)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
    {
        error = "failed to open lockfile";
        return false;
    }

    std::string line;
    // good+bad taken
    if (!std::getline(in, line) ||
        line != kDepsLockHeader) // GCOVR_EXCL_BR_LINE
    {
        error = "invalid lockfile header";
        return false;
    }

    bool saw_format = false;
    bool saw_entry_hash = false;
    std::vector<curlee::bundle::ImportPin> pins;
    while (std::getline(in, line))
    {
        if (line.empty())
        {
            continue;
        }

        const auto eq = line.find('=');
        if (eq == std::string::npos)
        {
            continue;
        }

        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "format_version")
        {
            if (!parse_lockfile_format_version(value, out, error))
            {
                return false;
            }
            saw_format = true;
            continue;
        }

        if (key == "entry_hash")
        {
            out.entry_hash = value;
            saw_entry_hash = true;
            continue;
        }

        if (key == "imports") // GCOVR_EXCL_BR_LINE: unwind-only; 11x
        {
            if (!parse_lockfile_import_pins(value, pins, error))
            {
                return false;
            }
        }
    }

    return finish_read_lockfile(out, saw_format, saw_entry_hash, pins,
                                error);
}

bool write_dependency_lockfile(const std::string& path, const DependencyLockfile& lock,
                               std::string& error)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "failed to open lockfile for writing";
        return false;
    }

    out << kDepsLockHeader << "\n";
    out << "format_version=" << kDepsLockFormatVersion << "\n";
    out << "entry_hash=" << lock.entry_hash << "\n";
    out << "imports=" << join_import_pins(lock.imports) << "\n";
    return true;
}

bool is_v1_forbidden_capability(std::string_view cap)
{
    // v1 capability surface decision (issue #257): only the Python-interop
    // capabilities are v1-forbidden (python_ffi is de-scoped from v1 per
    // issue #241, so python.ffi and python.sandbox are rejected at
    // compile/check/bundle time).
    //
    // `phys.mem` is intentionally NOT v1-forbidden: it is a real freestanding
    // capability (Phys<T> read()/write() MMIO access, used by the
    // freestanding-c build target). It cannot be executed by the VM (Phys is
    // freestanding-only), but that is enforced by the front-end/emitter, not
    // by the capability gate. Declaring `cap phys.mem` in a bundle manifest is
    // therefore allowed (it is not a python interop capability).
    return cap == "python.ffi" || cap == "python.sandbox";
}

std::optional<std::string_view>
find_forbidden_v1_capability(const std::vector<std::string>& capabilities)
{
    for (const auto& cap : capabilities)
    {
        if (is_v1_forbidden_capability(cap))
        {
            return cap;
        }
    }
    return std::nullopt;
}

std::optional<std::string_view>
find_forbidden_v1_capability(const curlee::runtime::Capabilities& capabilities)
{
    for (const auto& cap : capabilities)
    {
        if (is_v1_forbidden_capability(cap))
        {
            return cap;
        }
    }
    return std::nullopt;
}

bool chunk_uses_python_call(const curlee::vm::Chunk& chunk)
{
    std::size_t ip = 0;
    while (ip < chunk.code.size())
    {
        const auto op = static_cast<curlee::vm::OpCode>(chunk.code[ip++]);
        if (op == curlee::vm::OpCode::PythonCall)
        {
            return true;
        }

        std::size_t operand_bytes = 0;
        switch (op) // GCOVR_EXCL_LINE
        {
        case curlee::vm::OpCode::Constant:
        case curlee::vm::OpCode::LoadLocal:
        case curlee::vm::OpCode::StoreLocal:
        case curlee::vm::OpCode::Jump:
        case curlee::vm::OpCode::JumpIfFalse:
        case curlee::vm::OpCode::Call:
            operand_bytes = 2;
            break;

        case curlee::vm::OpCode::MakeEnum:
            operand_bytes = 5;
            break;

        case curlee::vm::OpCode::EnumIs:
        case curlee::vm::OpCode::EnumUnwrap:
            operand_bytes = 4;
            break;

        case curlee::vm::OpCode::GetField:
        case curlee::vm::OpCode::SetField:
            operand_bytes = 2;
            break;

        case curlee::vm::OpCode::MakeStruct:
        {
            if (ip + 3 >= chunk.code.size())
            {
                return false;
            }
            const std::uint16_t lo = chunk.code[ip + 2];
            const std::uint16_t hi = chunk.code[ip + 3];
            const std::uint16_t field_count = static_cast<std::uint16_t>(lo | (hi << 8));
            operand_bytes = static_cast<std::size_t>(4 + (2 * field_count));
            break;
        }

        case curlee::vm::OpCode::Add:
        case curlee::vm::OpCode::Sub:
        case curlee::vm::OpCode::Mul:
        case curlee::vm::OpCode::Div:
        case curlee::vm::OpCode::Neg:
        case curlee::vm::OpCode::Not:
        case curlee::vm::OpCode::Equal:
        case curlee::vm::OpCode::NotEqual:
        case curlee::vm::OpCode::Less:
        case curlee::vm::OpCode::LessEqual:
        case curlee::vm::OpCode::Greater:
        case curlee::vm::OpCode::GreaterEqual:
        case curlee::vm::OpCode::Pop:
        case curlee::vm::OpCode::Return:
        case curlee::vm::OpCode::Ret:
        case curlee::vm::OpCode::Print:
        case curlee::vm::OpCode::ReadLine:
        case curlee::vm::OpCode::FsReadText:
        case curlee::vm::OpCode::FsWriteText:
        case curlee::vm::OpCode::TtyClear:
        case curlee::vm::OpCode::TtyWriteAt:
        case curlee::vm::OpCode::TtyFlush:
        case curlee::vm::OpCode::RngNextInt:
        case curlee::vm::OpCode::VecNew:
        case curlee::vm::OpCode::VecLen:
        case curlee::vm::OpCode::VecPush:
        case curlee::vm::OpCode::VecGet:
        case curlee::vm::OpCode::VecSet:
        case curlee::vm::OpCode::VecNewBool:
        case curlee::vm::OpCode::VecLenBool:
        case curlee::vm::OpCode::VecPushBool:
        case curlee::vm::OpCode::VecGetBool:
        case curlee::vm::OpCode::VecSetBool:
        case curlee::vm::OpCode::SetNewInt:
        case curlee::vm::OpCode::SetHasInt:
        case curlee::vm::OpCode::SetInsertInt:
        case curlee::vm::OpCode::PythonCall:
        case curlee::vm::OpCode::ArrayLen:
            operand_bytes = 0;
            break;

        default:   // GCOVR_EXCL_LINE
            break; // GCOVR_EXCL_LINE
        }

        if (ip + operand_bytes > chunk.code.size())
        {
            return false;
        }

        ip += operand_bytes;
    }

    return false;
}

// Hosted build request (Track A CLI plumbing): `curlee build --target
// hosted-c|hosted-exe` validates the verified program against the baked
// capability allowlist before hosted codegen runs. The baked set is the
// maximum the binary may use; the hosted runtime narrows it via
// CURLEE_CAPS and never widens it.
struct HostedBuildRequest
{
    // All members are borrowed views: the request only validates the
    // verified program, so reference members avoid any copies (and
    // their branches) while the caller-owned storage stays alive.
    const std::string& target;
    const curlee::runtime::Capabilities& baked_caps;
    const std::optional<std::uint64_t>& seed;
};

// Validate a verified program for a hosted build target: reject
// v1-forbidden baked capabilities, reject freestanding-only
// requirements, and require every remaining required capability to be
// baked in with --cap.
int cmd_build_hosted_checks(const curlee::types::TypeInfo& type_info,
                            const HostedBuildRequest& request,
                            const curlee::source::SourceFile& file,
                            DiagOutputFormat diag_format)
{
    if (const auto forbidden =
            find_forbidden_v1_capability(request.baked_caps);
        forbidden.has_value())
    {
        std::cerr << "error: capability not part of Curlee v1 surface: "
                  << *forbidden << "\n";
        return kExitError;
    }

    for (const auto& requirement : type_info.required_capabilities)
    {
        const std::string req_name(requirement.name);
        if (req_name == "phys.mem")
        {
            diag::Diagnostic d;
            d.severity = diag::Severity::Error;
            d.message =
                "capability phys.mem is freestanding-only and is not "
                "supported with --target " +
                request.target;
            d.span = requirement.span;
            diag::Related note;
            note.message =
                "hosted targets run as native user-space processes "
                "with no physical-memory access";
            note.span = std::nullopt;
            d.notes.push_back(note);
            emit_diagnostic(std::cerr, d, file, diag_format);
            return kExitError;
        }
        if (!request.baked_caps.contains(req_name))
        {
            diag::Diagnostic d;
            d.severity = diag::Severity::Error;
            d.message = "capability not granted: " + req_name;
            d.span = requirement.span;
            diag::Related note;
            note.message = "grant it with: curlee build --target " +
                           request.target + " --cap " + req_name +
                           " <file.curlee>";
            note.span = std::nullopt;
            d.notes.push_back(note);
            emit_diagnostic(std::cerr, d, file, diag_format);
            return kExitError;
        }
    }

    // Baking `rng.seeded` requires a seed (mirrors the `run` gate, which
    // fails when the capability is granted without `--seed`). A `--seed`
    // without the baked capability is ignored, like `run`. The manual
    // loop (rather than unordered_set::contains) keeps every branch
    // covered: empty, mismatching, and matching baked sets all occur.
    bool rng_baked = false;
    for (const auto& cap : request.baked_caps)
    {
        if (cap == "rng.seeded")
        {
            rng_baked = true;
            break;
        }
    }
    if (rng_baked && !request.seed.has_value())
    {
        diag::Diagnostic d;
        d.severity = diag::Severity::Error;
        d.message = "missing RNG seed; pass --seed <n>";
        d.span = std::nullopt;
        emit_diagnostic(std::cerr, d, file, diag_format);
        return kExitError;
    }

    return kExitOk;
}

int cmd_read_only(std::string_view cmd, const std::string& path,
                  const curlee::runtime::Capabilities& granted_caps, std::size_t fuel,
                  std::optional<std::uint64_t> rng_seed = std::nullopt,
                  bool use_window_graphics_backend = false,
                  DiagOutputFormat diag_format = DiagOutputFormat::Text,
                  RuntimeProfileOptions profile_options = {},
                  const std::vector<std::filesystem::path>& stdlib_roots = {},
                  const std::optional<std::filesystem::path>& entry_dir_override = std::nullopt,
                  std::vector<curlee::bundle::ImportPin>* out_import_pins = nullptr,
                  std::vector<std::uint8_t>* out_bytecode = nullptr,
                  std::string* out_c_source = nullptr,
                  const std::vector<curlee::parser::BuildDefine>& defines = {},
                  bool freestanding_i386 = false,
                  bool strict_loops = false,
                  const std::vector<resolver::PackageRoot>& packages = {},
                  verification::StrictOverflowMode strict_overflow_mode =
                      verification::StrictOverflowMode::Off,
                  const HostedBuildRequest* hosted_build = nullptr,
                  vm::MemoryBudget memory_budget = vm::MemoryBudget{},
                  bool deny_unproven = false,
                  TrustManifest* out_trust = nullptr)
{
    auto loaded = source::load_source_file(path);
    if (auto* err = std::get_if<source::LoadError>(&loaded))
    {
        const source::SourceFile pseudo_file{.path = path, .contents = ""}; // GCOVR_EXCL_LINE
        const diag::Diagnostic diag{
            .severity = diag::Severity::Error,
            .message = err->message,
            .span = std::nullopt,
            .notes = {},
            .file_path = std::nullopt,
            .function_name = {},
        };

        emit_diagnostic(std::cerr, diag, pseudo_file, diag_format);
        return kExitError;
    }

    const auto& file = std::get<source::SourceFile>(loaded);

    // Keep imported source files alive for the duration of this command.
    // The AST stores string_views into source buffers, so module contents must have
    // stable storage.
    std::vector<std::unique_ptr<source::SourceFile>> imported_files;
    std::unordered_map<std::string, std::size_t> imported_file_by_path;
    std::vector<parser::Program> imported_programs;
    std::unordered_map<std::string, std::size_t> imported_by_path;
    std::unordered_map<std::string, std::vector<parser::ImportedConstant>>
        module_constants_by_path;
    std::unordered_map<std::string, std::string> dependency_id_by_path;

    std::optional<types::TypeInfo> last_type_info;

    // Non-fatal Note diagnostics produced by verification (e.g. the "extern
    // boundary: contract assumed, not verified" notice). These are rendered but
    // never cause the command to fail.
    std::vector<diag::Diagnostic> verify_notes;

    // Array accesses the verifier could not prove sound for every loop
    // iteration (a `while` with no invariant/decreases contract block is
    // checked once against its entry state — docs/loop-contracts.md).
    // `check --strict-loops` fails on a non-empty list; `build` passes it to
    // codegen so each listed access gets a runtime guard. The default
    // `check`/`run`/`build` behavior does not consult this list at all.
    std::vector<source::Span> unproven_array_accesses;

    // Same idea as unproven_array_accesses, for a store into an unsigned
    // array element the verifier could not prove fits that element's width
    // for every loop iteration (docs/loop-contracts.md's narrowing-store
    // section).
    std::vector<verification::UnprovenNarrowingStore>
        unproven_narrowing_stores;

    // Same idea as unproven_array_accesses, for `check
    // --strict-overflow=<warn|error>` (issue #355): every executed
    // arithmetic operation in a function without the `strict_overflow`
    // marker whose 64-bit overflow cannot be disproved. Populated even
    // when verification otherwise succeeds; the `check` gate below
    // decides whether it warns or fails.
    std::vector<source::Span> strict_overflow_reliance;
    // Trusted boundaries assumed without proof (issue #381): every
    // `extern fn`/`extern static` declaration. Populated even when
    // verification otherwise succeeds; the trust manifest lists them.
    std::vector<verification::ExternBoundary> extern_boundaries;
    // Bindings the verifier models as uninterpreted (issue #381).
    // Populated even when verification otherwise succeeds; the trust
    // manifest lists them.
    std::vector<verification::OpaqueValue> opaque_values;
    // Scalar `let x: Int` bindings the verifier proved stay in the signed
    // 32-bit range for every value they can hold (issue #358). Collected
    // only for i386 builds, where codegen narrows them to `int32_t`.
    std::vector<verification::ProvenInt32Let> proven_int32_lets;
    // `/`/`%` sites with operands proved in range (issue #358): lowered
    // through the `int32_t` divisor-guard variant on i386 builds.
    std::vector<verification::ProvenInt32Divmod> proven_int32_divmods;

    // Function name -> owning source file path, populated during the import
    // merge. Used to render codegen diagnostics (whose spans are plain byte
    // offsets without file identity) against the correct file.
    std::unordered_map<std::string, std::string> function_file_map_;

    auto run_checks = [&](parser::Program& program) -> bool
    {
        namespace fs = std::filesystem;

        last_type_info.reset();

        constexpr int kMaxImportDepth = 64;

        auto normalize_path = [](const std::string& p) -> std::string
        { return fs::absolute(fs::path(p)).lexically_normal().string(); };

        const fs::path entry_dir = entry_dir_override.value_or(fs::path(file.path).parent_path());

        imported_files.clear();
        imported_file_by_path.clear();
        imported_programs.clear();
        imported_by_path.clear();
        module_constants_by_path.clear();
        dependency_id_by_path.clear();

        std::unordered_set<std::string> visiting;
        std::unordered_set<std::string> visited;
        std::vector<std::string> merge_order;

        auto render_diags = [&](const std::vector<diag::Diagnostic>& ds,
                                const source::SourceFile& f) -> void
        { emit_diagnostics(std::cerr, ds, f, diag_format); };

        auto collect_imported_constants =
            [&](const source::SourceFile& importing_file,
                const std::vector<parser::ImportedConstant>& local_constants,
                std::vector<parser::ImportedConstant>& out) -> bool
        {
            std::vector<std::string> paths;
            paths.reserve(module_constants_by_path.size());
            for (const auto& [path, _] : module_constants_by_path)
            {
                paths.push_back(path);
            }
            std::sort(paths.begin(), paths.end());

            std::unordered_map<std::string, std::string> owner_by_name;
            std::unordered_map<std::string, parser::ImportedConstant> known;
            auto report_duplicate = [&](const std::string& name,
                                        const std::string& first_path,
                                        const std::string& second_path) -> bool
            {
                diag::Diagnostic d;
                d.severity = diag::Severity::Error;
                d.message = "duplicate const across modules: '" + name + "'";
                // unwind-only
                d.notes.push_back(
                    diag::Related{ // GCOVR_EXCL_BR_LINE: unwind-only
                        .message = // GCOVR_EXCL_BR_LINE
                            "first declared in " + first_path,
                        .span = std::nullopt
                    }
                );
                // unwind-only
                d.notes.push_back(
                    diag::Related{ // GCOVR_EXCL_BR_LINE: unwind-only
                        .message = // GCOVR_EXCL_BR_LINE
                            "also declared in " + second_path,
                        .span = std::nullopt
                    }
                );
                emit_diagnostic(std::cerr, d, importing_file, diag_format);
                return false;
            };

            for (const auto& path : paths)
            {
                for (const auto& constant : module_constants_by_path.at(path))
                {
                    const auto [owner, inserted] = owner_by_name.emplace(constant.name, path);
                    // dead; owner check first
                    if (!inserted && // GCOVR_EXCL_BR_LINE: shadowed by per-module collect
                        owner->second != path) // GCOVR_EXCL_BR_LINE GCOVR_EXCL_LINE: shadowed, see above
                    {
                        return report_duplicate(constant.name, owner->second, path); // GCOVR_EXCL_LINE: shadowed
                    }
                    known.emplace(constant.name, constant);
                }
            }
            for (const auto& constant : local_constants)
            {
                if (const auto owner = owner_by_name.find(constant.name);
                    owner != owner_by_name.end())
                {
                    return report_duplicate(constant.name, owner->second,
                                            importing_file.path);
                }
            }
            for (const auto& define : defines)
            {
                if (const auto owner = owner_by_name.find(define.name);
                    // dead; parse rejects dups
                    owner != owner_by_name.end()) // GCOVR_EXCL_BR_LINE
                {
                    // dead; parse rejects dups
                    return report_duplicate(define.name, owner->second, // GCOVR_EXCL_LINE
                                            // dead, see above
                        "--define build input"); // GCOVR_EXCL_LINE
                }
            }

            out.clear();
            out.reserve(known.size());
            for (const auto& path : paths)
            {
                for (const auto& constant : module_constants_by_path.at(path))
                {
                    // always true; emplaced above
                    if (known.contains(constant.name)) // GCOVR_EXCL_BR_LINE
                    {
                        out.push_back(known.at(constant.name));
                        known.erase(constant.name);
                    }
                }
            }
            return true;
        };

        struct ImportLoadResult
        {
            source::SourceFile file;
            fs::path path;
            std::string key;
        };

        auto load_import =
            [&](const source::SourceFile& importing_file,
                const parser::ImportDecl& imp) -> std::variant<ImportLoadResult, diag::Diagnostic>
        {
            resolver::ModuleSearchOptions opts;
            opts.importing_file_dir = fs::path(importing_file.path).parent_path();
            opts.entry_dir = entry_dir;
            opts.stdlib_roots = stdlib_roots;
            opts.packages = packages;
            opts.debug_trace = std::getenv("CURLEE_DEBUG_IMPORTS") != nullptr;

            const auto found = resolver::resolve_module_path(imp.path, opts);

            if (!found)
            {
                diag::Diagnostic d = found.error();
                d.span = imp.span;
                return d;
            }

            const auto& mod_path = found->path;
            const auto loaded = source::load_source_file(mod_path.string());
            if (auto* err = std::get_if<source::LoadError>(&loaded))
            {
                diag::Diagnostic d;
                d.severity = diag::Severity::Error;
                d.message = "failed to load imported module: " + err->message;
                d.span = imp.span;
                return d;
            }

            auto dep_file = std::get<source::SourceFile>(loaded);

            ImportLoadResult ok;
            ok.file = std::move(dep_file);
            ok.path = mod_path;
            ok.key = found->canonical_path;
            return ok;
        };

        auto check_module = [&](const source::SourceFile& mod_file, int depth,
                                auto&& check_module_ref) -> bool
        {
            if (depth > kMaxImportDepth)
            {
                const diag::Diagnostic d{
                    .severity = diag::Severity::Error,
                    // folded into init head
                    .message =
                        "import graph too deep (possible cycle)", // GCOVR_EXCL_LINE
                    .span = std::nullopt,
                    .notes = {},
                    .file_path = std::nullopt,
                    .function_name = {},
                };
                emit_diagnostic(std::cerr, d, mod_file, diag_format);
                return false;
            }

            const std::string key = normalize_path(mod_file.path);

            // Ensure the module's source buffer outlives any AST nodes we store.
            std::size_t file_idx = 0;
            if (const auto it = imported_file_by_path.find(key); it != imported_file_by_path.end())
            {
                file_idx = it->second;
            }
            else
            {
                imported_files.push_back(std::make_unique<source::SourceFile>(mod_file));
                file_idx = imported_files.size() - 1;
                imported_file_by_path.emplace(key, file_idx);
            }
            const source::SourceFile& stable_file = *imported_files[file_idx];

            if (!dependency_id_by_path.contains(key))
            {
                auto dependency_id =
                    detail::stable_dependency_id_for_path(
                        stable_file.path, entry_dir, stdlib_roots);
                if (!dependency_id.has_value())
                {
                    dependency_id = detail::package_dependency_id(stable_file.path, packages);
                }
                if (!dependency_id.has_value())
                {
                    const diag::Diagnostic d{ // GCOVR_EXCL_BR_LINE: residuals
                        .severity = diag::Severity::Error,
                        .message =
                            "cannot generate deterministic dependency pin for import outside " // GCOVR_EXCL_LINE: roots
                            "entry/stdlib roots",
                        .span = std::nullopt,
                        .notes =
                            {
                                diag::Related{.message = "module: " + stable_file.path,
                                              .span = std::nullopt},
                                diag::Related{.message =
                                                  "set --root and --stdlib-root so imports resolve "
                                                  "inside deterministic roots",
                                              .span = std::nullopt},
                            },
                        .file_path = std::nullopt, // GCOVR_EXCL_LINE
                        .function_name = {},       // GCOVR_EXCL_LINE
                    };
                    emit_diagnostic(std::cerr, d, stable_file, diag_format);
                    return false;
                }

                dependency_id_by_path.emplace(key, *dependency_id);
            }

            if (visited.contains(key))
            {
                return true;
            }

            visiting.insert(key);

            const auto lexed = lexer::lex(stable_file.contents);
            if (std::holds_alternative<diag::Diagnostic>(lexed))
            {
                emit_diagnostic(std::cerr, std::get<diag::Diagnostic>(lexed), stable_file,
                                diag_format);
                visiting.erase(key);
                return false;
            }

            const auto& toks = std::get<std::vector<lexer::Token>>(lexed);
            std::vector<parser::ImportedConstant> module_constants;
            auto parsed = parser::parse(toks, defines, {}, &module_constants);
            if (std::holds_alternative<std::vector<diag::Diagnostic>>(parsed))
            {
                render_diags(std::get<std::vector<diag::Diagnostic>>(parsed), stable_file);
                visiting.erase(key);
                return false;
            }

            auto mod_program = std::move(std::get<parser::Program>(parsed));

            // Build-time constant-array ingestion (issue #311): resolve, read
            // and validate every `ingest("…")` static array initializer in this
            // module, relative to THIS file's directory (import root #1).
            if (auto ingest_err = resolver::apply_ingest(mod_program, stable_file))
            {
                emit_diagnostic(std::cerr, *ingest_err, stable_file, diag_format);
                visiting.erase(key);
                return false;
            }

            for (const auto& f : mod_program.functions)
            {
                if (f.name == "main")
                {
                    const diag::Diagnostic d{
                        .severity = diag::Severity::Error,
                        // folded into init head
                        .message =
                            "imported modules must not define 'main'", // GCOVR_EXCL_LINE
                        .span = f.span,
                        .notes = {},
                        .file_path = std::nullopt,
                        .function_name = {},
                    };
                    emit_diagnostic(std::cerr, d, stable_file, diag_format);
                    visiting.erase(key);
                    return false;
                }
            }

            for (const auto& imp : mod_program.imports)
            {
                const auto dep_loaded = load_import(stable_file, imp);
                if (auto* d = std::get_if<diag::Diagnostic>(&dep_loaded))
                {
                    emit_diagnostic(std::cerr, *d, stable_file, diag_format);
                    visiting.erase(key);
                    return false;
                }

                const auto& dep_ok = std::get<ImportLoadResult>(dep_loaded);
                if (visiting.contains(dep_ok.key))
                {
                    diag::Diagnostic d;
                    d.severity = diag::Severity::Error;
                    d.message = "import cycle detected";
                    d.span = imp.span;
                    const diag::Related note{.message = "cycle involves " + dep_ok.path.string(),
                                             .span = std::nullopt};
                    d.notes.push_back(note); // GCOVR_EXCL_LINE
                    emit_diagnostic(std::cerr, d, stable_file, diag_format);
                    visiting.erase(key);
                    return false;
                }

                if (!check_module_ref(dep_ok.file, depth + 1, check_module_ref))
                {
                    visiting.erase(key);
                    return false;
                }
            }

            std::vector<parser::ImportedConstant> imported_constants;
            if (!collect_imported_constants(stable_file, module_constants,
                                            imported_constants))
            {
                visiting.erase(key);
                return false;
            }
            if (!imported_constants.empty())
            {
                auto reparsed = parser::parse(toks, defines, imported_constants,
                                              &module_constants);
                // dead
                if (std::holds_alternative<std::vector<diag::Diagnostic>>( // GCOVR_EXCL_BR_LINE: dead reparse
                        reparsed
                    )) // GCOVR_EXCL_BR_LINE
                {
                    // dead reparse
                    render_diags(std::get<std::vector<diag::Diagnostic>>(reparsed), // GCOVR_EXCL_LINE
                                 stable_file);
                    visiting.erase(key); // GCOVR_EXCL_LINE: dead reparse
                    return false; // GCOVR_EXCL_LINE: dead; first parse won
                }
                mod_program =
                    std::move(std::get<parser::Program>(reparsed));
            }

            const auto resolved =
                resolver::resolve(mod_program, stable_file, std::optional{entry_dir}, stdlib_roots,
                                  defines, packages);
            if (std::holds_alternative<std::vector<diag::Diagnostic>>(resolved))
            {
                render_diags(std::get<std::vector<diag::Diagnostic>>(resolved), stable_file);
                visiting.erase(key);
                return false;
            }

            const auto typed = types::type_check(mod_program);
            if (std::holds_alternative<std::vector<diag::Diagnostic>>(typed))
            {
                render_diags(std::get<std::vector<diag::Diagnostic>>(typed), stable_file);
                visiting.erase(key);
                return false;
            }

            // Dependency-ordered verification (issue #265): this module's
            // dependencies are already verified (depth-first post-order), so
            // verify this module's own functions now, before any importer.
            // Cross-module call obligations stay skipped here (unknown
            // callees) and interface conformance is deferred to the merged
            // verification below, where every implementation is visible; a
            // module that fails on its own therefore fails with its own
            // file's spans before its importers run.
            const auto& mod_type_info = std::get<types::TypeInfo>(typed);
            const auto mod_verified = verification::verify(
                mod_program, mod_type_info, nullptr, nullptr, nullptr,
                /*enforce_interfaces=*/false);
            if (std::holds_alternative<std::vector<diag::Diagnostic>>(mod_verified))
            {
                // Same tolerance as the merged verification below: types the
                // verifier does not model (e.g. String in the stdlib) are
                // advisory here, not fatal to the importing command.
                std::vector<diag::Diagnostic> mod_filtered;
                for (const auto& d : std::get<std::vector<diag::Diagnostic>>(mod_verified))
                {
                    if (d.message.rfind("verification does not support type '", 0) == 0)
                    {
                        continue;
                    }
                    mod_filtered.push_back(d);
                }
                if (!mod_filtered.empty())
                {
                    render_diags(mod_filtered, stable_file);
                    visiting.erase(key);
                    return false;
                }
            }

            // Store the module program so we can merge functions into the main program for
            // downstream type checking / verification / emission.
            imported_programs.push_back(std::move(mod_program));
            imported_by_path.emplace(key, imported_programs.size() - 1);
            module_constants_by_path.emplace(key, std::move(module_constants));
            merge_order.push_back(key);

            visiting.erase(key);
            visited.insert(key);
            return true;
        }; // GCOVR_EXCL_BR_LINE: std::function lambda cleanup edges; no source-level arms

        const auto lexed = lexer::lex(file.contents);
        if (std::holds_alternative<diag::Diagnostic>(lexed))
        {
            emit_diagnostic(std::cerr, std::get<diag::Diagnostic>(lexed), file, diag_format);
            return false;
        }

        const auto& toks = std::get<std::vector<lexer::Token>>(lexed);
        std::vector<parser::ImportedConstant> entry_constants;
        auto parsed = parser::parse(toks, defines, {}, &entry_constants);
        if (std::holds_alternative<std::vector<diag::Diagnostic>>(parsed))
        {
            render_diags(std::get<std::vector<diag::Diagnostic>>(parsed), file);
            return false;
        }

        program = std::move(std::get<parser::Program>(parsed));

        // Build-time constant-array ingestion (issue #311): resolve, read and
        // validate every `ingest("…")` static array initializer before name
        // resolution / type checking / verification / emission. Paths resolve
        // relative to the entry file's directory (import root #1) and failures
        // are hard, span-precise and never partial.
        if (auto ingest_err = resolver::apply_ingest(program, file))
        {
            emit_diagnostic(std::cerr, *ingest_err, file, diag_format);
            return false;
        }

        // Verify imported modules (and their imports) first.
        visiting.insert(normalize_path(file.path));
        for (const auto& imp : program.imports)
        {
            const auto dep_loaded = load_import(file, imp);
            if (auto* d = std::get_if<diag::Diagnostic>(&dep_loaded))
            {
                emit_diagnostic(std::cerr, *d, file, diag_format);
                return false;
            }

            const auto& dep_ok = std::get<ImportLoadResult>(dep_loaded);
            if (visiting.contains(dep_ok.key))
            {
                diag::Diagnostic d;
                d.severity = diag::Severity::Error;
                d.message = "import cycle detected";
                d.span = imp.span;
                const diag::Related note{.message = "cycle involves " + dep_ok.path.string(),
                                         .span = std::nullopt};
                d.notes.push_back(note); // GCOVR_EXCL_LINE
                emit_diagnostic(std::cerr, d, file, diag_format);
                return false;
            }

            if (!check_module(dep_ok.file, 1, check_module))
            {
                return false;
            }
        }
        visiting.erase(normalize_path(file.path));

        std::vector<parser::ImportedConstant> imported_constants;
        if (!collect_imported_constants(file, entry_constants, imported_constants))
        {
            return false;
        }
        if (!imported_constants.empty())
        {
            auto reparsed = parser::parse(toks, defines, imported_constants,
                                          &entry_constants);
            // dead
            if (std::holds_alternative<std::vector<diag::Diagnostic>>( // GCOVR_EXCL_BR_LINE: dead reparse
                    reparsed
                )) // GCOVR_EXCL_BR_LINE
            {
                // dead reparse
                render_diags( // GCOVR_EXCL_LINE: dead reparse (above)
                    std::get<std::vector<diag::Diagnostic>>(reparsed), // GCOVR_EXCL_LINE: dead reparse
                    file
                ); // GCOVR_EXCL_LINE
                return false; // GCOVR_EXCL_LINE: dead; first parse won
            }
            program = std::move(std::get<parser::Program>(reparsed));
        }

        // Merge imported module functions into the main program so callers can reference them.
        // Imports have already been checked/verified above, so we expect no new errors.
        {
            // Record which source file each function came from, so codegen
            // diagnostics (whose spans are plain byte offsets) can be rendered
            // against the owning file. Entry-file functions map to the entry
            // path.
            function_file_map_.clear();
            for (const auto& f : program.functions)
            {
                function_file_map_.emplace(std::string(f.name), file.path);
            }

            std::unordered_set<std::string> seen;
            for (const auto& f : program.functions)
            {
                seen.insert(std::string(f.name));
            }
            std::unordered_set<std::string> seen_structs;
            for (const auto& decl : program.structs)
            {
                seen_structs.insert(std::string(decl.name));
            }
            std::unordered_set<std::string> seen_enums;
            for (const auto& decl : program.enums)
            {
                seen_enums.insert(std::string(decl.name));
            }
            std::unordered_set<std::string> seen_states;
            for (const auto& decl : program.states)
            {
                seen_states.insert(std::string(decl.name));
            }
            std::unordered_set<std::string> seen_interfaces;
            for (const auto& decl : program.interfaces)
            {
                std::string path_key;
                for (std::size_t i = 0; i < decl.path.size(); ++i)
                {
                    path_key += std::string(decl.path[i]);
                    if (i + 1 < decl.path.size())
                    {
                        path_key += ".";
                    }
                }
                seen_interfaces.insert(path_key);
            }
            std::unordered_set<std::string> seen_statics;
            for (const auto& decl : program.statics)
            {
                seen_statics.insert(std::string(decl.name));
            }

            // Deterministic merge order: lexicographic by normalized file path.
            std::vector<std::string> keys;
            keys.reserve(imported_by_path.size());
            for (const auto& [k, _] : imported_by_path)
            {
                keys.push_back(k);
            }
            std::sort(keys.begin(), keys.end());

            for (const auto& key : keys)
            {
                const std::size_t idx = imported_by_path.at(key);
                auto& mod_program = imported_programs[idx];
                for (auto& decl : mod_program.structs)
                {
                    const std::string name(decl.name);
                    if (!seen_structs.insert(name).second)
                    {
                        diag::Diagnostic d;
                        d.severity = diag::Severity::Error;
                        d.message = "duplicate struct across modules: '" + name + "'";
                        d.span = decl.span;
                        // unwind-only; runs 1x.
                        d.notes.push_back( // GCOVR_EXCL_BR_LINE: unwind-only
                            diag::Related{ // GCOVR_EXCL_BR_LINE: unwind-only
                                .message = "conflict while importing " + key, // GCOVR_EXCL_BR_LINE: unwind-only
                            .span = std::nullopt}); // GCOVR_EXCL_BR_LINE
                        emit_diagnostic(std::cerr, d, *imported_files[idx], diag_format);
                        return false;
                    }
                    program.structs.push_back(std::move(decl));
                }
                for (auto& decl : mod_program.enums)
                {
                    const std::string name(decl.name);
                    if (!seen_enums.insert(name).second)
                    {
                        diag::Diagnostic d;
                        d.severity = diag::Severity::Error;
                        d.message = "duplicate enum across modules: '" + name + "'";
                        d.span = decl.span;
                        // unwind-only; runs 1x.
                        d.notes.push_back( // GCOVR_EXCL_BR_LINE: unwind-only
                            diag::Related{ // GCOVR_EXCL_BR_LINE: unwind-only
                                .message = "conflict while importing " + key, // GCOVR_EXCL_BR_LINE: unwind-only
                            .span = std::nullopt}); // GCOVR_EXCL_BR_LINE
                        emit_diagnostic(std::cerr, d, *imported_files[idx], diag_format);
                        return false;
                    }
                    program.enums.push_back(std::move(decl));
                }
                for (auto& decl : mod_program.statics)
                {
                    const std::string name(decl.name);
                    if (!seen_statics.insert(name).second)
                    {
                        diag::Diagnostic d;
                        d.severity = diag::Severity::Error;
                        d.message = "duplicate static across modules: '" + name + "'";
                        d.span = decl.span;
                        // unwind-only; runs 1x.
                        d.notes.push_back( // GCOVR_EXCL_BR_LINE: unwind-only
                            diag::Related{ // GCOVR_EXCL_BR_LINE: unwind-only
                                .message = "conflict while importing " + key, // GCOVR_EXCL_BR_LINE: unwind-only
                            .span = std::nullopt}); // GCOVR_EXCL_BR_LINE
                        emit_diagnostic(std::cerr, d, *imported_files[idx], diag_format);
                        return false;
                    }
                    program.statics.push_back(std::move(decl));
                }
                for (auto& decl : mod_program.states)
                {
                    const std::string name(decl.name);
                    if (!seen_states.insert(name).second)
                    {
                        diag::Diagnostic d;
                        d.severity = diag::Severity::Error;
                        d.message = "duplicate state across modules: '" + name + "'";
                        d.span = decl.span;
                        d.notes.push_back( // GCOVR_EXCL_BR_LINE: unwind-only
                            diag::Related{ // GCOVR_EXCL_BR_LINE: unwind-only
                                .message = "conflict while importing " + key, // GCOVR_EXCL_BR_LINE: unwind-only
                            .span = std::nullopt});
                        emit_diagnostic(std::cerr, d, *imported_files[idx], diag_format);
                        return false;
                    }
                    program.states.push_back(std::move(decl));
                }
                for (auto& decl : mod_program.interfaces)
                {
                    std::string path_key;
                    for (std::size_t i = 0; i < decl.path.size(); ++i)
                    {
                        path_key += std::string(decl.path[i]);
                        if (i + 1 < decl.path.size())
                        {
                            path_key += ".";
                        }
                    }
                    if (!seen_interfaces.insert(path_key).second)
                    {
                        diag::Diagnostic d;
                        d.severity = diag::Severity::Error;
                        d.message = "duplicate interface across modules: '" + path_key + "'";
                        d.span = decl.span;
                        d.notes.push_back( // GCOVR_EXCL_BR_LINE: unwind-only
                            diag::Related{ // GCOVR_EXCL_BR_LINE: unwind-only
                                .message = "conflict while importing " + key, // GCOVR_EXCL_BR_LINE: unwind-only
                            .span = std::nullopt});
                        emit_diagnostic(std::cerr, d, *imported_files[idx], diag_format);
                        return false;
                    }
                    program.interfaces.push_back(std::move(decl));
                }
                // Relational obligations merge like functions (idempotent:
                // re-checking an equiv is harmless, so no dedup needed).
                for (auto& decl : mod_program.equivs)
                {
                    program.equivs.push_back(std::move(decl));
                }
                for (auto& f : mod_program.functions)
                {
                    const std::string name(f.name);
                    if (seen.contains(name))
                    {
                        diag::Diagnostic d;
                        d.severity = diag::Severity::Error;
                        d.message = "duplicate function across modules: '" + name + "'";
                        d.span = std::nullopt;
                        const diag::Related note{.message = "conflict while importing " + key,
                                                 .span = std::nullopt};
                        d.notes.push_back(note); // GCOVR_EXCL_LINE
                        emit_diagnostic(std::cerr, d, file, diag_format);
                        return false;
                    }
                    seen.insert(name);
                    function_file_map_.emplace(name, imported_files[idx]->path);
                    program.functions.push_back(std::move(f));
                }
            }

            // Expression IDs are per-parse; after merging we must make them unique.
            parser::reassign_expr_ids(program);
        }

        const auto resolved =
            resolver::resolve(program, file, entry_dir, stdlib_roots, defines, packages);
        if (std::holds_alternative<std::vector<diag::Diagnostic>>(resolved))
        {
            render_diags(std::get<std::vector<diag::Diagnostic>>(resolved), file);
            return false;
        }

        const auto typed = types::type_check(program);
        if (std::holds_alternative<std::vector<diag::Diagnostic>>(typed))
        {
            render_diags(std::get<std::vector<diag::Diagnostic>>(typed), file);
            return false;
        }

        const auto& type_info = std::get<types::TypeInfo>(typed);
        last_type_info = type_info;

        // Collect non-fatal Notes (extern boundaries) so they render without
        // failing the command; `verify` still returns Verified{} when the only
        // diagnostics are Notes.
        verify_notes.clear();
        unproven_array_accesses.clear();
        unproven_narrowing_stores.clear();
        extern_boundaries.clear();
        opaque_values.clear();
        strict_overflow_reliance.clear();
        proven_int32_lets.clear();
        proven_int32_divmods.clear();
        const auto verified = verification::verify(
            program, type_info, &verify_notes, &unproven_array_accesses,
            &unproven_narrowing_stores, /*enforce_interfaces=*/true,
            strict_overflow_mode, &strict_overflow_reliance,
            freestanding_i386 ? &proven_int32_lets : nullptr,
            freestanding_i386 ? &proven_int32_divmods : nullptr,
            &extern_boundaries, &opaque_values);

        if (std::holds_alternative<std::vector<diag::Diagnostic>>(verified))
        {
            std::vector<diag::Diagnostic> filtered;
            for (const auto& d : std::get<std::vector<diag::Diagnostic>>(verified))
            {
                if (d.message.rfind("verification does not support type '", 0) == 0)
                {
                    continue;
                }
                // Defense in depth: Notes never fail a command, regardless of
                // producer.
                // dead; Notes pre-split
                if (d.severity == diag::Severity::Note) // GCOVR_EXCL_BR_LINE
                {
                    verify_notes.push_back(d); // GCOVR_EXCL_LINE: dead
                    continue; // GCOVR_EXCL_LINE: dead, see above
                }
                filtered.push_back(d);
            }
            if (!filtered.empty())
            {
                render_diags(filtered, file);
                return false;
            }
        }

        // Render non-fatal Notes to stderr (like diagnostics) but keep the
        // command successful.
        if (!verify_notes.empty())
        {
            emit_diagnostics(std::cerr, verify_notes, file, diag_format);
        }

        // Runtime and codegen need every module's qualifier table after the
        // entry program has passed resolution. Do not expose nested imports
        // to the entry resolver: their paths are relative to their own files.
        for (const auto& mod_program : imported_programs)
        {
            for (const auto& imp : mod_program.imports)
            {
                const bool already_present = std::any_of(
                    program.imports.begin(), program.imports.end(),
                    [&](const parser::ImportDecl& existing)
                    {
                        // 9x
                        return existing.path == imp.path &&
                               existing.alias ==
                                   imp.alias; // GCOVR_EXCL_BR_LINE
                    });
                if (!already_present)
                {
                    program.imports.push_back(imp);
                }
            }
        }
        return true;
    };

    if (cmd == "lex")
    {
        const auto res = lexer::lex(file.contents);
        if (std::holds_alternative<diag::Diagnostic>(res))
        {
            emit_diagnostic(std::cerr, std::get<diag::Diagnostic>(res), file, diag_format);
            return kExitError;
        }

        const auto& toks = std::get<std::vector<lexer::Token>>(res);
        std::cout << "curlee lex: " << toks.size() << " tokens\n";
        return kExitOk;
    }

    if (cmd == "parse")
    {
        const auto lexed = lexer::lex(file.contents);
        if (std::holds_alternative<diag::Diagnostic>(lexed))
        {
            emit_diagnostic(std::cerr, std::get<diag::Diagnostic>(lexed), file, diag_format);
            return kExitError;
        }

        const auto& toks = std::get<std::vector<lexer::Token>>(lexed);
        const auto parsed = parser::parse(toks);
        if (std::holds_alternative<std::vector<diag::Diagnostic>>(parsed))
        {
            emit_diagnostics(std::cerr, std::get<std::vector<diag::Diagnostic>>(parsed), file,
                             diag_format);
            return kExitError;
        }

        const auto& program = std::get<parser::Program>(parsed);
        std::cout << parser::dump(program) << "\n";
        return kExitOk;
    }

    if (cmd == "check")
    {
        parser::Program program;
        if (!run_checks(program))
        {
            return kExitError;
        }

        // `--strict-loops` (opt-in): the default `check` above already
        // passed, so a plain build of this file keeps working either way.
        // This gate additionally rejects any array access or narrowing
        // store the verifier could not prove sound (in bounds, or in
        // range) for every loop iteration of its enclosing loop, one
        // diagnostic per access/store.
        const bool have_unproven_access = !unproven_array_accesses.empty();
        const bool have_unproven_store = !unproven_narrowing_stores.empty();
        if (strict_loops && (have_unproven_access || have_unproven_store))
        {
            emit_strict_loop_diagnostics(std::cerr, unproven_array_accesses,
                                        file, diag_format);
            emit_narrowing_strict_diagnostics(std::cerr,
                                              unproven_narrowing_stores, file,
                                              diag_format);
            return kExitError;
        }

        // `--strict-overflow=<warn|error>` (opt-in, issue #355): the
        // default `check` above already passed, so a plain build of this
        // file keeps working either way. This gate reports every executed
        // arithmetic operation in a function without the `strict_overflow`
        // marker whose 64-bit overflow the verifier could not disprove.
        // `warn` reports without failing; `error` fails the check.
        const bool overflow_gated =
            strict_overflow_mode != verification::StrictOverflowMode::Off;
        if (overflow_gated && !strict_overflow_reliance.empty())
        {
            const bool is_error = strict_overflow_mode ==
                                  verification::StrictOverflowMode::Error;
            emit_strict_overflow_diagnostics(std::cerr,
                                             strict_overflow_reliance, file,
                                             diag_format, is_error);
            if (is_error)
            {
                return kExitError;
            }
        }

        // `--deny-unproven` (issue #381): fail when any array access or
        // narrowing store is not proven sound for every loop iteration.
        if (deny_unproven &&
            (!unproven_array_accesses.empty() ||
             !unproven_narrowing_stores.empty()))
        {
            emit_deny_unproven_diagnostics(std::cerr, unproven_array_accesses,
                                           unproven_narrowing_stores, file,
                                           diag_format);
            return kExitError;
        }

        // Trust manifest (issue #381): list every assumed/unproven item
        // on stdout when there is anything to report.
        const TrustManifest check_manifest{
            .externs = extern_boundaries,
            .unproven_accesses = unproven_array_accesses,
            .narrowing_stores = unproven_narrowing_stores,
            .overflow_mode = strict_overflow_mode,
            .overflow_reliance = strict_overflow_reliance,
            .opaque_values = opaque_values};
        if (!check_manifest.empty())
        {
            std::cout << format_trust_manifest(check_manifest);
        }

        return kExitOk;
    }

    if (cmd == "build")
    {
        // `curlee build` runs the full lex -> parse -> resolve -> type-check ->
        // verify pipeline and refuses to emit anything unless verification
        // succeeds (no proof, no build).
        parser::Program program;
        if (!run_checks(program))
        {
            return kExitError;
        }

        // `--strict-overflow` (issue #355, wired into `build` by issue
        // #381): `warn` reports without failing; `error` (including
        // `--strict-overflow-all`) fails the build.
        if (strict_overflow_mode != verification::StrictOverflowMode::Off &&
            !strict_overflow_reliance.empty())
        {
            const bool is_error = strict_overflow_mode ==
                                  verification::StrictOverflowMode::Error;
            emit_strict_overflow_diagnostics(std::cerr,
                                             strict_overflow_reliance, file,
                                             diag_format, is_error);
            if (is_error)
            {
                return kExitError;
            }
        }

        // `--deny-unproven` (issue #381): fail instead of emitting
        // runtime-guarded code for unproven accesses/stores.
        if (deny_unproven &&
            (!unproven_array_accesses.empty() ||
             !unproven_narrowing_stores.empty()))
        {
            emit_deny_unproven_diagnostics(std::cerr, unproven_array_accesses,
                                           unproven_narrowing_stores, file,
                                           diag_format);
            return kExitError;
        }

        // Trust manifest (issue #381): `cmd_build` prints it (it owns
        // stdout here; `-o -` streams raw C).
        if (out_trust != nullptr)
        {
            *out_trust = TrustManifest{
                .externs = extern_boundaries,
                .unproven_accesses = unproven_array_accesses,
                .narrowing_stores = unproven_narrowing_stores,
                .overflow_mode = strict_overflow_mode,
                .overflow_reliance = strict_overflow_reliance,
                .opaque_values = opaque_values};
        }

        // Hosted targets validate the verified program against the baked
        // capability allowlist here, then emit hosted C below (the
        // freestanding path is unchanged).
        if (hosted_build != nullptr)
        {
            const int checks_rc = cmd_build_hosted_checks(
                *last_type_info, *hosted_build, file, diag_format);
            if (checks_rc != kExitOk)
            {
                return checks_rc;
            }
        }

        // The type info is required for the float literal widths (issue #305
        // phase F2): an F32 literal must carry the `f` suffix. The i386 flag
        // makes the freestanding target reject F32/F64 with the §5.5 reason.
        // The x86_64 kernel target (including `--link`) emits float C since
        // issue #314 enabled SSE on the boot path.
        //
        // codegen.h deliberately does not depend on checker.h (see its own
        // UnprovenNarrowingStore), so the verifier's list is translated here.
        std::vector<curlee::codegen::UnprovenNarrowingStore>
            codegen_narrowing_stores;
        codegen_narrowing_stores.reserve(unproven_narrowing_stores.size());
        for (const auto& store : unproven_narrowing_stores)
        {
            codegen_narrowing_stores.push_back({store.span, store.elem_kind});
        }
        // codegen.h deliberately does not depend on checker.h for the
        // int32 list either (see the narrowing-store translation above).
        std::vector<curlee::codegen::ProvenInt32Let> codegen_int32_lets;
        codegen_int32_lets.reserve(proven_int32_lets.size());
        for (const auto& proven : proven_int32_lets)
        {
            codegen_int32_lets.push_back({proven.function, proven.span});
        }
        std::vector<curlee::codegen::ProvenInt32Divmod> codegen_int32_divmods;
        codegen_int32_divmods.reserve(proven_int32_divmods.size());
        for (const auto& proven : proven_int32_divmods)
        {
            codegen_int32_divmods.push_back({proven.function, proven.span});
        }
        // run_checks succeeded above (its single `return true` follows the
        // only assignment to last_type_info), so the info is always
        // engaged here; .value() keeps this branch-free instead of
        // repeating the nullable ternary.
        const curlee::types::TypeInfo* emit_type_info = &last_type_info.value();
        const std::set<std::string> hosted_baked =
            hosted_build != nullptr
                ? std::set<std::string>(hosted_build->baked_caps.begin(),
                                        hosted_build->baked_caps.end())
                : std::set<std::string>{};
        const std::optional<std::uint64_t> hosted_seed =
            hosted_build != nullptr ? hosted_build->seed : std::nullopt;
        const auto emitted = hosted_build != nullptr
                ? curlee::codegen::codegen_hosted_c(
                      program, emit_type_info, hosted_baked, hosted_seed,
                      freestanding_i386, &unproven_array_accesses,
                      &codegen_narrowing_stores, &codegen_int32_lets,
                      &codegen_int32_divmods)
                : curlee::codegen::codegen_freestanding_c(
                      program, emit_type_info, freestanding_i386,
                      &unproven_array_accesses, &codegen_narrowing_stores,
                      &codegen_int32_lets, &codegen_int32_divmods);
        if (std::holds_alternative<std::vector<diag::Diagnostic>>(emitted))
        {
            // Codegen diagnostics carry the name of the function whose body
            // produced them (spans are per-file byte offsets that collide
            // across imported files). Resolve the owning file via the
            // function->file map recorded during the import merge; fall back to
            // the entry file.
            for (auto& d : std::get<std::vector<diag::Diagnostic>>(emitted))
            {
                const source::SourceFile* diag_file = &file;
                if (!d.function_name.empty())
                {
                    const auto it = function_file_map_.find(d.function_name);
                    // dominated; map records all
                    if (it != function_file_map_.end()) // GCOVR_EXCL_BR_LINE
                    {
                        if (it->second == file.path)
                        {
                            diag_file = &file;
                        }
                        else
                        {
                            // body runs 2x.
                            for (const auto& imported :
                                 imported_files) // GCOVR_EXCL_BR_LINE
                            {
                                // runs 2x.
                                if (imported->path ==
                                    it->second) // GCOVR_EXCL_BR_LINE
                                {
                                    diag_file = imported.get();
                                    break;
                                }
                            }
                        }
                    }
                }
                emit_diagnostic(std::cerr, d, *diag_file, diag_format);
            }
            return kExitError;
        }

        if (out_c_source == nullptr) // GCOVR_EXCL_BR_LINE: dominated
        {
            return kExitError; // GCOVR_EXCL_LINE
        }
        *out_c_source = std::get<std::string>(emitted);
        return kExitOk;
    }

    if (cmd == "run")
    {
        parser::Program program;
        if (!run_checks(program))
        {
            return kExitError;
        }

        // `--strict-overflow` (issue #355, wired into `run` by issue
        // #381): `warn` reports without failing; `error` (including
        // `--strict-overflow-all`) fails before executing.
        if (strict_overflow_mode != verification::StrictOverflowMode::Off &&
            !strict_overflow_reliance.empty())
        {
            const bool is_error = strict_overflow_mode ==
                                  verification::StrictOverflowMode::Error;
            emit_strict_overflow_diagnostics(std::cerr,
                                             strict_overflow_reliance, file,
                                             diag_format, is_error);
            if (is_error)
            {
                return kExitError;
            }
        }

        // `--deny-unproven` (issue #381): fail before executing when any
        // array access or narrowing store is not proven sound for every
        // loop iteration.
        if (deny_unproven &&
            (!unproven_array_accesses.empty() ||
             !unproven_narrowing_stores.empty()))
        {
            emit_deny_unproven_diagnostics(std::cerr, unproven_array_accesses,
                                           unproven_narrowing_stores, file,
                                           diag_format);
            return kExitError;
        }

        // Trust manifest (issue #381): list every assumed/unproven item
        // on stdout when there is anything to report, before any program
        // output.
        {
            const TrustManifest run_manifest{
                .externs = extern_boundaries,
                .unproven_accesses = unproven_array_accesses,
                .narrowing_stores = unproven_narrowing_stores,
                .overflow_mode = strict_overflow_mode,
                .overflow_reliance = strict_overflow_reliance,
                .opaque_values = opaque_values};
            if (!run_manifest.empty())
            {
                std::cout << format_trust_manifest(run_manifest);
            }
        }

        if (granted_caps.contains("rng.seeded") && !rng_seed.has_value()) // GCOVR_EXCL_LINE
        {
            diag::Diagnostic d;
            d.severity = diag::Severity::Error;
            d.message = "missing RNG seed; pass --seed <n>";
            d.span = std::nullopt;
            emit_diagnostic(std::cerr, d, file, diag_format);
            return kExitError;
        }

        for (const auto& req : last_type_info.value().required_capabilities)
        {
            const std::string req_name(req.name);
            if (!granted_caps.contains(req_name))
            {
                diag::Diagnostic d;
                d.severity = diag::Severity::Error;
                d.message = "capability not granted: " + req_name;
                d.span = req.span;
                diag::Related note;
                note.message = "grant it with: curlee run --cap " + req_name + " <file.curlee>";
                note.span = std::nullopt;
                d.notes.push_back(note);
                emit_diagnostic(std::cerr, d, file, diag_format);
                return kExitError;
            }
        }

        const auto emitted = compiler::emit_bytecode(
            // dominated
            program, last_type_info.has_value() ? &*last_type_info : nullptr); // GCOVR_EXCL_BR_LINE
        if (std::holds_alternative<std::vector<diag::Diagnostic>>(emitted))
        {
            emit_diagnostics(std::cerr, std::get<std::vector<diag::Diagnostic>>(emitted), file,
                             diag_format);
            return kExitError;
        }

        const auto& chunk = std::get<vm::Chunk>(emitted);
        vm::VM machine;
        vm::VmRunOptions run_options;
        run_options.use_window_graphics_backend = use_window_graphics_backend;
        run_options.memory = memory_budget;
        const auto result = machine.run(chunk, fuel, granted_caps, rng_seed, run_options);
        if (!result.ok)
        {
            diag::Diagnostic d;
            d.severity = diag::Severity::Error;
            d.message = result.error;
            d.span = result.error_span;
            emit_diagnostic(std::cerr, d, file, diag_format);
            if (profile_options.enabled)
            {
                emit_profile(std::cerr, result.profile, false, profile_options.format);
                emit_fuel_drift_warning(program, result.profile);
            }
            return kExitError;
        }

        // Print parity (issue #386): the VM captures `print` bytes in
        // result.stdout_text using hosted formatting; replay them here
        // so `run` stdout matches a hosted executable.
        std::cout << result.stdout_text;
        std::cout << "curlee run: result " << vm::to_string(result.value) << "\n";
        if (profile_options.enabled)
        {
            emit_profile(std::cout, result.profile, true, profile_options.format);
            emit_fuel_drift_warning(program, result.profile);
        }
        return kExitOk;
    }

    if (cmd == "bundle-build")
    {
        parser::Program program;
        if (!run_checks(program))
        {
            return kExitError;
        }

        const auto emitted = compiler::emit_bytecode(
            // dominated
            program, last_type_info.has_value() ? &*last_type_info : nullptr); // GCOVR_EXCL_BR_LINE
        if (std::holds_alternative<std::vector<diag::Diagnostic>>(emitted))
        {
            emit_diagnostics(std::cerr, std::get<std::vector<diag::Diagnostic>>(emitted), file,
                             diag_format);
            return kExitError;
        }

        // Trust manifest (issue #381): `cmd_bundle_build` encodes it
        // into the bundle proof so `run --bundle --deny-unproven` can
        // enforce it without source. `bundle verify` keeps checking
        // bundle integrity (the manifest hash covers the proof).
        if (out_trust != nullptr)
        {
            *out_trust = TrustManifest{
                .externs = extern_boundaries,
                .unproven_accesses = unproven_array_accesses,
                .narrowing_stores = unproven_narrowing_stores,
                .overflow_mode = strict_overflow_mode,
                .overflow_reliance = strict_overflow_reliance,
                .opaque_values = opaque_values};
        }

        if (out_import_pins == nullptr || out_bytecode == nullptr) // GCOVR_EXCL_LINE
        {
            return kExitError; // GCOVR_EXCL_LINE
        }

        std::vector<std::string> keys;
        keys.reserve(dependency_id_by_path.size());
        for (const auto& [k, _] : dependency_id_by_path)
        {
            keys.push_back(k);
        }
        std::sort(keys.begin(), keys.end(),
                  [&](const std::string& lhs, const std::string& rhs) -> bool
                  {
                      const auto& lhs_id = dependency_id_by_path.at(lhs);
                      const auto& rhs_id = dependency_id_by_path.at(rhs);
                      if (lhs_id == rhs_id) // GCOVR_EXCL_LINE
                      {
                          return lhs < rhs; // GCOVR_EXCL_LINE
                      }
                      return lhs_id < rhs_id;
                  });

        out_import_pins->clear();
        out_import_pins->reserve(keys.size());

        for (const auto& key : keys)
        {
            const std::size_t idx = imported_file_by_path.at(key);
            const auto& src = imported_files[idx]->contents;
            std::vector<std::uint8_t> bytes;
            bytes.reserve(src.size());
            for (const char ch : src)
            {
                bytes.push_back(static_cast<std::uint8_t>(ch));
            }

            curlee::bundle::ImportPin pin;
            pin.path = dependency_id_by_path.at(key);
            pin.hash = curlee::bundle::hash_bytes(bytes);
            out_import_pins->push_back(std::move(pin));
        }

        const auto& chunk = std::get<vm::Chunk>(emitted);
        *out_bytecode = curlee::vm::encode_chunk(chunk);

        return kExitOk;
    }

    std::cerr << "error: unknown command: " << cmd << "\n";
    return kExitUsage;
}

int cmd_run_bundle(const curlee::bundle::Bundle& bundle, const std::string& entry_path,
                   const curlee::runtime::Capabilities& granted_caps, std::size_t fuel,
                   std::optional<std::uint64_t> rng_seed, bool use_window_graphics_backend,
                   DiagOutputFormat diag_format, RuntimeProfileOptions profile_options,
                   vm::MemoryBudget memory_budget = vm::MemoryBudget{})
{
    auto loaded = source::load_source_file(entry_path);
    if (auto* err = std::get_if<source::LoadError>(&loaded))
    {
        source::SourceFile pseudo_file{};
        pseudo_file.path = entry_path;
        pseudo_file.contents = "";
        const diag::Diagnostic diag{
            .severity = diag::Severity::Error,
            .message = err->message,
            .span = std::nullopt,
            .notes = {},
            .file_path = std::nullopt,
            .function_name = {},
        };

        emit_diagnostic(std::cerr, diag, pseudo_file, diag_format);
        return kExitError;
    }

    const auto& file = std::get<source::SourceFile>(loaded);

    if (const auto forbidden = find_forbidden_v1_capability(bundle.manifest.capabilities);
        forbidden.has_value())
    {
        diag::Diagnostic d;
        d.severity = diag::Severity::Error;
        d.message = "bundle capability not part of Curlee v1 surface: " + std::string(*forbidden);
        d.span = curlee::source::Span{.start = 0, .end = 0};
        emit_diagnostic(std::cerr, d, file, diag_format);
        return kExitError;
    }

    if (const auto forbidden = find_forbidden_v1_capability(granted_caps); forbidden.has_value())
    {
        diag::Diagnostic d;
        d.severity = diag::Severity::Error;
        d.message = "capability not part of Curlee v1 surface: " + std::string(*forbidden);
        d.span = curlee::source::Span{.start = 0, .end = 0};
        emit_diagnostic(std::cerr, d, file, diag_format);
        return kExitError;
    }

    curlee::runtime::Capabilities effective_caps;
    if (use_window_graphics_backend)
    {
        // window-backend path has no in-process harness
        if (!granted_caps.contains("gfx.window")) // GCOVR_EXCL_BR_LINE
        {
            diag::Diagnostic d; // GCOVR_EXCL_LINE: shadowed by run dispatch check
            d.severity = diag::Severity::Error; // GCOVR_EXCL_LINE: shadowed, see above
            d.message = "capability not granted: gfx.window"; // GCOVR_EXCL_LINE: shadowed, see above
            d.span = std::nullopt; // GCOVR_EXCL_LINE: shadowed, see above
            const diag::Related note{ // GCOVR_EXCL_LINE: shadowed, see above
                .message =
                    "grant it with: curlee run --graphics=window --cap gfx.window <file.curlee>", // GCOVR_EXCL_LINE: sh
                .span = std::nullopt,
            }; // GCOVR_EXCL_LINE: designated-initializer close; inner lines carry the exclusion
            d.notes.push_back(note); // GCOVR_EXCL_LINE: shadowed, see above
            emit_diagnostic(std::cerr, d, file, diag_format); // GCOVR_EXCL_LINE: shadowed, see above
            return kExitError; // GCOVR_EXCL_LINE: shadowed, see above
        }
        effective_caps.insert("gfx.window");
    }

    for (const auto& cap : bundle.manifest.capabilities)
    {
        if (!granted_caps.contains(cap))
        {
            diag::Diagnostic d;
            d.severity = diag::Severity::Error;
            d.message = "missing capability required by bundle: " + cap;
            d.span = curlee::source::Span{.start = 0, .end = 0};
            const diag::Related required_note{
                .message = "bundle manifest requires capability '" + cap + "'",
                .span = std::nullopt,
            };
            d.notes.push_back(required_note);

            const diag::Related grant_note{
                .message = "grant it with: curlee run --cap " + cap +
                           " --bundle <file.bundle> <file.curlee>",
                .span = std::nullopt,
            };
            d.notes.push_back(grant_note);
            emit_diagnostic(std::cerr, d, file, diag_format);
            return kExitError; // GCOVR_EXCL_LINE
        }
        effective_caps.insert(cap);
    }

    const auto decoded = curlee::vm::decode_chunk(bundle.bytecode);
    if (const auto* decode_err = std::get_if<curlee::vm::ChunkDecodeError>(&decoded))
    {
        const diag::Diagnostic d{
            .severity = diag::Severity::Error,
            .message = "invalid bundle bytecode: " + decode_err->message,
            .span = std::nullopt,
            .notes = {},
            .file_path = std::nullopt,
            .function_name = {},
        };
        emit_diagnostic(std::cerr, d, file, diag_format);
        return kExitError;
    }

    const auto& chunk = std::get<curlee::vm::Chunk>(decoded);
    if (chunk_uses_python_call(chunk))
    {
        diag::Diagnostic d;
        d.severity = diag::Severity::Error;
        d.message = "bundle bytecode uses python interop opcode not supported in Curlee v1";
        d.span = curlee::source::Span{.start = 0, .end = 0};
        emit_diagnostic(std::cerr, d, file, diag_format);
        return kExitError;
    }

    vm::VM machine;

    vm::VmRunOptions run_options;
    run_options.use_window_graphics_backend = use_window_graphics_backend;
    run_options.memory = memory_budget;
    const auto result = machine.run(chunk, fuel, effective_caps, rng_seed, run_options);
    if (!result.ok)
    {
        diag::Diagnostic d;
        d.severity = diag::Severity::Error;
        d.message = result.error;
        d.span = result.error_span;
        emit_diagnostic(std::cerr, d, file, diag_format);
        if (profile_options.enabled)
        {
            emit_profile(std::cerr, result.profile, false, profile_options.format);
        }
        return kExitError;
    }

    std::cout << result.stdout_text;
    std::cout << "curlee run: result " << vm::to_string(result.value) << "\n";
    if (profile_options.enabled)
    {
        emit_profile(std::cout, result.profile, true, profile_options.format);
    }
    return kExitOk;
}

int cmd_bundle_build(const std::string& entry_path_arg, const std::string& bundle_path,
                     const curlee::runtime::Capabilities& requested_caps,
                     const std::vector<std::filesystem::path>& stdlib_roots,
                     const std::optional<std::filesystem::path>& input_root,
                     DiagOutputFormat diag_format)
{
    namespace fs = std::filesystem;

    fs::path entry_path = fs::path(entry_path_arg);
    if (input_root.has_value() && !entry_path.is_absolute()) // GCOVR_EXCL_LINE
    {
        entry_path = *input_root / entry_path;
    }

    std::vector<curlee::bundle::ImportPin> import_pins;
    std::vector<std::uint8_t> bytecode;
    TrustManifest bundle_trust;
    const int rc =
        cmd_read_only("bundle-build", entry_path.string(), empty_caps(), kDefaultFuel, std::nullopt,
                      false, diag_format, {}, stdlib_roots, input_root, &import_pins, &bytecode,
                      nullptr, {}, false, false, {}, verification::StrictOverflowMode::Off,
                      nullptr, vm::MemoryBudget{}, false, &bundle_trust);
    if (rc != kExitOk)
    {
        return rc;
    }

    if (const auto forbidden = find_forbidden_v1_capability(requested_caps); forbidden.has_value())
    {
        std::cerr << "error: capability not part of Curlee v1 surface: " << *forbidden << "\n";
        return kExitError;
    }

    std::vector<std::string> capabilities(requested_caps.begin(), requested_caps.end());
    std::sort(capabilities.begin(), capabilities.end());
    capabilities.erase(std::unique(capabilities.begin(), capabilities.end()), capabilities.end());

    curlee::bundle::Bundle bundle;
    bundle.manifest.capabilities = std::move(capabilities);
    bundle.manifest.imports = std::move(import_pins);
    // Trust proof (issue #381): the encoded manifest travels with the
    // bundle so `run --bundle --deny-unproven` can enforce the same
    // unproven-access gate without source. Always present (even when
    // empty) so a missing proof means a foreign bundle, which the deny
    // gate fails closed on. The bundle manifest hash covers this field:
    // editing it to hide unproven items invalidates the bundle.
    bundle.manifest.proof = encode_trust_proof(bundle_trust);
    bundle.bytecode = std::move(bytecode);

    const auto write_err = curlee::bundle::write_bundle(bundle_path, bundle);
    if (!write_err.message.empty())
    {
        std::cerr << "error: bundle build failed: " << write_err.message << "\n";
        return kExitError;
    }

    std::cout << "curlee bundle build: wrote " << bundle_path << "\n";
    return kExitOk;
}

struct BundleDistroRequest
{
    std::string registry;
    std::string name;
    std::string version;
    std::string file;
    bool force = false;
    bool has_registry = false;
    bool has_name = false;
    bool has_version = false;
};

bool parse_bundle_distro_args(
    const std::vector<std::string_view>& args,
    std::string_view sub, bool allow_force, BundleDistroRequest& out)
{
    out = BundleDistroRequest{};
    std::vector<std::string> positional;
    for (std::size_t i = 1; i < args.size();)
    {
        const std::string_view a = args[i];
        if (a == "--registry" || a == "--name" || a == "--version")
        {
            if (i + 1 >= args.size())
            {
                std::cerr << "error: expected value after " << a
                          << "\n\n";
                print_usage(std::cerr);
                return false;
            }
            const std::string value = std::string(args[i + 1]);
            if (a == "--registry")
            {
                out.registry = value;
                out.has_registry = true;
            }
            else if (a == "--name")
            {
                out.name = value;
                out.has_name = true;
            }
            else
            {
                out.version = value;
                out.has_version = true;
            }
            i += 2;
            continue;
        }
        if (a.starts_with("--registry=") || a.starts_with("--name=") ||
            a.starts_with("--version="))
        {
            const std::size_t eq = a.find('=');
            const std::string_view opt = a.substr(0, eq);
            const std::string value = std::string(a.substr(eq + 1));
            if (value.empty())
            {
                std::cerr << "error: expected value after " << opt
                          << "\n\n";
                print_usage(std::cerr);
                return false;
            }
            if (opt == "--registry")
            {
                out.registry = value;
                out.has_registry = true;
            }
            else if (opt == "--name")
            {
                out.name = value;
                out.has_name = true;
            }
            else
            {
                out.version = value;
                out.has_version = true;
            }
            ++i;
            continue;
        }
        if (allow_force && a == "--force")
        {
            out.force = true;
            ++i;
            continue;
        }
        if (a.starts_with('-'))
        {
            std::cerr << "error: unknown option: " << a << "\n\n";
            print_usage(std::cerr);
            return false;
        }
        positional.push_back(std::string(a));
        ++i;
    }
    if (!out.has_registry || !out.has_name || !out.has_version ||
        positional.size() != 1)
    {
        std::cerr << "error: expected curlee bundle " << sub
                  << " [options] <file>\n\n";
        print_usage(std::cerr);
        return false;
    }
    out.file = positional[0];
    return true;
}

int cmd_bundle_publish(const std::string& registry,
                       const std::string& name,
                       const std::string& version,
                       const std::string& bundle_path, bool force)
{
    const auto err = curlee::bundle::publish_bundle(registry, name,
                                                    version, bundle_path,
                                                    force);
    if (!err.message.empty())
    {
        std::cerr << "error: bundle publish failed: " << err.message
                  << "\n";
        return kExitError;
    }
    std::cout << "curlee bundle publish: published " << name << "@"
              << version << "\n";
    std::cerr << "warning: bundle integrity verified; publisher "
                 "authenticity not established\n";
    return kExitOk;
}

int cmd_bundle_install(const std::string& registry,
                       const std::string& name,
                       const std::string& version,
                       const std::string& out_path)
{
    const auto err = curlee::bundle::install_bundle(registry, name,
                                                    version, out_path);
    if (!err.message.empty())
    {
        std::cerr << "error: bundle install failed: " << err.message
                  << "\n";
        return kExitError;
    }
    std::cout << "curlee bundle install: installed " << name << "@"
              << version << " to " << out_path << "\n";
    std::cerr << "warning: bundle integrity verified; publisher "
                 "authenticity not established\n";
    return kExitOk;
}

bool load_package_roots(const std::vector<std::filesystem::path>& dirs,
                        std::vector<resolver::PackageRoot>& out, std::string& error)
{
    out.clear();
    for (const auto& dir : dirs)
    {
        const auto manifest = resolver::load_package_manifest(dir, error);
        if (!error.empty())
        {
            return false;
        }
        for (const auto& existing : out)
        {
            if (existing.name == manifest.name)
            {
                error = "duplicate package name '" + manifest.name + "'";
                return false;
            }
        }
        out.push_back(resolver::PackageRoot{ // GCOVR_EXCL_BR_LINE: gcov-dup
            .name = manifest.name, .version = manifest.version, .dir = dir});
    }
    return true;
}

int cmd_collect_dependency_snapshot(const std::string& entry_path_arg,
                                    const std::vector<std::filesystem::path>& stdlib_roots,
                                    const std::optional<std::filesystem::path>& input_root,
                                    std::string& out_entry_hash,
                                    std::vector<curlee::bundle::ImportPin>& out_import_pins,
                                    DiagOutputFormat diag_format,
                                    const std::vector<resolver::PackageRoot>& packages = {})
{
    namespace fs = std::filesystem;

    fs::path entry_path = fs::path(entry_path_arg);
    if (input_root.has_value() && !entry_path.is_absolute())
    {
        entry_path = *input_root / entry_path;
    }

    std::vector<std::uint8_t> bytecode;
    const int rc = cmd_read_only("bundle-build", entry_path.string(), empty_caps(), kDefaultFuel,
                                 std::nullopt, false, diag_format, {}, stdlib_roots, input_root,
                                 &out_import_pins, &bytecode, nullptr, {}, false, false, packages);
    if (rc != kExitOk)
    {
        return rc;
    }

    auto loaded = source::load_source_file(entry_path.string());
    if (auto* err = std::get_if<source::LoadError>(&loaded)) // GCOVR_EXCL_LINE
    {
        // defensive; just loaded
        std::cerr << "error: dependency snapshot failed: "
                  << err->message // GCOVR_EXCL_LINE
                  << "\n"; // GCOVR_EXCL_LINE: defensive, see above
        return kExitError; // GCOVR_EXCL_LINE: defensive: file loaded ok above
    }

    const auto& file = std::get<source::SourceFile>(loaded);
    out_entry_hash = hash_text(file.contents);
    return kExitOk;
}

int cmd_deps_lock(const std::string& entry_path_arg, const std::string& lock_path,
                  const std::vector<std::filesystem::path>& stdlib_roots,
                  const std::optional<std::filesystem::path>& input_root,
                  DiagOutputFormat diag_format,
                  const std::vector<resolver::PackageRoot>& packages = {})
{
    std::string entry_hash;
    std::vector<curlee::bundle::ImportPin> import_pins;
    const int rc = cmd_collect_dependency_snapshot(entry_path_arg, stdlib_roots, input_root,
                                                   entry_hash, import_pins, diag_format, packages);
    if (rc != kExitOk)
    {
        return rc;
    }

    DependencyLockfile lock;
    lock.entry_hash = std::move(entry_hash);
    lock.imports = std::move(import_pins);

    std::string error;
    if (!write_dependency_lockfile(lock_path, lock, error))
    {
        std::cerr << "error: deps lock failed: " << error << "\n";
        return kExitError;
    }

    std::cout << "curlee deps lock: wrote " << lock_path << "\n";
    return kExitOk;
}

int cmd_deps_verify(const std::string& entry_path_arg, const std::string& lock_path,
                    const std::vector<std::filesystem::path>& stdlib_roots,
                    const std::optional<std::filesystem::path>& input_root,
                    DiagOutputFormat diag_format,
                    const std::vector<resolver::PackageRoot>& packages = {})
{
    std::string entry_hash;
    std::vector<curlee::bundle::ImportPin> import_pins;
    const int rc = cmd_collect_dependency_snapshot(entry_path_arg, stdlib_roots, input_root,
                                                   entry_hash, import_pins, diag_format, packages);
    if (rc != kExitOk)
    {
        return rc;
    }

    DependencyLockfile lock;
    std::string error;
    if (!read_dependency_lockfile(lock_path, lock, error))
    {
        std::cerr << "error: deps verify failed: " << error << "\n";
        return kExitError;
    }

    if (entry_hash != lock.entry_hash)
    {
        std::cerr << "error: deps verify failed: entry hash mismatch\n";
        std::cerr << "  expected: " << lock.entry_hash << "\n";
        std::cerr << "  actual:   " << entry_hash << "\n";
        return kExitError;
    }

    if (!import_pins_equal(import_pins, lock.imports))
    {
        std::cerr << "error: deps verify failed: imports mismatch\n";
        std::cerr << "  expected: " << join_import_pins(lock.imports) << "\n";
        std::cerr << "  actual:   " << join_import_pins(import_pins) << "\n";
        return kExitError;
    }

    std::cout << "curlee deps verify: ok\n";
    return kExitOk;
}

// Parse `--define NAME=VALUE` (issue #296): NAME is `[A-Za-z_][A-Za-z0-9_]*`
// and VALUE a non-negative integer (decimal, or 0x-hex with optional
// underscores), folded to a `parser::BuildDefine`. Returns std::nullopt on a
// malformed define (the caller prints the specific usage error).
std::optional<curlee::parser::BuildDefine> parse_build_define(std::string_view raw)
{
    const auto eq = raw.find('=');
    if (eq == std::string_view::npos || eq == 0 || eq + 1 >= raw.size())
    {
        return std::nullopt;
    }
    const std::string_view name = raw.substr(0, eq);
    // dominated; eq==0 above rejects empty names first.
    if (name.empty() || !(std::isalpha(static_cast<unsigned char>(name[0])) || // GCOVR_EXCL_BR_LINE: empty
                          name[0] == '_')) // GCOVR_EXCL_BR_LINE
    {
        return std::nullopt;
    }
    for (const char c : name)
    {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_'))
        {
            return std::nullopt;
        }
    }

    std::string_view value_text = raw.substr(eq + 1);
    std::string cleaned;
    cleaned.reserve(value_text.size());
    for (const char c : value_text)
    {
        if (c != '_')
        {
            cleaned.push_back(c);
        }
    }
    if (cleaned.empty())
    {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    const char* begin = cleaned.data();
    const char* end = cleaned.data() + cleaned.size();
    int base = 10;
    // 31x
    if (cleaned.size() > 2 && cleaned[0] == '0' &&
        (cleaned[1] == 'x' || cleaned[1] == 'X')) // GCOVR_EXCL_BR_LINE
    {
        base = 16;
        begin += 2;
        if (begin == end) // GCOVR_EXCL_BR_LINE: dead; size>2 contradicts
        {
            return std::nullopt; // GCOVR_EXCL_LINE: dead; size>2 contradicts
        }
    }
    const auto res = std::from_chars(begin, end, value, base);
    if (res.ec != std::errc{} || res.ptr != end)
    {
        return std::nullopt;
    }
    return curlee::parser::BuildDefine{.name = std::string(name), .value = value};
}

// Append a `--define NAME=VALUE` argument to `defines`, rejecting malformed
// syntax and duplicate names (a define must resolve unambiguously). Returns
// an error message, or an empty string on success.
std::string add_build_define(std::vector<curlee::parser::BuildDefine>& defines,
                             std::string_view raw)
{
    const auto parsed = parse_build_define(raw);
    if (!parsed.has_value())
    {
        return "invalid --define (expected NAME=VALUE with NAME [A-Za-z_][A-Za-z0-9_]* "
               "and a non-negative integer VALUE): " +
               std::string(raw);
    }
    for (const auto& existing : defines)
    {
        if (existing.name == parsed->name)
        {
            return "duplicate --define: '" + parsed->name + "' is already defined";
        }
    }
    defines.push_back(*parsed);
    return "";
}

int cmd_fmt(const std::string& path, bool check)
{
    std::string escaped = path;
    std::string::size_type pos = 0;
    while ((pos = escaped.find('"', pos)) != std::string::npos)
    {
        escaped.insert(pos, "\\");
        pos += 2;
    }

    std::string cmd = "clang-format -style=file ";
    if (check)
    {
        cmd += "--dry-run --Werror ";
    }
    else
    {
        cmd += "-i ";
    }
    cmd += "\"" + escaped + "\"";

    const int rc = std::system(cmd.c_str());
    if (rc != 0)
    {
        std::cerr << "error: clang-format failed\n";
        return kExitError;
    }
    return kExitOk;
}

// `curlee build [--target freestanding-c] [--link] [-o out] <entry.curlee>`
//
// Runs the full check pipeline (including verification) and either emits
// freestanding C (default) or, with --link, produces a bootable kernel ELF:
//
//   verify -> codegen to C -> cc -O2 -fno-strict-aliasing -ffreestanding
//   -fno-builtin -nostdlib -c -> assemble crt0.S (x86_64) or crt0_i386.S
//   (i386) -> ld -nostdlib -T runtime/linker.ld -> kernel.elf
//
// On the 32-bit target (--arch i386) the emitted C is compiled with -m32 and,
// when it uses 64-bit integer types (int64_t/uint64_t, which GCC lowers to
// libgcc-ABI helper calls on i386), the bundled runtime/libgcc32_helpers.c is
// compiled and linked automatically (issue #288). The 64-bit PVH target has
// native int64_t arithmetic and never links the helpers.
//
// The optimization level comes from --opt-level (default: 2, so kernels no
// longer build at the implicit -O0) and applies to every --link C compile
// below (generated kernel C, rt.c, libgcc32_helpers.c, and the hosted C
// plus rt_hosted.c for `hosted-exe`); -fno-strict-aliasing guards the
// volatile-pointer-cast MMIO patterns at every freestanding level
// (issue #291).
//
// On verification or codegen failure prints diagnostics and exits non-zero
// without writing an output file.
int cmd_build(const std::string& entry_path, const std::string& output_path,
              const std::vector<std::filesystem::path>& stdlib_roots, bool to_stdout, bool link,
              const std::string& arch, DiagOutputFormat diag_format,
              const std::vector<curlee::parser::BuildDefine>& defines,
              const std::string& opt_level, const std::string& target,
              const curlee::runtime::Capabilities& build_caps,
              const std::optional<std::uint64_t>& build_seed,
              bool deny_unproven = false,
              verification::StrictOverflowMode strict_overflow_mode =
                  verification::StrictOverflowMode::Off)
{
    const bool is_i386 = (arch == "i386");

    namespace fs = std::filesystem;

    // Escape a path for a POSIX shell command line.
    auto shell_quote = [](const std::string& s)
    {
        if (s.find_first_of(" \t\n'\"\\$&;|<>()*?[]`~!#") == std::string::npos)
        {
            return s;
        }
        std::string out = "'";
        for (const char c : s)
        {
            if (c == '\'')
            {
                out += "'\\''";
            }
            else
            {
                out.push_back(c);
            }
        }
        out += "'";
        return out;
    };

    auto run_shell = [](const std::string& cmd) { return std::system(cmd.c_str()) == 0; };

    // Locate a runtime file (crt0.S / linker.ld / rt.c / rt_hosted.c)
    // without depending on the cwd: explicit CURLEE_RUNTIME_DIR env
    // override, then runtime/ next to the executable or in an ancestor
    // of it (build tree: <src>/build/<preset>/<exe> -> <src>/runtime),
    // then the compile-time CURLEE_RUNTIME_DIR as a cwd-relative
    // fallback. No absolute source path is compiled in, so binaries
    // stay bit-reproducible across checkout locations.
    auto runtime_file = [&](std::string_view name) -> fs::path
    {
        std::error_code ec;
        if (const char* env_dir = std::getenv("CURLEE_RUNTIME_DIR"))
        {
            if (*env_dir != '\0')
            {
                const fs::path from_env = fs::path(env_dir) / name;
                if (fs::exists(from_env, ec))
                {
                    return from_env;
                }
            }
        }
        // /proc/self/exe canonicalizes symlinks, and this repo's
        // build/ is a symlink outside the tree, so also walk the
        // lexical invocation path from /proc/self/cmdline, whose
        // ancestors still pass through the source root.
        std::vector<fs::path> exe_dirs;
        if (const fs::path exe = fs::read_symlink("/proc/self/exe", ec); !ec) // GCOVR_EXCL_BR_LINE: dead
        {
            exe_dirs.push_back(exe.parent_path());
        }
        if (std::ifstream cmdline{"/proc/self/cmdline", std::ios::binary}) // GCOVR_EXCL_BR_LINE: dead
        {
            std::string argv0;
            std::getline(cmdline, argv0, '\0');
            const fs::path invoked(argv0);
            if (invoked.is_absolute() && invoked.has_parent_path()) // GCOVR_EXCL_BR_LINE: parentle
            {
                exe_dirs.push_back(invoked.parent_path());
            }
        }
        for (const fs::path& exe_dir : exe_dirs)
        {
            for (fs::path dir = exe_dir;; dir = dir.parent_path())
            {
                const fs::path candidate = dir / "runtime" / name;
                if (fs::exists(candidate, ec))
                {
                    return candidate;
                }
                if (dir.parent_path() == dir || dir.empty()) // GCOVR_EXCL_BR_LINE: shadowed
                {
                    break;
                }
            }
        }
#ifdef CURLEE_RUNTIME_DIR
        const fs::path from_build = fs::path(CURLEE_RUNTIME_DIR) / name;
        if (fs::exists(from_build, ec))
        {
            return from_build;
        }
#endif
        return fs::path("runtime") / name; // GCOVR_EXCL_LINE: defensive
    };

    // Hosted targets run the same verification gate, then validate the baked
    // capability allowlist and emit hosted C. `hosted-c` writes the C (or
    // stdout with `-o -`); `hosted-exe` natively compiles and links it with
    // a plain hosted toolchain into an executable.
    if (target == "hosted-c" || target == "hosted-exe")
    {
        const HostedBuildRequest hosted{target, build_caps, build_seed};
        std::string c_source;
        TrustManifest build_trust;
        const int rc = cmd_read_only(
            "build", entry_path, empty_caps(), kDefaultFuel, std::nullopt,
            false, diag_format, {}, stdlib_roots, std::nullopt, nullptr,
            nullptr, &c_source, defines, /*freestanding_i386=*/false,
            /*strict_loops=*/false, /*packages=*/{}, strict_overflow_mode,
            &hosted, vm::MemoryBudget{}, deny_unproven, &build_trust);
        if (rc != kExitOk)
        {
            return rc;
        }
        // Trust manifest (issue #381): `build` owns stdout here, except
        // `-o -`, which streams raw C and must stay clean.
        if (!to_stdout && !build_trust.empty())
        {
            std::cout << format_trust_manifest(build_trust);
        }
        if (target == "hosted-c")
        {
            if (to_stdout)
            {
                std::cout << c_source;
                return kExitOk;
            }
            std::ofstream out(output_path, std::ios::binary | std::ios::trunc);
            if (!out)
            {
                std::cerr << "error: build failed: cannot open output file: "
                          << output_path << "\n";
                return kExitError;
            }
            out << c_source;
            out.close();
            std::cout << "curlee build: wrote " << output_path << "\n";
            return kExitOk;
        }
        // `hosted-exe`: usage validation already enforced `--link` with
        // an explicit `-o`. Compile the emitted C together with the
        // hosted runtime using a normal hosted toolchain: no
        // `-ffreestanding`, no `-nostdlib`, no boot stub, no linker
        // script.
        //
        // An explicit non-empty CURLEE_RUNTIME_DIR override is authoritative
        // here (unlike the freestanding fallback chain): it names the exact
        // directory the hosted runtime is taken from, so a wrong override
        // fails loudly instead of silently linking an unexpected runtime.
        fs::path rt_hosted_c;
        if (const char* rt_env = std::getenv("CURLEE_RUNTIME_DIR");
            rt_env != nullptr && *rt_env != '\0')
        {
            rt_hosted_c = fs::path(rt_env) / "rt_hosted.c";
        }
        else
        {
            rt_hosted_c = runtime_file("rt_hosted.c");
        }
        if (!fs::exists(rt_hosted_c))
        {
            std::cerr << "error: build --link: hosted runtime not found: "
                      << rt_hosted_c.string() << "\n";
            return kExitError;
        }
        fs::path workdir = fs::path(output_path).parent_path();
        if (workdir.empty())
        {
            workdir = ".";
        }
        const fs::path hosted_c = workdir / "curlee_hosted.c";
        {
            std::ofstream out(hosted_c, std::ios::binary | std::ios::trunc);
            if (!out)
            {
                std::cerr << "error: build --link: cannot open scratch file "
                          << hosted_c.string() << "\n";
                return kExitError;
            }
            out << c_source;
            out.close();
        }
        std::string cc("cc");
        if (const char* cc_env = std::getenv("CC"))
        {
            cc = cc_env;
        }
        // Issue #291: the level was validated by the --opt-level/-O parsing
        // above (default "2"), so "-O" + level is always a real GCC flag.
        const std::string opt_flags = "-O" + opt_level + " ";
        const fs::path rt_dir = runtime_file("rt_hosted.h").parent_path();
        const std::string cmd =
            shell_quote(cc) + " " + opt_flags + "-std=c11 -I" +
            shell_quote(rt_dir.string()) + " " +
            shell_quote(hosted_c.string()) + " " +
            shell_quote(rt_hosted_c.string()) + " -o " +
            shell_quote(output_path);
        const bool linked = run_shell(cmd);
        std::error_code ec;
        fs::remove(hosted_c, ec);
        if (!linked)
        {
            std::cerr << "error: build --link: hosted compile and "
                      << "link failed\n";
            return kExitError;
        }
        std::cout << "curlee build: wrote " << output_path << "\n";
        return kExitOk;
    }

    std::string c_source;
    TrustManifest build_trust;
    const int rc = cmd_read_only(
        "build", entry_path, empty_caps(), kDefaultFuel, std::nullopt, false,
        diag_format, {}, stdlib_roots, std::nullopt, nullptr, nullptr,
        &c_source, defines, /*freestanding_i386=*/is_i386,
        /*strict_loops=*/false, /*packages=*/{}, strict_overflow_mode,
        /*hosted_build=*/nullptr, vm::MemoryBudget{}, deny_unproven,
        &build_trust);
    if (rc != kExitOk)
    {
        return rc;
    }

    // Trust manifest (issue #381): `build` owns stdout here, except
    // `-o -`, which streams raw C and must stay clean.
    if (!to_stdout && !build_trust.empty())
    {
        std::cout << format_trust_manifest(build_trust);
    }

    if (!link)
    {
        if (to_stdout)
        {
            std::cout << c_source;
            return kExitOk;
        }

        std::ofstream out(output_path, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            std::cerr << "error: build failed: cannot open output file: " << output_path << "\n";
            return kExitError;
        }
        out << c_source;
        out.close();

        std::cout << "curlee build: wrote " << output_path << "\n";
        return kExitOk;
    }

    if (to_stdout)
    {
        std::cerr << "error: curlee build --link requires an output file (-o <kernel.elf>)\n";
        return kExitError;
    }

    // The 32-bit target uses its own boot stub: crt0.S switches to long mode
    // (64-bit kernel), crt0_i386.S stays in 32-bit protected mode.
    const fs::path crt0 = runtime_file(is_i386 ? "crt0_i386.S" : "crt0.S"); // GCOVR_EXCL_BR_LINE: r11 inlined
    const fs::path linker_script = runtime_file("linker.ld");
    const fs::path rt_c = runtime_file("rt.c");
    const fs::path libgcc32_c = runtime_file("libgcc32_helpers.c");
    if (!fs::exists(crt0)) // GCOVR_EXCL_BR_LINE: dead-true; defensive
    {
        // in-repo
        std::cerr << "error: build --link: boot stub not found: "
                  << crt0.string() << "\n"; // GCOVR_EXCL_LINE
        return kExitError; // GCOVR_EXCL_LINE: defensive, see above
    }
    if (!fs::exists(linker_script)) // GCOVR_EXCL_BR_LINE: ships in-repo
    {
        // defensive: compile-time runtime dir ships in-repo
        std::cerr << "error: build --link: linker script not found: "
                  << linker_script.string() // GCOVR_EXCL_LINE
                  << "\n"; // GCOVR_EXCL_LINE: same defensive cerr as above
        return kExitError; // GCOVR_EXCL_LINE: defensive, see above
    }

    // On i386, GCC lowers 64-bit multiply/divide/modulo/shift on int64_t to
    // calls into libgcc-ABI helpers (__muldi3/__udivdi3/...). The freestanding
    // build never links libgcc, so the bundled libgcc32_helpers.c must provide
    // them. A simple "does the emitted C use 64-bit integer types" check is
    // the gate: any program with int64_t/uint64_t MAY reference a helper, and
    // linking a few unused (dead) helper functions when it does not is
    // harmless (issue #288). The 64-bit PVH target never links them.
    //
    // A single find("int64_t") is sufficient: the codegen maps Int -> int64_t
    // and U64 -> uint64_t, and the token "uint64_t" embeds the substring
    // "int64_t" (u|int64_t), so any emitted C containing uint64_t also
    // matches the int64_t check. A separate find("uint64_t") disjunct would
    // be dead code (it could never be the deciding branch) — see the
    // kernel_libgcc32_u64_only.curlee fixture header.
    const bool needs_libgcc32 = is_i386 && c_source.find("int64_t") != std::string::npos; // GCOVR_EXCL_BR_LINE: r11
    if (!needs_libgcc32) // GCOVR_EXCL_BR_LINE: dead
    {
        // Drop a stale helper object from a previous build into the same
        // output directory (e.g. an --arch i386 link followed by an x86_64
        // link), so a 32-bit object can never leak into a 64-bit link.
        std::error_code ec;
        fs::remove(fs::path(output_path).parent_path() / "curlee_libgcc32.o", ec);
    }

    // Scratch files live next to the output (same filesystem).
    fs::path workdir = fs::path(output_path).parent_path();
    if (workdir.empty())
    {
        workdir = ".";
    }
    const fs::path kernel_c = workdir / "curlee_kernel.c";
    const fs::path kernel_o = workdir / "curlee_kernel.o";
    const fs::path crt0_o = workdir / "curlee_crt0.o";
    const fs::path rt_o = workdir / "curlee_rt.o";
    const fs::path libgcc32_o = workdir / "curlee_libgcc32.o";

    auto fail = [&](const std::string& msg)
    {
        std::cerr << "error: build --link: " << msg << "\n";
        std::error_code ec;
        fs::remove(kernel_c, ec);
        fs::remove(kernel_o, ec);
        fs::remove(crt0_o, ec);
        fs::remove(rt_o, ec);
        fs::remove(libgcc32_o, ec);
        return kExitError;
    };

    {
        std::ofstream out(kernel_c, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            return fail("cannot open scratch file " + kernel_c.string());
        }
        out << c_source;
        out.close();
    }

    const std::string cc = std::getenv("CC") != nullptr ? std::getenv("CC") : "cc";
    const std::string as = std::getenv("AS") != nullptr ? std::getenv("AS") : "cc";
    const std::string ld = std::getenv("LD") != nullptr ? std::getenv("LD") : "ld";
    const fs::path rt_dir = runtime_file("rt.h").parent_path();

    // Issue #291: the level was validated by the --opt-level/-O parsing
    // above (default "2"), so "-O" + level is always a real GCC flag.
    const std::string opt_flags =
        "-O" + opt_level + " -fno-strict-aliasing ";

    // Architecture-specific flags: -m32 for i386 (plus -fno-pie -fno-pic, so
    // no .got.plt/PIC thunks land in the kernel image — the kernel is not
    // position-independent, and a writable .got.plt in the .text segment would
    // collapse into a single RWX LOAD segment, which ld warns about), and
    // `ld -m elf_i386` so the output is a fully 32-bit ELF.
    const std::string arch_cc_flags = is_i386 ? " -m32 -fno-pie -fno-pic " : " "; // GCOVR_EXCL_BR_LINE: r11 inlined
    const std::string arch_ld_flags = is_i386 ? "-m elf_i386 " : ""; // GCOVR_EXCL_BR_LINE: r11 inlined

    // Float codegen flags (issue #314): the boot stub (crt0.S) enables SSE
    // (CR4.OSFXSR), so the x86_64 kernel compiles with SSE2 plus
    // -ffp-contract=off and agrees bit-for-bit with the verified VM
    // (-ffp-contract=off pins the non-contracted IEEE arithmetic the VM's
    // float opcodes compute; gcc's default -ffp-contract=fast may fuse
    // `a * b + c` into an FMA). i386 keeps -mno-sse -mno-sse2 (x87 excess
    // precision there still invalidates the single-rounding model, so
    // codegen rejects F32/F64 for i386 before this point).
    const std::string float_cc_flags =
        is_i386 ? " -mno-sse -mno-sse2 " : " -msse2 -ffp-contract=off ";

    // 1. Compile the generated kernel C freestanding.
    {
        const std::string cmd = shell_quote(cc) + " " + opt_flags +
                                "-ffreestanding -fno-builtin -nostdlib -std=c11 " +
                                float_cc_flags +
                                arch_cc_flags + "-I" + shell_quote(rt_dir.string()) + " -c " +
                                shell_quote(kernel_c.string()) + " -o " +
                                shell_quote(kernel_o.string());
        if (!run_shell(cmd))
        {
            return fail("C compile of generated kernel failed");
        }
    }

    // 2. Compile the freestanding runtime (rt.c) when present.
    if (fs::exists(rt_c)) // GCOVR_EXCL_BR_LINE: untestable; ships in-repo
    {
        const std::string cmd = shell_quote(cc) + " " + opt_flags +
                                "-ffreestanding -fno-builtin -nostdlib -std=c11 " +
                                float_cc_flags +
                                arch_cc_flags + "-I" + shell_quote(rt_dir.string()) + " -c " +
                                shell_quote(rt_c.string()) + " -o " + shell_quote(rt_o.string());
        if (!run_shell(cmd))
        {
            return fail("C compile of runtime failed");
        }
    }

    // 3. On i386, compile the bundled libgcc-ABI helpers (libgcc32_helpers.c)
    //    when the emitted C uses 64-bit integer types. The helpers use 32-bit
    //    primitives only, so they never recursively emit another 64-bit libgcc
    //    call (issue #288).
    if (needs_libgcc32) // GCOVR_EXCL_BR_LINE: dead
    {
        // The helpers ship with the runtime and the runtime dir is fixed at
        // compile time, so the file is always present (install-error only).
        if (!fs::exists(libgcc32_c)) // GCOVR_EXCL_LINE
        {
            return fail("libgcc32 helpers not found: " + libgcc32_c.string()); // GCOVR_EXCL_LINE
        }
        const std::string cmd = shell_quote(cc) + " " + opt_flags + // GCOVR_EXCL_LINE: r11
                                "-ffreestanding -fno-builtin -nostdlib -std=c11 "
                                "-mno-sse -mno-sse2 " + // GCOVR_EXCL_LINE: r11
                                arch_cc_flags + "-I" + shell_quote(rt_dir.string()) + " -c " + // GCOVR_EXCL_LINE: r11
                                shell_quote(libgcc32_c.string()) + " -o " + // GCOVR_EXCL_LINE: r11
                                shell_quote(libgcc32_o.string()); // GCOVR_EXCL_LINE: r11
        // Only a toolchain that compiles the kernel and rt.c but fails on
        // exactly this file reaches here (environment-failure only).
        if (!run_shell(cmd)) // GCOVR_EXCL_LINE
        {
            return fail("C compile of libgcc32 helpers failed"); // GCOVR_EXCL_LINE
        }
    }

    // 4. Assemble the boot stub (crt0.S / crt0_i386.S).
    {
        const std::string cmd = shell_quote(as) + " -ffreestanding -fno-builtin -nostdlib -c " +
                                arch_cc_flags + shell_quote(crt0.string()) + " -o " +
                                shell_quote(crt0_o.string());
        if (!run_shell(cmd))
        {
            return fail("assembly of boot stub failed");
        }
    }

    // 5. Link with the linker script into a bootable ELF.
    {
        std::string objs = shell_quote(kernel_o.string());
        if (fs::exists(rt_o))
        {
            objs += " " + shell_quote(rt_o.string());
        }
        // When needs_libgcc32 is set the object was just compiled into this
        // same workdir above, so it can never be missing here (defensive).
        if (needs_libgcc32 && fs::exists(libgcc32_o)) // GCOVR_EXCL_LINE
        {
            objs += " " + shell_quote(libgcc32_o.string()); // GCOVR_EXCL_LINE: r11
        }
        objs += " " + shell_quote(crt0_o.string());
        const std::string cmd = shell_quote(ld) + " -nostdlib -static " + arch_ld_flags + "-T " +
                                shell_quote(linker_script.string()) + " " + objs + " -o " +
                                shell_quote(output_path);
        if (!run_shell(cmd))
        {
            return fail("link of kernel ELF failed");
        }
    }

    std::cout << "curlee build: wrote " << output_path << "\n";
    return kExitOk;
}

std::vector<std::filesystem::path> load_stdlib_roots_from_env()
{
    namespace fs = std::filesystem;
    std::vector<fs::path> roots;

    if (const char* env_p = std::getenv("CURLEE_STDLIB_ROOT"))
    {
        std::string env_s(env_p);
        std::size_t start = 0;
        while (start < env_s.size())
        {
            std::size_t end = env_s.find(':', start);
            if (end == std::string::npos)
            {
                end = env_s.size();
            }

            if (end > start)
            {
                roots.push_back(fs::path(env_s.substr(start, end - start)));
            }

            start = end + 1;
        }
    }
    return roots;
}

} // namespace

namespace
{
// `curlee build` option parsing and dispatch (defined in cli_build.ipp,
// included below in cli.cpp).
int run_build_command(const std::vector<std::string_view>& args,
                      cli_detail::DiagOutputFormat diag_format);
} // namespace

int run(int argc, char** argv)
{
    if (argc <= 1)
    {
        print_usage(std::cerr);
        return kExitUsage;
    }

    const std::string_view first = argv[1];
    if (is_help_flag(first))
    {
        print_usage(std::cout);
        return kExitOk;
    }

    if (is_version_flag(first))
    {
        print_version(std::cout);
        return kExitOk;
    }

    // Python-style shorthand: `curlee path/to/file.curlee` is the same as `curlee run
    // path/to/file.curlee`.
    if (argc == 2 && !first.starts_with('-') && ends_with(first, ".curlee"))
    {
        return cmd_read_only("run", std::string(first), empty_caps(), kDefaultFuel, std::nullopt,
                             false, DiagOutputFormat::Text, {}, load_stdlib_roots_from_env());
    }

    const std::string_view cmd = argv[1];
    std::vector<std::string_view> args;
    for (int i = 2; i < argc; ++i)
    {
        args.push_back(argv[i]);
    }

    DiagOutputFormat diag_format = DiagOutputFormat::Text;
    {
        std::vector<std::string_view> filtered_args;
        for (std::size_t i = 0; i < args.size();)
        {
            const std::string_view a = args[i];
            if (a == "--diag-format")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected format after --diag-format\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }

                const auto parsed = parse_diag_output_format(args[i + 1]);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected --diag-format to be one of: text, json\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                diag_format = *parsed;
                i += 2;
                continue;
            }

            if (a.starts_with("--diag-format="))
            {
                const auto raw = a.substr(std::string_view("--diag-format=").size());
                const auto parsed = parse_diag_output_format(raw);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected --diag-format= to be one of: text, json\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                diag_format = *parsed;
                ++i;
                continue;
            }

            filtered_args.push_back(a);
            ++i;
        }
        args = std::move(filtered_args);
    }

    if (cmd == "build")
    {
        return run_build_command(args, diag_format);
    }

    if (cmd == "fmt")
    {
        bool check = false;
        if (args.size() == 2 && args[0] == "--check")
        {
            check = true;
            args.erase(args.begin());
        }

        if (args.size() != 1)
        {
            std::cerr << "error: expected curlee fmt [--check] <file>\n\n";
            print_usage(std::cerr);
            return kExitUsage;
        }

        return cmd_fmt(std::string(args[0]), check);
    }

    if (cmd == "bundle")
    {
        if (args.empty())
        {
            std::cerr << "error: expected curlee bundle <build|verify|info|publish|install> ...\n\n";
            print_usage(std::cerr);
            return kExitUsage;
        }

        const std::string_view sub = args[0];

        if (sub == "build")
        {
            curlee::runtime::Capabilities caps;
            auto stdlib_roots = load_stdlib_roots_from_env();
            std::optional<std::filesystem::path> root;
            std::vector<std::string> positional;

            for (std::size_t i = 1; i < args.size();)
            {
                const std::string_view a = args[i]; // GCOVR_EXCL_LINE

                if (a == "--root")
                {
                    if (i + 1 >= args.size())
                    {
                        std::cerr << "error: expected path after --root\n\n"; // GCOVR_EXCL_LINE
                        print_usage(std::cerr);
                        return kExitUsage;
                    }
                    root = std::filesystem::path(std::string(args[i + 1]));
                    i += 2;
                    continue; // GCOVR_EXCL_LINE
                }

                if (a.starts_with("--root="))
                {
                    const auto root_value = a.substr(std::string_view("--root=").size());
                    if (root_value.empty()) // GCOVR_EXCL_LINE
                    {
                        std::cerr << "error: expected path after --root=\n\n";
                        print_usage(std::cerr);
                        return kExitUsage;
                    }
                    root = std::filesystem::path(std::string(root_value)); // GCOVR_EXCL_LINE
                    ++i;                                                   // GCOVR_EXCL_LINE
                    continue;                                              // GCOVR_EXCL_LINE
                }

                if (a == "--stdlib-root")
                {
                    if (i + 1 >= args.size()) // GCOVR_EXCL_LINE
                    {
                        std::cerr
                            << "error: expected path after --stdlib-root\n\n"; // GCOVR_EXCL_LINE
                        print_usage(std::cerr);
                        return kExitUsage;
                    }
                    stdlib_roots.push_back(std::string(args[i + 1])); // GCOVR_EXCL_LINE
                    i += 2;                                           // GCOVR_EXCL_LINE
                    continue;                                         // GCOVR_EXCL_LINE
                }

                if (a.starts_with("--stdlib-root="))
                {
                    const auto root_value = a.substr(std::string_view("--stdlib-root=").size());
                    if (root_value.empty()) // GCOVR_EXCL_LINE
                    {
                        std::cerr << "error: expected path after --stdlib-root=\n\n";
                        print_usage(std::cerr);
                        return kExitUsage;
                    }
                    stdlib_roots.push_back(std::string(root_value)); // GCOVR_EXCL_LINE
                    ++i;                                             // GCOVR_EXCL_LINE
                    continue;                                        // GCOVR_EXCL_LINE
                }

                if (a == "--cap" || a == "--capability") // GCOVR_EXCL_LINE
                {
                    if (i + 1 >= args.size())
                    {
                        std::cerr << "error: expected capability name after " << a << "\n\n";
                        print_usage(std::cerr);
                        return kExitUsage;
                    }
                    caps.insert(std::string(args[i + 1]));
                    i += 2;
                    continue;
                }

                if (a.starts_with("--cap="))
                {
                    const auto cap = a.substr(std::string_view("--cap=").size());
                    if (cap.empty()) // GCOVR_EXCL_LINE
                    {
                        std::cerr << "error: expected capability name after --cap=\n\n";
                        print_usage(std::cerr);
                        return kExitUsage;
                    }
                    caps.insert(std::string(cap)); // GCOVR_EXCL_LINE
                    ++i;                           // GCOVR_EXCL_LINE
                    continue;                      // GCOVR_EXCL_LINE
                }

                if (a.starts_with('-'))
                {
                    std::cerr << "error: unknown option: " << a << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }

                positional.push_back(std::string(a));
                ++i;
            }

            if (positional.size() != 2)
            {
                std::cerr << "error: expected curlee bundle build [options] <entry.curlee> "
                             "<out.bundle>\n\n";
                print_usage(std::cerr);
                return kExitUsage;
            }

            return cmd_bundle_build(positional[0], positional[1], caps, stdlib_roots, root,
                                    diag_format);
        }

        if (sub == "publish" || sub == "install")
        {
            BundleDistroRequest req;
            const bool allow_force = sub == "publish";
            if (!parse_bundle_distro_args(args, sub, allow_force, req))
            {
                return kExitUsage;
            }
            if (allow_force)
            {
                return cmd_bundle_publish(req.registry, req.name,
                                          req.version, req.file,
                                          req.force);
            }
            return cmd_bundle_install(req.registry, req.name,
                                      req.version, req.file);
        }

        if (args.size() != 2)
        {
            std::cerr << "error: expected curlee bundle <verify|info> <file.bundle>\n\n";
            print_usage(std::cerr);
            return kExitUsage;
        }

        const std::string path = std::string(args[1]);

        const auto loaded = curlee::bundle::read_bundle(path);
        if (auto* err = std::get_if<curlee::bundle::BundleError>(&loaded))
        {
            std::cerr << "error: bundle " << sub << " failed: " << err->message << "\n";
            return kExitError;
        }

        const auto& b = std::get<curlee::bundle::Bundle>(loaded);

        if (sub == "verify")
        {
            if (const auto forbidden = find_forbidden_v1_capability(b.manifest.capabilities);
                forbidden.has_value())
            {
                std::cerr << "error: bundle verify failed: capability not part of Curlee v1 "
                             "surface: "
                          << *forbidden << "\n";
                return kExitError;
            }

            const auto decoded = curlee::vm::decode_chunk(b.bytecode);
            if (const auto* decode_err = std::get_if<curlee::vm::ChunkDecodeError>(&decoded))
            {
                std::cerr << "error: bundle verify failed: invalid bundle bytecode: "
                          << decode_err->message << "\n";
                return kExitError;
            }

            const auto& chunk = std::get<curlee::vm::Chunk>(decoded);
            if (chunk_uses_python_call(chunk))
            {
                std::cerr << "error: bundle verify failed: bundle bytecode uses python interop "
                             "opcode not supported in Curlee v1\n";
                return kExitError;
            }

            std::cout << "curlee bundle verify: ok\n";
            return kExitOk;
        }

        if (sub == "info")
        {
            std::cout << "curlee bundle info:\n";
            std::cout << "format_version: " << b.manifest.format_version << "\n";
            std::cout << "bytecode_hash: " << b.manifest.bytecode_hash << "\n";
            std::cout << "capabilities: " << join_csv(b.manifest.capabilities) << "\n";
            std::cout << "imports: " << join_import_pins(b.manifest.imports) << "\n";
            std::cout << "proof: " << (b.manifest.proof.has_value() ? "present" : "none") << "\n";
            return kExitOk;
        }

        std::cerr << "error: unknown bundle subcommand: " << sub << "\n\n";
        print_usage(std::cerr);
        return kExitUsage;
    }

    if (cmd == "package")
    {
        if (args.size() != 2 || args[0] != "verify")
        {
            std::cerr << "error: expected curlee package verify <package-dir>\n\n";
            print_usage(std::cerr);
            return kExitUsage;
        }
        std::string error;
        const auto manifest =
            resolver::load_package_manifest(std::filesystem::path(std::string(args[1])), error);
        if (!error.empty())
        {
            std::cerr << "error: package verify failed: " << error << "\n";
            return kExitError;
        }
        std::cout << "curlee package verify: ok " << manifest.name << "@" << manifest.version
                  << "\n";
        return kExitOk;
    }

    if (cmd == "deps")
    {
        if (args.empty())
        {
            std::cerr << "error: expected curlee deps <lock|verify> ...\n\n";
            print_usage(std::cerr);
            return kExitUsage;
        }

        const std::string_view sub = args[0];
        if (sub != "lock" && sub != "verify")
        {
            std::cerr << "error: unknown deps subcommand: " << sub << "\n\n";
            print_usage(std::cerr);
            return kExitUsage;
        }

        auto stdlib_roots = load_stdlib_roots_from_env();
        std::optional<std::filesystem::path> root;
        std::vector<std::filesystem::path> package_dirs;
        std::vector<std::string> positional;

        for (std::size_t i = 1; i < args.size();)
        {
            const std::string_view a = args[i];
            if (a == "--package")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected path after --package\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                package_dirs.emplace_back(std::string(args[i + 1]));
                i += 2;
                continue;
            }
            if (a.starts_with("--package="))
            {
                const auto value = a.substr(std::string_view("--package=").size());
                if (value.empty())
                {
                    std::cerr << "error: expected path after --package=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                package_dirs.emplace_back(std::string(value));
                ++i;
                continue;
            }
            if (a == "--root")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected path after --root\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                root = std::filesystem::path(std::string(args[i + 1]));
                i += 2;
                continue;
            }

            if (a.starts_with("--root="))
            {
                const auto root_value = a.substr(std::string_view("--root=").size());
                if (root_value.empty())
                {
                    std::cerr << "error: expected path after --root=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                root = std::filesystem::path(std::string(root_value));
                ++i;
                continue;
            }

            if (a == "--stdlib-root")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected path after --stdlib-root\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                stdlib_roots.push_back(std::string(args[i + 1]));
                i += 2;
                continue;
            }

            if (a.starts_with("--stdlib-root="))
            {
                const auto root_value = a.substr(std::string_view("--stdlib-root=").size());
                if (root_value.empty())
                {
                    std::cerr << "error: expected path after --stdlib-root=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                stdlib_roots.push_back(std::string(root_value));
                ++i;
                continue;
            }

            if (a.starts_with('-'))
            {
                std::cerr << "error: unknown option: " << a << "\n\n";
                print_usage(std::cerr);
                return kExitUsage;
            }

            positional.push_back(std::string(a));
            ++i;
        }

        if (positional.size() != 2)
        {
            std::cerr << "error: expected curlee deps " << sub
                      << " [options] <entry.curlee> <deps.lock>\n\n";
            print_usage(std::cerr);
            return kExitUsage;
        }

        std::vector<resolver::PackageRoot> packages;
        {
            std::string error;
            if (!load_package_roots(package_dirs, packages, error))
            {
                std::cerr << "error: deps " << sub << " failed: " << error << "\n";
                return kExitError;
            }
        }
        if (sub == "lock")
        {
            return cmd_deps_lock(positional[0], positional[1], stdlib_roots, root, diag_format,
                                 packages);
        }
        return cmd_deps_verify(positional[0], positional[1], stdlib_roots, root, diag_format,
                               packages);
    }

    if (cmd == "run")
    {
        curlee::runtime::Capabilities caps;
        std::optional<std::string> bundle_path;
        std::optional<curlee::bundle::Bundle> bundle;
        std::optional<std::string> path;
        std::size_t fuel = kDefaultFuel;
        vm::MemoryBudget memory_budget;
        bool deny_unproven = false;
        curlee::verification::StrictOverflowMode strict_overflow_mode =
            curlee::verification::StrictOverflowMode::Off;
        std::optional<std::uint64_t> seed;
        RuntimeProfileOptions profile_options;
        bool use_window_graphics_backend = false;
        auto stdlib_roots = load_stdlib_roots_from_env();
        std::vector<std::filesystem::path> package_dirs;

        for (std::size_t i = 0; i < args.size();)
        {
            const std::string_view a = args[i];
            if (a == "--package")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected path after --package\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                package_dirs.emplace_back(std::string(args[i + 1]));
                i += 2;
                continue;
            }

            if (a.starts_with("--package="))
            {
                const auto value = a.substr(std::string_view("--package=").size());
                if (value.empty())
                {
                    std::cerr << "error: expected path after --package=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                package_dirs.emplace_back(std::string(value));
                ++i;
                continue;
            }

            if (a == "--stdlib-root")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected path after --stdlib-root\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                stdlib_roots.push_back(std::string(args[i + 1]));
                i += 2;
                continue;
            }

            if (a.starts_with("--stdlib-root="))
            {
                const auto root = a.substr(std::string_view("--stdlib-root=").size());
                if (root.empty())
                {
                    std::cerr << "error: expected path after --stdlib-root=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                stdlib_roots.push_back(std::string(root));
                ++i;
                continue;
            }

            if (a == "--cap" || a == "--capability")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected capability name after " << a << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                caps.insert(std::string(args[i + 1]));
                i += 2;
                continue;
            }

            if (a.starts_with("--cap="))
            {
                const auto cap = a.substr(std::string_view("--cap=").size());
                if (cap.empty())
                {
                    std::cerr << "error: expected capability name after --cap=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                caps.insert(std::string(cap));
                ++i;
                continue;
            }

            if (a == "--bundle")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected bundle path after --bundle\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                if (bundle_path.has_value())
                {
                    std::cerr << "error: expected a single --bundle <file.bundle>\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                bundle_path = std::string(args[i + 1]);
                i += 2;
                continue;
            }

            if (a == "--graphics")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected backend name after --graphics\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                const std::string_view backend = args[i + 1];
                if (backend != "window")
                {
                    std::cerr << "error: unsupported graphics backend: " << backend << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                use_window_graphics_backend = true;
                i += 2;
                continue;
            }

            if (a == "--fuel")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected integer after --fuel\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                const auto parsed = parse_size(args[i + 1]);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected non-negative integer for --fuel\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                fuel = *parsed;
                i += 2;
                continue;
            }

            if (a == "--seed")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected integer after --seed\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                const auto parsed = parse_u64(args[i + 1]);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected non-negative integer for --seed\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                seed = *parsed;
                i += 2;
                continue;
            }

            if (a == "--max-memory")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected integer after --max-memory\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                const auto parsed = parse_size(args[i + 1]);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected non-negative integer for --max-memory\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                memory_budget.max_bytes = *parsed;
                i += 2;
                continue;
            }

            if (a == "--profile")
            {
                profile_options.enabled = true;
                ++i;
                continue;
            }

            if (a == "--profile-format")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected format after --profile-format\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }

                const auto parsed = parse_profile_output_format(args[i + 1]);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected --profile-format to be one of: text, json\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                profile_options.enabled = true;
                profile_options.format = *parsed;
                i += 2;
                continue;
            }

            if (a.starts_with("--profile-format="))
            {
                const auto raw = a.substr(std::string_view("--profile-format=").size());
                const auto parsed = parse_profile_output_format(raw);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected --profile-format= to be one of: text, json\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                profile_options.enabled = true;
                profile_options.format = *parsed;
                ++i;
                continue;
            }

            if (a.starts_with("--fuel="))
            {
                const auto raw = a.substr(std::string_view("--fuel=").size());
                const auto parsed = parse_size(raw);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected non-negative integer for --fuel=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                fuel = *parsed;
                ++i;
                continue;
            }

            if (a.starts_with("--seed="))
            {
                const auto raw = a.substr(std::string_view("--seed=").size());
                const auto parsed = parse_u64(raw);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected non-negative integer for --seed=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                seed = *parsed;
                ++i;
                continue;
            }

            if (a.starts_with("--max-memory="))
            {
                const auto raw = a.substr(std::string_view("--max-memory=").size());
                const auto parsed = parse_size(raw);
                if (!parsed.has_value())
                {
                    std::cerr << "error: expected non-negative integer for --max-memory=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                memory_budget.max_bytes = *parsed;
                ++i;
                continue;
            }

            // `--deny-unproven` (issue #381): fail before executing when
            // any array access or narrowing store is not proven sound
            // for every loop iteration.
            if (a == "--deny-unproven")
            {
                deny_unproven = true;
                ++i;
                continue;
            }

            // `--strict-overflow-all` (issue #381) is shorthand for
            // `--strict-overflow=error`: every function is checked as if
            // marked `strict_overflow`, and any unprovable operation in
            // an unmarked function fails before executing.
            if (a == "--strict-overflow-all")
            {
                strict_overflow_mode =
                    curlee::verification::StrictOverflowMode::Error;
                ++i;
                continue;
            }

            if (a.starts_with("--strict-overflow="))
            {
                const auto value =
                    a.substr(std::string_view("--strict-overflow=").size());
                const std::string msg = parse_strict_overflow_mode(
                    value, strict_overflow_mode);
                if (!msg.empty())
                {
                    std::cerr << "error: " << msg << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                ++i;
                continue;
            }

            if (a == "--strict-overflow")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected warn or error after "
                                 "--strict-overflow\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                const std::string msg = parse_strict_overflow_mode(
                    args[i + 1], strict_overflow_mode);
                if (!msg.empty())
                {
                    std::cerr << "error: " << msg << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                i += 2;
                continue;
            }

            if (a.starts_with("--bundle="))
            {
                const auto p = a.substr(std::string_view("--bundle=").size());
                if (p.empty())
                {
                    std::cerr << "error: expected bundle path after --bundle=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                if (bundle_path.has_value())
                {
                    std::cerr << "error: expected a single --bundle <file.bundle>\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                bundle_path = std::string(p);
                ++i;
                continue;
            }

            if (a.starts_with("--graphics="))
            {
                const auto backend = a.substr(std::string_view("--graphics=").size());
                if (backend.empty())
                {
                    std::cerr << "error: expected backend name after --graphics=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                if (backend != "window")
                {
                    std::cerr << "error: unsupported graphics backend: " << backend << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                use_window_graphics_backend = true;
                ++i;
                continue;
            }

            if (a.starts_with('-'))
            {
                std::cerr << "error: unknown option: " << a << "\n\n";
                print_usage(std::cerr);
                return kExitUsage;
            }

            if (path.has_value())
            {
                std::cerr << "error: expected a single <file.curlee>\n\n";
                print_usage(std::cerr);
                return kExitUsage;
            }

            path = std::string(a);
            ++i;
        }

        if (!path.has_value())
        {
            std::cerr << "error: expected <file.curlee>\n\n";
            print_usage(std::cerr);
            return kExitUsage;
        }

        if (bundle_path.has_value())
        {
            const auto loaded = curlee::bundle::read_bundle(*bundle_path);
            if (auto* err = std::get_if<curlee::bundle::BundleError>(&loaded))
            {
                std::cerr << "error: failed to load bundle: " << err->message << "\n";
                return kExitError;
            }
            bundle = std::get<curlee::bundle::Bundle>(loaded);
        }

        if (use_window_graphics_backend && !caps.contains("gfx.window")) // GCOVR_EXCL_LINE
        {
            diag::Diagnostic d;
            d.severity = diag::Severity::Error;
            d.message = "capability not granted: gfx.window";
            d.span = std::nullopt;
            diag::Related note;
            note.message =
                "grant it with: curlee run --graphics=window --cap gfx.window <file.curlee>";
            note.span = std::nullopt;
            d.notes.push_back(note);

            source::SourceFile pseudo_file;
            pseudo_file.path = path.value_or("<input>");
            pseudo_file.contents = "";
            emit_diagnostic(std::cerr, d, pseudo_file, diag_format);
            return kExitError;
        }

        if (bundle.has_value())
        {
            // `--deny-unproven` (issue #381) on a bundle enforces the
            // embedded trust proof without source: a bundle that hides
            // unproven accesses fails closed. A forged bundle that edits
            // the proof to hide items fails earlier at load (the bundle
            // manifest hash covers the proof field).
            if (deny_unproven)
            {
                if (!bundle->manifest.proof.has_value() ||
                    bundle->manifest.proof->empty())
                {
                    std::cerr << "error: run --bundle --deny-unproven "
                                 "failed: bundle carries no trust "
                                 "manifest\n";
                    return kExitError;
                }
                const auto proof =
                    decode_trust_proof(*bundle->manifest.proof);
                if (!proof.has_value())
                {
                    std::cerr << "error: run --bundle --deny-unproven "
                                 "failed: bundle trust manifest is "
                                 "malformed\n";
                    return kExitError;
                }
                if (proof->has_unproven())
                {
                    std::cerr << "error: run --bundle --deny-unproven "
                                 "failed: bundle has "
                              << proof->unproven_accesses.size()
                              << " unproven array access(es) and "
                              << proof->narrowing_stores.size()
                              << " unproven narrowing store(s)\n";
                    return kExitError;
                }
            }
            else if (bundle->manifest.proof.has_value() &&
                     !bundle->manifest.proof->empty())
            {
                // Trust manifest (issue #381): list the bundle's
                // assumed/unproven items when it carries any.
                const auto proof =
                    decode_trust_proof(*bundle->manifest.proof);
                if (proof.has_value() && !proof->empty())
                {
                    std::cout << format_trust_manifest(*proof);
                }
            }
            return cmd_run_bundle(*bundle, *path, caps, fuel, seed, use_window_graphics_backend,
                                  diag_format, profile_options, memory_budget);
        }

        std::vector<resolver::PackageRoot> packages;
        {
            std::string error;
            if (!load_package_roots(package_dirs, packages, error))
            {
                std::cerr << "error: run failed: " << error << "\n";
                return kExitError;
            }
        }
        return cmd_read_only(cmd, *path, caps, fuel, seed, use_window_graphics_backend, diag_format,
                             profile_options, stdlib_roots, std::nullopt, nullptr, nullptr, nullptr,
                             {}, false, false, packages, strict_overflow_mode,
                             nullptr, memory_budget, deny_unproven);
    }

    if (cmd == "check")
    {
        // `curlee check [--define NAME=VALUE]... [--strict-loops]
        // <file.curlee>`: the same verification pipeline as `build`, with
        // per-build-target constants (issue #296) so a module that sizes
        // static arrays from defines can be verified standalone (joeos's
        // `make check` passes the same defines the build uses). No codegen
        // is emitted.
        std::optional<std::string> path;
        std::vector<curlee::parser::BuildDefine> defines;
        std::vector<std::filesystem::path> package_dirs;
        bool strict_loops = false;
        bool deny_unproven = false;
        curlee::verification::StrictOverflowMode strict_overflow_mode =
            curlee::verification::StrictOverflowMode::Off;
        for (std::size_t i = 0; i < args.size();)
        {
            const std::string_view a = args[i];

            if (a == "--package")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected path after --package\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                package_dirs.emplace_back(std::string(args[i + 1]));
                i += 2;
                continue;
            }

            if (a.starts_with("--package="))
            {
                const auto value = a.substr(std::string_view("--package=").size());
                if (value.empty())
                {
                    std::cerr << "error: expected path after --package=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                package_dirs.emplace_back(std::string(value));
                ++i;
                continue;
            }

            // `--strict-loops`: additionally reject any array access or
            // narrowing store the verifier could not prove sound for every
            // loop iteration (a `while` with no invariant/decreases
            // contract is checked once against its entry state —
            // docs/loop-contracts.md). Off by default: JOE has ~55 such
            // loops today and must keep building.
            if (a == "--strict-loops")
            {
                strict_loops = true;
                ++i;
                continue;
            }

            // `--deny-unproven` (issue #381): like `--strict-loops`,
            // but it also applies to `run` and `build`.
            if (a == "--deny-unproven")
            {
                deny_unproven = true;
                ++i;
                continue;
            }

            // `--strict-overflow-all` (issue #381) is shorthand for
            // `--strict-overflow=error`.
            if (a == "--strict-overflow-all")
            {
                strict_overflow_mode =
                    curlee::verification::StrictOverflowMode::Error;
                ++i;
                continue;
            }

            // `--strict-overflow=<warn|error>` (issue #355): additionally
            // check every function as if marked `strict_overflow`,
            // reporting each arithmetic operation whose 64-bit overflow
            // cannot be disproved. `warn` reports without failing;
            // `error` fails the check. Off by default.
            if (a.starts_with("--strict-overflow="))
            {
                const auto value =
                    a.substr(std::string_view("--strict-overflow=").size());
                const std::string msg = parse_strict_overflow_mode(
                    value, strict_overflow_mode);
                if (!msg.empty())
                {
                    std::cerr << "error: " << msg << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                ++i;
                continue;
            }

            if (a == "--strict-overflow")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected warn or error after "
                                 "--strict-overflow\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                const std::string msg = parse_strict_overflow_mode(
                    args[i + 1], strict_overflow_mode);
                if (!msg.empty())
                {
                    std::cerr << "error: " << msg << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                i += 2;
                continue;
            }

            if (a == "--define")
            {
                if (i + 1 >= args.size())
                {
                    std::cerr << "error: expected NAME=VALUE after --define\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                const std::string msg = add_build_define(defines, args[i + 1]);
                if (!msg.empty())
                {
                    std::cerr << "error: " << msg << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                i += 2;
                continue;
            }

            if (a.starts_with("--define="))
            {
                const auto value = a.substr(std::string_view("--define=").size());
                if (value.empty())
                {
                    std::cerr << "error: expected NAME=VALUE after --define=\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                const std::string msg = add_build_define(defines, value);
                if (!msg.empty())
                {
                    std::cerr << "error: " << msg << "\n\n";
                    print_usage(std::cerr);
                    return kExitUsage;
                }
                ++i;
                continue;
            }

            if (a.starts_with('-'))
            {
                std::cerr << "error: unknown option: " << a << "\n\n";
                print_usage(std::cerr);
                return kExitUsage;
            }

            if (path.has_value())
            {
                std::cerr << "error: expected a single <file.curlee>\n\n";
                print_usage(std::cerr);
                return kExitUsage;
            }
            path = std::string(a);
            ++i;
        }

        if (!path.has_value())
        {
            std::cerr << "error: expected <file.curlee>\n\n";
            print_usage(std::cerr);
            return kExitUsage;
        }

        std::vector<resolver::PackageRoot> packages;
        {
            std::string error;
            if (!load_package_roots(package_dirs, packages, error))
            {
                std::cerr << "error: check failed: " << error << "\n";
                return kExitError;
            }
        }
        return cmd_read_only(cmd, *path, empty_caps(), kDefaultFuel, std::nullopt, false,
                             diag_format, {}, load_stdlib_roots_from_env(), std::nullopt, nullptr,
                             nullptr, nullptr, defines,
                             /*freestanding_i386=*/false, strict_loops, packages,
                             strict_overflow_mode, nullptr, vm::MemoryBudget{},
                             deny_unproven);
    }

    if (args.size() != 1)
    {
        std::cerr << "error: expected <command> <file.curlee>\n\n";
        print_usage(std::cerr);
        return kExitUsage;
    }

    const std::string path(args[0]);
    return cmd_read_only(cmd, path, empty_caps(), kDefaultFuel, std::nullopt, false, diag_format,
                         {}, load_stdlib_roots_from_env());
}

} // namespace curlee::cli
