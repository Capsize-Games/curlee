> Historical wiki snapshot (August 2026). Check the [current reference](README.md) before relying on feature or workflow claims.

# Curlee stdlib + builtins (MVP design)

This document defines the MVP boundary between **builtins** and **stdlib modules**, and shows
how capability-bearing APIs work without ambient authority (see [Glossary](Glossary.md)).

## Goals

- Keep the runtime minimal and deterministic.
- Preserve verification-first guarantees: no hidden effects.
- Require explicit capabilities for any I/O or system effects.

## Builtins vs stdlib

### Builtins (compiler/VM level)

Builtins are minimal, hard-coded operations needed to bootstrap the language:

- `print(expr)` (MVP builtin; see capability gating below)
- string concatenation via `String + String`
- arithmetic ops (`+`, `-`, `*`, comparisons)

**Rules:**

- Builtins must not have ambient authority. If a builtin triggers an effect (like stdout), the
  VM/runner enforces an explicit capability check.
- Builtins should be deterministic and side-effect free by default.

### Stdlib modules (imported)

Stdlib modules are regular Curlee modules that expose APIs gated by capabilities.

Minimal v1 modules (defined):

- `std.math`
  - `fn add1(x: Int) -> Int`
  - `fn sub1(x: Int) -> Int`
- `std.io`
  - `fn identity_int(value: Int, out: cap io.stdout) -> Int`
