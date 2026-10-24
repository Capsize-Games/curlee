> Historical wiki snapshot from 2026-08-26. See [current documentation](../../README.md).

# Modules and imports (MVP)

This document defines the **minimal, deterministic** module/import story for Curlee.

## Status

- `import ...;` is supported.
- Parser enforces that **imports must appear before any functions** in a file.
- Resolver now performs **local, deterministic** resolution:
  - import roots (v1):
    - the importing file’s directory
    - the entry file’s directory (only if different)
    - zero or more explicit stdlib roots (`--stdlib-root`, `CURLEE_STDLIB_ROOT`) in declaration order
  - module-to-file mapping: `import foo.bar;` → `foo/bar.curlee`
  - missing modules produce a diagnostic
  - ambiguous modules (multiple roots match) are rejected with a diagnostic
- Optional import aliasing is supported: `import foo.bar as baz;`.
- Module-qualified references/calls are supported:
  - `alias.member` for an aliased import
  - `foo.bar.member` for a path-qualified import

This is intentional: Curlee should not “guess” meaning for unresolved modules.

Remote/network module resolution policy (v1):

- Curlee v1 resolves imports only from deterministic local roots (`importing`, `entry`, and explicit stdlib roots).
- Remote registries, URL-based imports, and network fetch during import resolution are out of scope.

## Syntax (locked for MVP)

Top-level imports only:

```curlee
import foo;
import foo.bar;
```

- `import` must appear at the top level.
- `import` declarations must appear **before any** `fn` declarations.
- The module path is a dotted identifier sequence.
- A trailing `;` is required.

## Aliasing + qualified references (MVP)

Import aliasing:

```curlee
import foo.bar as baz;
```

- `as <alias>` is optional.
- If present, `<alias>` introduces a **module qualifier** name that can be used to reference
  declarations from the imported module.
- Aliases must be unique in the file’s top-level scope; conflicts are errors.

Qualified references:

```curlee
import foo.bar;
import foo.bar as baz;

fn main() -> Unit {
  // Path-qualified:
  foo.bar.helper();

  // Alias-qualified:
  baz.helper();
  return 0;
}
```

Resolver rules (deterministic):

- A dot-chain expression like `a.b.c` is treated as a **module-qualified reference** iff the
  qualifier portion matches an imported module:
  - alias-qualified: `a` is an alias from `import ... as a;`
  - path-qualified: `a.b` exactly matches a module path from an `import a.b;`
- If the qualifier matches an imported module but the final member name does not exist in that
  module’s exports, the resolver must emit a clear error.
- Otherwise, dot-chains are treated as normal member access.

## Intended semantics (future expansion)

This section describes planned expansions while keeping today’s behavior deterministic.

- **Deterministic resolution**: module resolution must not depend on network access or ambient state.
- **Search paths**: v1 uses two deterministic roots (importing directory, then entry directory). Post‑MVP, additional roots must be explicitly specified and must not rely on heuristics.
- **File mapping**: `import foo.bar;` maps to `foo/bar.curlee` (and/or `foo/bar/index.curlee` only if we explicitly add that rule later).
- **No dynamic imports**: importing must be static and fully known at `check` time.
- **No implicit side effects**: importing does not execute code; it only makes declarations available for checking.

## Import resolution algorithm (v1, locked)

This algorithm is used for workspace source runs (`curlee check` / `curlee run` without `--bundle`).

Given:

- the **entry file** path (the file passed on the CLI), and
- a module import `import a.b.c;` inside some importing file `F`,

Curlee constructs an ordered list of **import roots**:

1. `dir(F)` (the importing file’s directory)
2. `dir(entry)` (the entry file’s directory), only if it differs from `dir(F)`
3. each explicit stdlib root, in the order provided

For each root, Curlee probes the single mapped path:

- `<root>/a/b/c.curlee`

Rules:

- If **exactly one** root contains the module file, that file is used.
- If **no** roots contain the module file, Curlee errors with `import not found: 'a.b.c'`.
- If **multiple** roots contain the module file, Curlee errors with `ambiguous import: 'a.b.c'` and lists each matching path.

This is intentionally strict: Curlee must not “guess” which module you meant.

Debugging:

- If `CURLEE_DEBUG_IMPORTS` is set, the CLI prints each probed path.

CLI/env inputs for workspace runs:

- `--stdlib-root <path>` and `--stdlib-root=<path>` append import roots (repeatable).
- `CURLEE_STDLIB_ROOT` provides additional roots as a `:`-separated list.
- Effective precedence is deterministic by ordered root list: local, entry, then stdlib roots.

## Bundles and imports (v1)

Running a bundle (`curlee run --bundle <file.bundle> <file.curlee>`) does **not** resolve imports from the filesystem.

- Imports are resolved when the bundle is built/checked.
- The bundle manifest records a deterministic list of **import pins** (`path:hash`) for the sources used to produce the bundled bytecode.
- At bundle runtime, Curlee executes the bundled bytecode; import roots/search paths are irrelevant.
- `--stdlib-root` and `CURLEE_STDLIB_ROOT` do not affect module resolution at bundle runtime.

## Dependency lockfiles (v1 RC)

Curlee now supports deterministic dependency lockfiles for workspace source builds.

Commands:

