# #339 phase 1: length-symbolic slices

Status, October 28, 2026: this is the pre-implementation phase-one design;
the "Today" snapshot below is historical. Slice work now exists under
qualification, but is optional for the first image. Implementation remains
paused. Follow the [deployment plan](private deployment plan, retained outside this repository)
and [release gate](private deployment plan, retained outside this repository) before
resuming any work. Preserve the current code and evidence; this deferral does
not remove retained slice code from compiler coverage requirements.

Status update (v1.8.0 qualification): phase 1 as designed below — read-only
`&[T]` parameters plus `len()` — is implemented and qualified end to end
(parser, type checker, verifier symbolic-length obligations, VM, and
freestanding C pointer+length ABI; see `tests/contracts/array_reads/slice_*.curlee`
and `scripts/verify_slice_len.sh`). It is now a supported surface in
`docs/Stability-and-Supported-Fragment.md`. Slicing expressions
(`a[lo..hi]`), `&mut [T]`, stored slices, and all heap/`Box`/temporal work
remain deferred to later phases of issue #339.

## Today

- Owning arrays are fixed `[T; N]` in `let` and `static` only.
- Arrays cross function boundaries only as `&[T; N]` / `&mut [T; N]`
  with a caller-checked constant `N` (see `type_from_ast`).
- No `len()` primitive, no fat pointers, no slicing syntax.

## Phase 1: `&[T]` parameters plus `len()`

A function may declare `buf: &[U8]` (and later `&mut [T]`). Any fixed
`[U8; N]` coerces at the call site; the verifier binds a fresh length
symbol `len(buf)` that equals the constant `N` for that call. Array
reads check `0 <= i < len(buf)` exactly like today, with a symbol
instead of a literal. `len(x)` is a builtin usable in contracts and
bodies; it lowers to the length symbol, never to a runtime call in the
MVP (lengths are compile-time facts at each monomorphised call).

Codegen passes slice parameters as a fat `(ptr, len)` pair; fixed-N
references keep the current raw-pointer representation, so existing
code is untouched. The VM already threads per-value metadata, so the
pair lowers there without new opcodes.

Out of scope for phase 1: slicing expressions (`buf[1..4]`), heap
allocation, `Box`, `Vec`, multithreading. Those are phases 2-3 of the
architecture plan with the same obligation shape.

## Representation

- `TypeName`: `&[T]` is `is_array()` with a missing length plus a new
  `is_slice` marker (rather than overloading absent `array_len`,
  which today means "not an array").
- `TypeKind::Array` gains an unknown-length state; `is_ref` keeps its
  meaning (borrowed), `is_mut` its own.
- Equality: `[T; N]` coerces to `&[T]`; `&[T; N]` coerces to `&[T]`;
  `&[T]` never coerces back (would forget the bound).

## Obligations

- Read `buf[i]` requires `0 <= i < len(buf)` proved in Z3.
- Call `f(a)` with `a: [T; N]` adds the fact `len(param) == N`.
- `len(x)` in a contract is the same symbol; no separate proof.

## Tests

- Fixture: bounded loop over a slice param passes; symbolic index
  without a bound fails with the existing out-of-bounds diagnostic.
- Fixture: `len(buf)` in `requires`/`ensures` verifies and runs.
- Dump parity for `&[T]` parameter types.

## Open decisions (recommendations)

- Syntax `&[T]`: mirrors the existing `&[T; N]` form; smallest parser
  delta. No alternative proposed.
- Builtin `len(x)` over method syntax: the language has no method
  call form; do not invent one for this.
- Read-only slices first; `&mut [T]` follows the same path once
  `&[T]` is green.