- `std.vec` (issue #390): `new_<kind>` / `len_<kind>` / `push_<kind>` /
  `get_<kind>` / `set_<kind>` for `Int`, `Bool`, `U8`, `U16`, `U32`,
  `U64`, `F32`, `F64`, plus `new_string` / `len_string` / `get_string`
- `std.option` (issue #390): `some_<kind>` / `none_<kind>` /
  `is_some_<kind>` / `is_none_<kind>` for `Int`, `Bool`, plus
  `option_unwrap_<kind>` for `Int`, `Bool`, `String`
- `std.result` (issue #390): `ok_<kind>` / `is_ok_<kind>` /
  `is_err_<kind>` for `Int`, `Bool`, plus `result_unwrap_<kind>` /
  `result_unwrap_err_<kind>` for `Int`, `Bool`, `String`
- `std.map` (issue #390): `map_new_<kind>` / `map_len_<kind>` for every
  element kind

Wrappers that would take a `String` value, message, or key are
deliberately absent: a `String` parameter is not runnable today (like
every `String` parameter), and an unrunnable wrapper would poison every
importer, so callers use the `__vec_*` / `__option_*` / `__result_*` /
`__map_*` builtins directly for those (`__vec_push_string`,
`__option_some_string`, `__result_err_int("msg")`, `__map_get_int(m,
"k")`). None of these APIs bears a capability: they are pure compute
over caller-provided bounded memory.

Reference implementation lives under `stdlib/v1/std/` in the repository.

Stdlib modules are loaded using the same deterministic import rules as user modules.

## Capability-bearing APIs

Any effectful API requires a capability value (opaque token) passed explicitly.

Example (v1 syntax):

```curlee
fn main(out: cap io.stdout) -> Unit {
  print("hello");
  return;
}
```

Notes:

- `cap <name>` is a capability type, where `<name>` is a dotted identifier path like `io.stdout`.
- Capability values are **not** constructible in user code.
- The host/runner supplies authority via CLI flags (`curlee run --cap ...`).

## V1 capability model (implemented)

Curlee uses **explicit capability tokens** to prevent ambient authority.

### V1 capability surface decision (issue #257)

The v1-forbidden list contains exactly the Python-interop capabilities:

- `python.ffi` (forbidden)
- `python.sandbox` (forbidden)

`phys.mem` is **not** v1-forbidden: it is a real freestanding capability granting `Phys<T>`
`read()`/`write()` MMIO access (used by the `freestanding-c` build target). It cannot be
executed by the VM (`Phys` is freestanding-only, so `curlee run` rejects such programs), but
that restriction is enforced by the front-end/emitter, not by the capability gate. Declaring
`cap phys.mem` in a bundle manifest is therefore allowed.

### Syntax

- Capability types are written as `cap <qualified-name>`.
- Qualified names are dotted identifiers (for example `io.stdout`).
- Whitespace is not allowed around dots in qualified names (e.g. `cap io. stdout` is rejected).

### Typing rules

- Capability values are opaque and only flow via variables/parameters/returns.
- Effectful operations require a capability-typed value to be in scope:
  - `print(expr)` requires a value of type `cap io.stdout`.
- If a required capability value is not in scope, type checking fails with a precise-span error:
  - `missing capability value '<cap>' (add a parameter of type cap <cap>)`

### Confinement rules (issue #345, phases 1-3)

The isolation unit is a source module. Authority crosses a unit boundary
only through an explicit `cap <name>` parameter or return type on the
boundary signature: a function exercises only capabilities it holds as
parameters, and a caller passes only capabilities it already holds.

Stored capabilities are rejected at type check because they would move
authority inside a value whose type does not declare it:

- struct fields cannot have capability type (including a struct or enum
  type that itself carries a capability);
- enum variant payloads cannot have capability type (including a struct
  or enum type that itself carries a capability);
- module-level `static` variables admit only scalars and fixed-size arrays,
  so they cannot store capabilities either.

Checked-unit boundaries are rejected too: a `cap` parameter or return on
an `extern fn` or `ghost fn` signature is a type error. Native code
behind `extern` and verification-only code behind `ghost` are trust
units the checker cannot see, so an unchecked return could mint
authority the entry was never granted (a later `print` would then
exercise a capability no `cap` parameter declares), and an unchecked
parameter would hand held authority to code outside the checked unit.
Interface entries are parsed as `extern` signatures and inherit the
same rule. Signatures without capabilities cross these boundaries
freely; the rule stops authority, not calls.

Cross-unit transfers are re-validated by the verifier (issue #345,
phase 3): a call transfers the callee's declared `cap` parameters,
so the caller must hold each one as its own `cap` parameter. The
type checker enforces this structurally for well-typed programs; the
verifier's transfer check fails closed on any program that reaches it
without the held parameter:

```curlee
fn sink(n: Int, c: cap io.stdout) -> Unit { print(n); return; }
fn main(p: cap io.stdout) -> Unit { sink(1, p); return; }  // holds: ok
```

A caller with no matching `cap` parameter is rejected at type check,
and a program that bypasses the front end fails verification with
`call to 'sink' transfers capability 'io.stdout' that function
'<caller>' does not hold (add a parameter of type cap io.stdout)`.

### Isolation-unit model (issue #345)

- Unit: a source module. Authority crosses a unit boundary only
  through explicit `cap` parameters or returns on the boundary
  signature (confinement rules above).
- Tenant (driver): the set of modules linked into one freestanding
  image. Tenants share one address space and one hardware trust
  domain: source-level confinement is not hardware privilege
  separation.
- Address region: a `phys[START..END]` (or port) range declared in a
  `modifies` clause (issue #341). A driver touches only its declared
  ranges; anything else is a verification error, so cross-tenant
  physical access is always declared, never ambient. A write whose
  address is known only at run time goes through an `extern fn`
  declaring that window (callers list a covering window and prove the
  address in-window via the `extern`'s `requires`); direct
  runtime-address `phys_write_*` always fails closed (issue #394).
- Limits: per-unit capability allowlists, a checked target manifest
  mapping drivers and tenants to units, and default-deny cross-unit
  transfer policy remain future work under
  [issue #345](https://github.com/Capsize-Games/curlee/issues/345).
  Host `--cap` grants are enforced for `curlee run` and bundles, but
  `curlee build` (freestanding-c) does not check grants: a deployed
  image's authority is whatever its signatures declare (recorded in
  the [assurance registry](Assurance-Registry.md)).

### Runtime representation

- Capability values are represented as `Unit` at runtime (they carry no data).
- Runtime authority is enforced by the VM using the host capability set passed in from the CLI.

Entry points:

- The runnable entry point may take capability parameters.
- `main` parameters are restricted to capability types in runnable code; the runtime synthesizes
  default capability values for those parameters.

### CLI grants (`curlee run --cap`)

- `curlee run --cap <name>` grants a host capability string exactly matching the capability type
  name (e.g. `io.stdout`).
- `curlee run` checks required vs granted capabilities before execution and emits an error at the
  use site when a capability is not granted.

### Bundling

- Bundles declare required capabilities in the manifest (see [Bundles](Bundles.md)).
- Bundle execution is rejected deterministically if a required capability is not granted.
- v1 guardrail: bundles that declare `python.ffi` or `python.sandbox` are rejected.

### Current MVP behavior (implemented)

- The VM `Print` instruction is gated by the `io.stdout` capability.
- The CLI/runner grants capabilities explicitly (e.g. `curlee run --cap io.stdout ...`).
- `print(expr)` compiles to `Print` and returns `Unit`.

## Minimal stdlib signatures (v1)

These signatures are part of the v1 baseline surface and should remain stable unless explicitly revised:

```curlee
// std/math.curlee
fn add1(x: Int) -> Int
fn sub1(x: Int) -> Int

// std/io.curlee
fn identity_int(value: Int, out: cap io.stdout) -> Int

```

Safety constraints for these modules:

- `std.io.identity_int` requires explicit `cap io.stdout` in its signature.
- No ambient capabilities are introduced by stdlib imports.

Python interop is de-scoped from v1 surface and documented as future work in
[Python Interop (Future)](Python-Interop-%28Future%29.md).

## Module format + loading (MVP)

- Modules are resolved using `import` (see [Modules and Imports](Modules-and-Imports.md)).
- Deterministic, local-only resolution: imports resolve relative to the entry source file /
  entry directory (no implicit stdlib search path yet).
- Import cycles are rejected.
- No network access or dynamic resolution.

## String concatenation policy (MVP)

- `String + String` is allowed and deterministic.
- `String + Int` is **not** allowed (no implicit conversion).
- Formatting should go through explicit stdlib APIs (future).

## Status

- Implemented:
  - `print(expr)` as a builtin that emits `Print` (capability-gated by `io.stdout`).
  - string literals in the emitter (minimal escape decoding).
  - `String + String` concatenation.