- `curlee deps lock [--root <dir>] [--stdlib-root <dir>] <entry.curlee> <deps.lock>`
- `curlee deps verify [--root <dir>] [--stdlib-root <dir>] <entry.curlee> <deps.lock>`
- `curlee deps update [--root <dir>] [--stdlib-root <dir>] <entry.curlee> <deps.lock>`

Behavior:

- `deps lock` runs the same static check pipeline and writes a lockfile containing:
  - `entry_hash`: hash of entry source contents
  - `imports`: deterministic module pins (`module-id:content-hash`)
- `deps verify` recomputes the snapshot and fails on:
  - entry hash drift,
  - import pin drift,
  - invalid lockfile format.

Update lifecycle:

- Use `curlee deps update ...` to refresh an existing lockfile after intentional dependency changes.
- `curlee deps lock ...` is still valid for initial lockfile creation.
- Re-run `curlee deps verify ...` in CI to enforce reproducibility.

Deterministic module IDs:

- For project-local modules under entry root: `entry/<relative-module-path-without-.curlee>`
- For stdlib roots (in configured order): `stdlib<N>/<relative-module-path-without-.curlee>`

This avoids host-specific absolute paths in lockfile pins and keeps dependency snapshots portable
across machines.

Troubleshooting:

- If lock generation fails with deterministic pin errors, ensure imports resolve under explicit
  `--root` / `--stdlib-root` directories.
- Keep stdlib roots ordered consistently between `deps lock` and `deps verify` runs.

## Stdlib discovery (v1)

Curlee v1 does not use an implicit ambient stdlib path.

- Source-level stdlib/module lookup is opt-in and explicit via `--stdlib-root` and/or `CURLEE_STDLIB_ROOT`.
- Builtins (e.g. capability types and VM intrinsics) are still provided by the compiler/VM.
- Any stdlib modules that participate in compilation are represented in bundle manifests through import pins/hashes.

## Non-goals (MVP)

- Packages/registries
- Version solving
- Incremental compilation
- Cyclic dependency handling beyond clear diagnostics

---

# Post-MVP: package layout conventions

This section specifies **deterministic** package layout conventions so that different tools
(CLI, LSP, tests) agree on module-to-file mapping.

## Import roots

Resolution should use an explicit, ordered list of import roots.

- An import root is a directory path supplied explicitly (e.g. via CLI flags) or derived via a
  deterministic rule.
- The same module path must resolve to the same file for the same set/order of import roots.
- Import roots must be treated as **read-only inputs** to compilation.

### MVP-compatible default root rule

For compatibility with current behavior, a minimal deterministic rule is:

- The directory of the importing file is always considered an import root for that file.

Additional roots (e.g. project root, CLI entry file directory) must be specified by an explicit,
deterministic rule (preferably a CLI flag) rather than by heuristics.

## Module-to-file mapping

Within an import root, `import foo.bar;` maps to:

- `<root>/foo/bar.curlee`

Rules:

- Module path segments map to path segments.
- The file extension is always `.curlee`.
- No implicit `index.curlee` rule unless explicitly introduced.
- No implicit case conversions.
- No probing multiple extensions.
- No network access.

## Collision and shadowing

If multiple import roots contain a matching module file:

- This is an error (ambiguous import). Curlee must reject rather than silently choose.

---

# Post-MVP: incremental compilation boundaries

This section defines incremental compilation boundaries at the conceptual level, without
committing to a particular cache format.

## Boundary definition

An incremental compilation boundary is the smallest unit that can be cached and reused without
changing compilation results.

For Curlee, the natural boundary is a **module file** plus the compiler configuration that affects
its meaning.

### Cache key (must be deterministic)

At minimum, the cache key for a module should include:

- Canonical module file path (as resolved through import roots)
- Content hash of the module file
- Compiler version (or an internal schema/version for cached artifacts)
- Relevant compiler options that affect parsing/resolution/typechecking/verification/codegen
- Import root list and ordering (or a hash of it)

If any key component changes, the cached results for that module are invalid.

## What can be cached

Candidate cache layers (each layer depends on the previous ones):

- Lexed token stream
- Parsed AST
- Resolved names (module exports + imports)
- Typed IR / type inference results
- Verification obligations (and solver results, if sound to cache)
- Lowered bytecode / VM program image

## Invalidation model

Incremental compilation must be correct under changes to any transitive dependency.

- If a module changes, any importer whose semantics depends on the changed module must be
  invalidated.
- A conservative approach is acceptable: invalidate the entire reverse-dependency slice.
- The dependency graph must be derived deterministically from source and import roots.

## Determinism constraints

Incremental compilation must not introduce ambient nondeterminism:

- Do not use wall-clock timestamps in cache keys.
- Do not depend on environment variables unless they are explicit compiler inputs.
- Ensure stable ordering (imports, filesystem listings, diagnostics) via explicit sorting.

---

# Design gate (no implementation before this is satisfied)

This issue is design/documentation only. Before implementing non-trivial module search paths or
incremental compilation, the project must add a hard gate so we do not drift into ad-hoc behavior.

Minimum gate:

- Add golden/unit tests that lock module-to-file mapping (including multiple import roots and
  collision diagnostics).
- Add tests that lock cache invalidation behavior for simple dependency graphs.
- Define the exact CLI surface for import roots (flags) and ensure LSP uses the same rule.
- Document any new rules here before they ship.
