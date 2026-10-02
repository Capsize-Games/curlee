// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/source/source_file.h>
#include <optional>

/**
 * @file ingest.h
 * @brief Build-time constant-array ingestion (issue #306 track 1 / #311).
 *
 * **Layering.** The byte-format reader lives in `interop`
 * (`include/curlee/interop/npy_reader.h`): pure bytes in, values out, no file
 * I/O and no global state. The *file read and resolution* lives here, in the
 * resolver layer — the layer that already owns "where is this file" for
 * imports (`resolver::resolve_module_path`, `ModuleSearchOptions::
 * importing_file_dir`) — so ingestion reuses import root #1 semantics rather
 * than inventing a second, divergent rule, and so the type checker never grows
 * filesystem access.
 *
 * **Security.** This is a *build-time* read with no ambient authority
 * introduced: it is the same category as `import`, not a runtime `fs.read`
 * capability use. Paths must be relative, must stay inside the declaring
 * source file's directory, and get no network resolution and no environment
 * expansion.
 *
 * **Provenance.** Ingestion proves only that the bytes are a well-formed
 * `.npy` within the accepted subset and that their shape and element kind
 * match the declared `[T; N]`. It proves nothing about how the data was
 * produced, and the loaded values remain invisible to the verifier
 * (module-level state is opaque; predicates cannot reference array elements).
 */

namespace curlee::resolver
{

/**
 * @brief Resolve, read, validate and attach every `ingest("…")` initializer.
 *
 * Walks the module-level `static` arrays of `program`, and for each
 * `ingest("relative/path.npy")` initializer:
 *
 * 1. rejects unsafe paths (absolute, `..`, `~`, `$`, backslash);
 * 2. reads the blob relative to `declaring_source`'s directory;
 * 3. validates the `.npy` v1.0 accepted subset (`interop::parse_npy_header`);
 * 4. checks the declared element kind and `N` against the blob exactly;
 * 5. enforces the byte cap (512 KiB payload) and the element cap (65536);
 * 6. decodes the payload and enforces the `[U64; N]` value domain.
 *
 * On success the initializer node carries the elements and the folded length.
 * Any failure returns a single span-precise diagnostic and performs **no**
 * partial ingest, so the compilation cannot proceed with half-loaded data.
 *
 * @param program The parsed module (statics are mutated in place).
 * @param declaring_source The source file that declares these statics; the
 *        blob path resolves relative to its directory (import root #1).
 * @return `std::nullopt` on success, otherwise the hard error to render.
 */
[[nodiscard]] std::optional<curlee::diag::Diagnostic>
apply_ingest(curlee::parser::Program& program, const curlee::source::SourceFile& declaring_source);

} // namespace curlee::resolver
