# Title: Build-time constant-array ingestion (track 1: narrower than `python_ffi`)

Issue: https://github.com/w4ffl35/curlee/issues/306 (label `status:needs-spec`, `milestone:post-mvp`)

Dependency (stated by the issue, honoured by the phase split in §7):
**[#305 (Float type)](plans/issues/10-float-type-verification.md:1) is a prerequisite
for anything beyond integer weights** — so Phase I-A below is deliberately
integer-only and implementable *now*; Phase I-B is blocked on #305.

**Read this before using the two docs as a pair (review B4).** The dependency is
not only "float weights need #305". Taken **together**, the two decisions deliver
strictly less than the SNN motivation in either document: no weight-dependent
contract is verifiable, so a contract over `Σ wᵢ·xᵢ` is not in scope for
#305 + #306 as decided. [#305 §4.6](plans/issues/10-float-type-verification.md:1)
("Joint limits with #306") states the chain and precisely which parts of an
LIF/SNN cell remain contract-able. This doc states its own half in §5.1 and §6
and routes the closing follow-up (verifier-visible immutable `ingest` constants).

> **Status: phases I-A (integer) and I-B (float `<f4`/`<f8`) implemented;
> I-C not shipped.** `ingest(...)` exists and works end to end for integer
> element kinds on the hosted VM and the x86_64 freestanding target,
> implemented under tracker issue **#311**. I-B adds IEEE-754 binary32/64
> payloads with strict finiteness rejection (NaN/Inf never ingest), exact
> constant-index values and `[min, max]` bounds on the `(r, e)` Real
> carrier, and C/VM lowering preserving the exact bits (branch
> `feat/float-npy-ingest-r2-proof`). Not shipped: the toolchain/embedding
> work (I-C); `--ingest-root`/`--ingest-hash` are not implemented. Detail:
> the I-A implementation log in §11.

## 1. Problem statement / motivation

`python_ffi` is explicitly "not yet implemented" and out of scope by design
([`SECURITY.md`](SECURITY.md:46)), and the language currently has no path for
externally-produced data to enter a Curlee program at all. That is fine for the
driver/OS focus and a hard blocker for any use case that needs to bring
externally-trained data — weights, lookup tables, calibration constants — into a
Curlee program.

**Concrete consumer (from #306).** The same sibling SNN project as #305: a
trained model's weights live in a Python/PyTorch checkpoint, and today there is
no way to get them into a Curlee program at all, verified or not.

**Scope decision (from the issue).** Full `python_ffi` — live calls into
arbitrary Python/numpy/PyTorch from a running Curlee program — is a large surface
(dynamic typing, the GIL, arbitrary side effects) and is largely unverifiable,
so it is the wrong first step for a verification-first language. The MVP instead
loads **static constant array data** produced offline into existing fixed-size
Curlee arrays, which sidesteps the FFI/dynamic-call problem entirely: no live
Python process, no GIL, nothing to verify except "this array has the declared
shape".

## 2. Current-state grounding (all claims cited to source)

### 2.1 The arrays this feature targets

- `[T; N]` exists with element kinds limited to `Int, U8, U16, U32, U64`
  ([`type.h`](include/curlee/types/type.h:203)); `N` must be a compile-time
  constant (literal, or a `--define`-folded constant expression) and is folded at
  parse time ([`parser.cpp`](src/parser/parser.cpp:674),
  [`parser.cpp`](src/parser/parser.cpp:665)).
- Arrays work in the VM since #300, stored as `ValueKind::Int` elements with the
  element *name* carried for display ([`value.h`](include/curlee/vm/value.h:151),
  [`bytecode.h`](include/curlee/vm/bytecode.h:76)); fixtures exist
  ([`tests/fixtures/run_array_vm.curlee`](tests/fixtures/run_array_vm.curlee:1),
  [`tests/fixtures/run_static_array_vm.curlee`](tests/fixtures/run_static_array_vm.curlee:1),
  [`tests/run/array_vm.curlee`](tests/run/array_vm.curlee:1)).
- Module-level storage exists as `static name: T = expr;` (issue #287) and
  `extern static` (issue #297), emitted as file-scope C (`static <C type> name =
  <init>;` or `static <elem> name[N] = { … };`)
  ([`codegen.cpp`](src/codegen/codegen.cpp:1186),
  [`codegen.cpp`](src/codegen/codegen.cpp:1249)).

### 2.2 The two constraints that shape the design

**(a) A static array initializer must be a repeat literal, with only two forms.**
The type-checker/codegen path accepts `[v; N]` and nothing else: any other
initializer is `"static array 'x': initializer must be an array repeat literal
[v; N]"` ([`codegen.cpp`](src/codegen/codegen.cpp:1194), and see the fixture
[`tests/fixtures/check_static_array_not_repeat.curlee`](tests/fixtures/check_static_array_not_repeat.curlee:3)).
Hence today there is **no per-element list form anywhere** — not for `let`, not
for `static` ([`codegen.cpp`](src/codegen/codegen.cpp:1499)). Any ingestion design
must add that capability to codegen.

**(b) The non-zero-repeat codegen path is hard-capped at 4096 elements.**
`count == 0 || count > 4096` is an error in the static-array path
([`codegen.cpp`](src/codegen/codegen.cpp:1231)). A 64 KiB static buffer is
exercised by the freestanding CI flow
([`freestanding_ci.sh`](scripts/freestanding_ci.sh:80),
[`freestanding_ci.sh`](scripts/freestanding_ci.sh:87) greps for
`static uint8_t buf[65536] = {0};`) — but note **what that precedent is**:
a `{0}` zero-fill, which the script's own comment describes as a full-size array
that must **not** land in the PVH build's BSS
([`freestanding_ci.sh`](scripts/freestanding_ci.sh:81)). **Revised by review
(I7):** it is therefore *not* a precedent for an ingested literal list, which
lands in `.data`/`.rodata` and **does** inflate the load image (§4.5, §10). The
MVP ingestion cap is derived from the bytecode/codegen ceilings in §3.3, not
from this precedent, and not from disk or RAM.

**(c) Module-level state is OPAQUE to the verifier — including ingested data.**
This is the single most important fact for the guarantees section: "module-level
mutable state is opaque to the verifier — each function sees a FRESH
uninterpreted symbol per global, so a contract that mentions a global cannot be
proved and must be rejected with a hard diagnostic" (fixture and wording:
[`tests/fixtures/check_static_contract_global.curlee`](tests/fixtures/check_static_contract_global.curlee:3),
[`tests/fixtures/check_static_requires_global.curlee`](tests/fixtures/check_static_requires_global.curlee:3)).
Relatedly, the predicate fragment cannot reference array elements at all:
`array_vars` is documented as "Only used by the verifier's expression lowering
(predicates are Int/Bool-only and cannot reference array elements)"
([`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:56)).
**Consequence: ingestion can never deliver "verified weights". It delivers data
whose shape was checked.** §6 says this bluntly.

### 2.3 Existing formats and plumbing surveyed for the interchange decision

| Candidate | What exists today | Verdict |
|---|---|---|
| Reuse the bundle/chunk container | Chunk codec: LE `u8`/`u32`/`u64`, length-prefixed strings, bounds-checked `Reader` that returns `nullopt` rather than reading partially ([`chunk_codec.cpp`](src/vm/chunk_codec.cpp:25), [`chunk_codec.cpp`](src/vm/chunk_codec.cpp:46)); bundle `format_version: 1` with backward-compat-within-major ([`compatibility-policy.json`](.github/compatibility-policy.json:17)) | **Reject as the payload container.** It would make weight blobs part of a compatibility-guaranteed artifact and couple ingestion to the VM image format. Reuse its *encoding discipline* (LE, explicit lengths, fail-closed reads) only. |
| `--define NAME=VALUE` plumbing | Pure-integer, `NAME=VALUE`-shaped, validated into `parser::BuildDefine` ([`cli_impl.ipp`](src/cli/cli_impl.ipp:1837)), folded at parse time in array-length and primary-expression positions ([`cli_impl.ipp`](src/cli/cli_impl.ipp:147)) | **Reject as the mechanism** (integers only, text-level, no shape), but mirror its flag shape/validation/duplicate-detection style ([`cli_impl.ipp`](src/cli/cli_impl.ipp:1913)). |
| JSON | JSON parsing exists **only** inside the LSP ([`lsp.cpp`](src/lsp/lsp.cpp:610) — `struct Json` at :30 / `struct JsonParser` at :50, used at :1426) and the sandboxed python runner ([`python_runner_main_impl.ipp`](src/interop/python_runner_main_impl.ipp:302)); the CLI itself only *serializes* diagnostics/profiles to JSON ([`cli_impl.ipp`](src/cli/cli_impl.ipp:208)) | **Reject.** Requires duplicating a mini-JSON parser into the compiler input path; has no element-width/endianness semantics; decimal text for floats creates round-trip precision ambiguity exactly where #305/#306 care. |
| spikeforge NIR JSON graph export | Not in this repo | **Reject as Curlee's ingestion contract.** It is a producer-side format with graph semantics; making Curlee read it couples this repo to a sibling project's schema. It can *emit* an accepted format instead. |
| `deps.lock` format | Deterministic text pins, content hashes, drift detection ([`Modules-and-Imports.md`](wiki/Modules-and-Imports.md:138)) | **Not a payload format** — but its *drift-detection idea* is reused for optional blob pinning (§5.1). |
| **NumPy `.npy`** | Not present in this repo | **Recommended** (§3). |

## 3. Decision: interchange format

**Adopt NumPy `.npy` (format version 1.0, little-endian, C order) as the
interchange format, with a strict accepted subset.**

The issue asks to "reuse an existing format if one already fits rather than
inventing a new one". None of the in-repo encodings fit (§2.3), but `.npy` does:
it is *the* canonical container for externally-produced flat numeric arrays, it is
produced natively by the exact consumer (`numpy.save` on a PyTorch tensor's
`.numpy()`), it is fully self-describing (magic, version, dtype with byte order
and item size, shape, order), and adopting it means Curlee maintains **no new
format spec of its own**. A stdlib-only writer that emits a byte-identical header
is ~30 lines, so the round-trip test does not need numpy in CI (§8).

### 3.1 Accepted subset, exactly

A file is accepted iff **all** of the following hold; otherwise it is a hard
error (§5.2) and nothing is ingested.

| Field | Requirement |
|---|---|
| Magic | `\x93NUMPY` (6 bytes: `0x93`, `N`, `U`, `M`, `P`, `Y`) |
| Version | major `1`, minor `0` (2 bytes). `.npy` 2.0/3.0 (u32 header length) are **rejected** in the MVP with a version-specific diagnostic |
| Header length | little-endian `u16`, per v1.0 |
| Header | ASCII Python-dict literal, space-padded so the total header block is 64-byte aligned, terminated by `\n` |
| `descr` | **Integer phase (I-A):** `\|u1`, `<u2`, `<u4`, `<u8`, `<i8`. **Float phase (I-B, needs #305):** `<f4`, `<f8`. Big-endian (`>…`) and any other dtype are rejected. (`\|u1` is NumPy's canonical spelling for byte-order-agnostic `uint8`; the MVP accepts it for `[U8; N]`.) |
| `fortran_order` | must be `False` |
| `shape` | rank 1 `(N,)` or rank 2 `(R, C)`. Rank 0 and rank > 2 rejected. |
| Data length | exactly `prod(shape) * itemsize` bytes, with **no trailing bytes**. Truncated or over-long files are hard errors (mirroring the existing fail-closed `Reader::has` discipline, [`chunk_codec.cpp`](src/vm/chunk_codec.cpp:46)) |
| Endianness | little-endian, fixed by `descr`'s `<` |
| Checksum | **none in the format.** Optional Curlee-side pinning is proposed in §5.1 |

### 3.2 Shape → Curlee array mapping

- Curlee has only 1-D fixed-size arrays (`[T; N]`), so a **rank-2 blob maps to
  `[T; R*C]` by row-major flattening**, and `R*C` must equal the declared `N`
  exactly. This is stated explicitly because it is the one place a silent
  misinterpretation (column-major) would corrupt an entire weight matrix.
- Element kind must match *exactly*: `<u1`→`U8`, `<u2`→`U16`, `<u4`→`U32`,
  `<u8`→`U64`, `<i8`→`Int`. A matched-width-but-wrong-kind blob (`<u4` declared
  as `[Int; N]`) is a hard error, not a silent widening — silent widening is
  precisely the "guess the programmer's intent" failure the project forbids
  ([`copilot-instructions.md`](.github/copilot-instructions.md:20)).
- **Value-domain restrictions. Revised by review (I9):** the `<u8`→`[U64; N]`
  mapping hides two hard constraints the earlier draft did not state.
  1. **The VM stores array elements as `int64_t`.** Every element is a
     `ValueKind::Int` with only the element *name* carried for display
     ([`value.h`](include/curlee/vm/value.h:151),
     [`value.h`](include/curlee/vm/value.h:173)), so a `<u8` payload value
     `>= 2^63` is **not representable on the `curlee run` path** and cannot
     round-trip. The proposed round-trip values (`0..15`, §8) hid this.
  2. **The existing `Int`→`U64` construction gate rejects values `>= 2^32`.**
     Constructing a `U64` from an `Int` is a hard error outside
     `0 <= value < 2^32 (4294967296)` in all three binding positions:
     `static` initializers ([`type_check.cpp`](src/types/type_check.cpp:611)),
     `let` bindings ([`type_check.cpp`](src/types/type_check.cpp:947)) and
     struct-literal fields ([`type_check.cpp`](src/types/type_check.cpp:2752)).
     Ingestion must apply **the same value-domain rule** to element values
     instead of silently importing data the rest of the pipeline would reject,
     and must report the same diagnostic wording.
  **Consequence:** an ingested `[U64; N]` element `>= 2^32` is a hard error
  (`U64 out of range: Int -> U64 widening requires 0 <= value < 2^32
  (4294967296)`, prefixed with the element index — §4.3), and an element
  `>= 2^63` is rejected as VM-unrepresentable. **Revised by review (I-A
  verification):** the earlier text asked for a round-trip case **above 2^32**
  "in the codegen path, where the value is representable", which contradicts
  §4.5 — the `Int`→`U64` gate rejects `>= 2^32` in **every** binding position,
  codegen included, so there is no such round-trip. Shipped resolution: the top
  of the accepted domain is **`2^32 − 1`** (asserted by
  [`codegen_tests.cpp`](tests/codegen_tests.cpp:241)), a value `>= 2^32` is a
  **rejection** case (`ingest_u64_over_2_32.golden`), and the VM-unrepresentable
  case is `>= 2^63` (`ingest_u64_over_2_63.golden`). The
  alternative — **dropping `<u8` from Phase I-A** and re-adding it in Phase I-C
  with the linked-data-image path — is recorded as an explicit choice in §11 U7.

### 3.3 Documented upper bound (MVP)

- **Element cap: `prod(shape) <= 65536` elements.**
- **Byte cap: payload bytes `prod(shape) * itemsize <= 512 KiB`** (65536 elements
  x 8 bytes for the widest accepted dtype, `<u8`/`<i8`), and **`.npy` file size
  <= 512 KiB + 128 bytes** of header/version preamble. Both are enforced with
  dedicated diagnostics.
- **Revised by review (I7).** The earlier text gave the cap in elements only and
  justified it as matching "the established 64 KiB static-buffer precedent". That
  conflated two different things: the precedent is a **`{0}` zero-fill that lands
  in `.bss`** ([`freestanding_ci.sh`](scripts/freestanding_ci.sh:80),
  [`freestanding_ci.sh`](scripts/freestanding_ci.sh:87)), whereas an ingested
  literal list lands in `.data` and inflates the load image (§4.5). The rationale
  is now stated directly: the cap is bounded by the emitted-C/`.data` cost of a
  literal list (the existing repeat-list path refuses above 4096,
  [`codegen.cpp`](src/codegen/codegen.cpp:1231)) and, on the VM path, by the u16
  constant-index ceiling (§4.4) — **not** by the `.bss` precedent.
- Note the byte cap is the binding one for wide dtypes: 65536 `<u8` elements is
  **512 KiB**, which is 8x the 64 KiB figure the old rationale implied. Any
  widening of the element cap must re-state both numbers.
- Raising the cap should happen only with an explicit size/perf decision, not by
  accident.
- **Answer for "I need more than 65536 elements":** the escalation is *not* a
  bigger literal; it is linking the blob as a real data image (e.g. `objcopy`-ing
  an ELF section and referencing it via the existing `extern static` handoff,
  issue #297, [`codegen.cpp`](src/codegen/codegen.cpp:1179)). That is a
  separate, later issue (§7 Phase I-C, not MVP), and it is the right shape for
  large weight tensors.

## 4. CLI / codegen surface

### 4.1 Proposed declaration syntax (smallest surface)

```curlee
// SHIPPED — issue #306 track 1 / #311, phase I-A (integer element kinds only).

// Integer weights, no #305 needed:
static w: [U8; 16] = ingest("weights/w_u8_16.npy");

// Shape may come from a --define build constant (existing rule):
static bias: [U64; BIAS_LEN] = ingest("weights/bias_u64.npy");

fn main() -> Int {
  return w[0];   // ordinary element read; unchanged semantics
}
```

Grammar addition (one production, one position):

```ebnf
static_init = array_repeat | ingest_call ;      (* implemented *)
ingest_call = "ingest" "(" STRING_LITERAL ")" ;  (* implemented: `ingest` is an IDENT here, not a new token *)
```

**Revised by review (M18b) — the framing is now a decision, not an open
question.** The earlier draft was inconsistent: §4.1 said `ingest` is "only a
static-array-initializer position … not a global keyword", while the EBNF
introduced an `ingest_call` production and U6 left the lexing question open. The
decision is: **`ingest` is a *contextual* keyword — not a lexer keyword, and not
reserved anywhere else.** The parser recognises the identifier `ingest` **only**
in the static-array-initializer position, so `fn ingest(...)` and a variable
named `ingest` remain legal everywhere else. The production above is therefore an
IDENT-matched production, not a new `TokenKind`. The *criterion* that would
overturn this: if the implementation finds a grammar ambiguity that cannot be
resolved with one-token lookahead in the initializer position, add a reserved
token and re-state this rule — that is the only trigger, and it is a
documentation change to this section plus U6.

Rules:

- `ingest(<string literal>)` is valid **only** as the initializer of a
  module-level `static` array declaration. Anywhere else — local `let`, `extern
  static`, expression position, contract/predicate, function argument — it is a
  span-precise hard error. This is a *smaller* surface than a general
  "read a file" builtin and it is the shape the existing codegen path already
  expects ([`codegen.cpp`](src/codegen/codegen.cpp:1194)).
- The declared `[T; N]` is authoritative for *shape*; the blob is authoritative
  for *data*. Mismatch is a hard error naming both sides (§4.3).
- **Path resolution — the shipped rule (the lexical checks are only half of it).**
  **Revised by review (I-A verification).** The old rule was lexical only
  ("no absolute paths, no `..`"), which a symlink defeats. The shipped rule is:
  resolve relative to the **source file's directory** (import root #1,
  [`Modules-and-Imports.md`](wiki/Modules-and-Imports.md:103)); require the
  *lexical* path to be relative with no `..` and not absolute
  ([`ingest.cpp`](src/resolver/ingest.cpp:284)); require the path to contain no
  **control characters** — a NUL would silently truncate the string before
  `open(2)` ([`ingest.cpp`](src/resolver/ingest.cpp:291)); then **canonicalise
  the resolved path and require it to stay inside the canonical declaring
  directory**, so an escaping symlink (relative or absolute) is refused
  ([`ingest.cpp`](src/resolver/ingest.cpp:319)); require the blob to be a
  **regular file**, refusing a directory / FIFO / device
  ([`ingest.cpp`](src/resolver/ingest.cpp:348)); and **share one open descriptor
  between the check and the read**, with a `(st_dev, st_ino)` identity check
  ([`ingest.cpp`](src/resolver/ingest.cpp:353),
  [`ingest.cpp`](src/resolver/ingest.cpp:370)), so a name swapped between the
  containment check and the read is refused instead of the outside bytes being
  ingested ([`ingest.cpp`](src/resolver/ingest.cpp:376)). No ambient authority is
  introduced: this is a *build-time* read, the same category as `import`, not a
  runtime `fs.read` capability use.
  **Documented boundary of a *path* rule:** a **hard link** whose inode lies
  outside the directory but whose *name* is inside it remains readable — the rule
  constrains the path, not inode provenance. That is a stated boundary, not a
  bug.
- **Keyword status:** recommended to reserve `ingest` only in the
  static-array-initializer position (where a call is already an error today, so
  no existing program changes meaning), not as a global keyword. This keeps
  `fn ingest(...)` legal elsewhere.
- **A `static` array initialised by `ingest` is immutable in practice** (nothing
  assigns it), but it inherits the existing #287 opacity rules — see §6.

### 4.2 Interaction with `--define` and array-length rules

- `N` may be a `--define`-folded constant expression exactly as today
  ([`parser.cpp`](src/parser/parser.cpp:674),
  [`cli_impl.ipp`](src/cli/cli_impl.ipp:147)). The blob's element count must
  equal the **folded** value.
- `--define` values remain integers only and are **not** extended to supply
  blob paths or float values ([`cli_impl.ipp`](src/cli/cli_impl.ipp:1837)).
- Optional conveniences, Phase I-A (not required for the MVP):
  - `--ingest-root <dir>` (repeatable) prepended to the resolution root list,
    mirroring `--stdlib-root` ([`cli_impl.ipp`](src/cli/cli_impl.ipp:125) /
    [`Modules-and-Imports.md`](wiki/Modules-and-Imports.md:125)) so deployments
    can re-point data directories without editing source.
  - `--ingest-hash <sha256>` (or a per-file pin) making the build fail on blob
    drift — the `deps verify` idea
    ([`Modules-and-Imports.md`](wiki/Modules-and-Imports.md:153)) applied to data.

### 4.3 Diagnostics (shipped wording; spans on the initializer)

**Revised by review (I-A verification):** the messages below are no longer
proposals — they are the implemented wording, pinned by goldens (§8). All are
**hard errors**; every one is span-precise per policy
([`copilot-instructions.md`](.github/copilot-instructions.md:133)). Rows still
labelled "not shipped" belong to I-C/toolchain work.

| Condition | Message |
|---|---|
| Wrong position | `ingest is only allowed as a module-level static array initializer` |
| Non-literal argument | `ingest path must be a string literal` |
| Missing file | `ingest: cannot open 'weights/w.npy'` |
| Unsafe path | `ingest path must be relative and must not contain '..'` |
| Bad magic | `ingest format: not a .npy file (bad magic)` |
| Bad version | `ingest format: unsupported .npy version 2.0` |
| Bad dtype | `ingest format: unsupported descriptor '<i4'` |
| Column-major | `ingest format: fortran_order must be false` |
| Bad rank | `ingest format: unsupported rank 3 (expected 1 or 2)` |
| Truncated | `ingest: truncated payload (expected 32768 bytes, found 32760)` |
| Over-long | `ingest: unexpected trailing bytes (128 extra)` |
| Shape mismatch | `ingest shape mismatch: blob has 65537 elements, declared [U8; 65536]` |
| Kind mismatch | `ingest element type mismatch: blob is '<u4', declared [U64; N]` |
| Too big (elements) | `ingest oversized: 131072 elements exceeds the 65536-element limit` |
| Too big (bytes) | `ingest oversized: 1048576 payload bytes exceeds the 524288-byte (512 KiB) limit` |
| VM element ceiling | `ingest: 40000 elements exceeds the VM constant-pool ceiling of 32766 for this lowering` |
| U64 value out of range | `ingest element 3 of 'w_u64_8.npy' is out of range for [U64; 8]: U64 out of range: Int -> U64 widening requires 0 <= value < 2^32 (4294967296)` |
| U64 value VM-unrepresentable | `ingest element 7 of 'w_u64_8.npy' exceeds the VM's 64-bit signed range for [U64; 8] (value >= 2^63)` |
| Hash drift (not shipped — I-C) | `ingest hash mismatch: expected <sha>, found <sha>` |
| Path resolves outside the declaring directory | `ingest path resolves outside the declaring directory: 'w.npy'` |
| Path contains control characters | `ingest path must not contain control characters` |
| Not a regular file (directory / FIFO / device) | `ingest: cannot open 'adir' (not a regular file)` |
| Name swapped between the check and the read (TOCTOU) | `ingest: 'w.npy' changed during the check (refusing to read)` |

The `ingest shape mismatch` / `element type mismatch` wording deliberately names
both sides, matching the existing "invalid length 'N'" style
([`codegen.cpp`](src/codegen/codegen.cpp:1233)).

**Revised by review (I-A verification) — the four new rows above are shipped and
tested**, not planned:

- `ingest path resolves outside the declaring directory` —
  [`ingest.cpp`](src/resolver/ingest.cpp:319), pinned by the escaping-symlink and
  absolute-symlink cases in
  [`ingest_robustness_tests.cpp`](tests/ingest_robustness_tests.cpp:207).
- `ingest path must not contain control characters` —
  [`ingest.cpp`](src/resolver/ingest.cpp:291), pinned by the raw-NUL case in
  [`ingest_robustness_tests.cpp`](tests/ingest_robustness_tests.cpp:344).
- `ingest: cannot open '…' (not a regular file)` —
  [`ingest.cpp`](src/resolver/ingest.cpp:348), pinned by the directory, symlink-to
  -directory and FIFO cases
  ([`ingest_robustness_tests.cpp`](tests/ingest_robustness_tests.cpp:140)) and by
  the golden `tests/cli_diagnostics/ingest_directory.golden`.
- `ingest: '…' changed during the check (refusing to read)` — the TOCTOU fix
  ([`ingest.cpp`](src/resolver/ingest.cpp:370)), pinned by the swap harness in
  [`ingest_robustness_tests.cpp`](tests/ingest_robustness_tests.cpp:285).

**Documented boundary:** a **hard link** into the declaring directory whose inode
lies outside it is still readable — a *path* rule cannot see inode provenance, and
this is stated rather than silently assumed away.

### 4.4 VM behaviour

- **Revised by review (I8).** The earlier draft recommended reusing
  `ArrayNew` + N×`ArraySet` and claimed "no bytecode change", which **cannot
  carry the MVP element cap**. `Chunk::emit_constant`
  ([`bytecode.h`](include/curlee/vm/bytecode.h:116)) encodes the constant index
  with `emit_u16` ([`bytecode.h`](include/curlee/vm/bytecode.h:108)), i.e. a
  16-bit index, so the constant pool truncates at **65536 constants** and the
  index silently wraps past that. Today's repeat-literal lowering costs only
  three constants (fill value, count, element-name string —
  [`emitter.cpp`](src/compiler/emitter.cpp:834),
  [`emitter.cpp`](src/compiler/emitter.cpp:836)), but the recommended ingestion
  lowering pushes **each element's index and value as constants**, so the VM-path
  element ceiling is roughly `(65536 − 3) / 2 ≈ 32766` elements — strictly below
  the 65536-element cap of §3.3. Stated plainly:
  - the **VM path element ceiling is 32766** with the `ArrayNew` + N×`ArraySet`
    lowering, computed and enforced (its own diagnostic, §4.3) rather than
    discovered as a silent truncation;
  - **status (I-A verification): measured, not "to be pinned".** The lowering
    costs an index and a value per element plus 3 constants, so
    `N <= (65536 − 3) / 2 == 32766`
    ([`emitter.cpp`](src/compiler/emitter.cpp:924)); that is strictly below the
    65536-element reader cap, so on the VM path this ceiling — not the cap — is
    the binding limit ([`emitter.cpp`](src/compiler/emitter.cpp:911)). It is
    pinned by the golden
    `tests/cli_diagnostics/run_vm_ceiling.stderr.golden`. The bulk-opcode /
    index-widening alternative was **not** taken, so the "no bytecode layout
    change" claim stands.
- **If the ceiling is unacceptable, the alternative is a bulk constant-array
  opcode** (`ArrayConst`, values served from the constant pool by a widened
  index) **or widening the constant index** — and in that case the phrase "no
  bytecode layout change" is **withdrawn**. Adding an opcode changes bytecode
  layout, which is a *non-guarantee*
  ([`compatibility-policy.json`](.github/compatibility-policy.json:12)), so that
  route carries an explicit compatibility review against the policy's
  guarantee/non-guarantee names (§4.6) and its own decision in I-A. Phase I-A
  must pick one and record it; it may not claim both.
- `curlee run` then executes an ingested array as an ordinary array value
  ([`value.h`](include/curlee/vm/value.h:151)).

### 4.5 Freestanding codegen

- Emit a plain C array with a **real braced initializer list**:
  `static uint8_t w[16] = {1, 2, 3, …};`.
- This requires a new emission branch: the existing static-array path accepts
  only repeat literals and caps at 4096
  ([`codegen.cpp`](src/codegen/codegen.cpp:1194),
  [`codegen.cpp`](src/codegen/codegen.cpp:1231)). The new branch must keep the
  existing `static`/`extern static` linkage rules
  ([`codegen.cpp`](src/codegen/codegen.cpp:1179)).
- **PVH load-size risk:** unlike `{0}` zero-fills (which land in `.bss`, the case
  the freestanding CI deliberately exercises,
  [`freestanding_ci.sh`](scripts/freestanding_ci.sh:80)), a literal list lands in
  `.data`/`.rodata` and therefore **inflates the image load size**. For the
  lunar-rover PVH budget this matters and must be measured, not assumed (§11 U3).
- The `-mno-sse` flag set ([`freestanding_ci.sh`](scripts/freestanding_ci.sh:64))
  is about vectorised zero-fills; a literal list is scalar data and does not
  reintroduce that hazard, but F32/F64 payloads (Phase I-B) inherit #305's
  freestanding decisions ([`plans/issues/10-float-type-verification.md`](plans/issues/10-float-type-verification.md:1) §5.5).
- **`[U64; N]` value domain (I9):** the emitted braced list is emitted only for
  values the `Int`→`U64` gate admits (`0 <= value < 2^32`, §3.2); the reader
  rejects the rest before emission, so codegen never sees an out-of-domain
  element.

### 4.6 Bundle / compatibility implications

- **Phase I-A is codegen/emit-time only.** Ingested data becomes ordinary
  constant array data, so:
  - the bundle container is untouched and `bundle.format_version` stays `1`
    ([`compatibility-policy.json`](.github/compatibility-policy.json:17));
  - the VM sees existing array opcodes (§4.4);
  - "internal VM bytecode layout" remains a documented non-guarantee
    ([`compatibility-policy.json`](.github/compatibility-policy.json:12)) — which
    is why §4.4 recommends *not* touching it.
- **Diagnostics are golden-tested but not a public promise**: diagnostic wording
  is explicitly a non-guarantee
  ([`compatibility-policy.json`](.github/compatibility-policy.json:11)), so the
  golden files pin internal stability, not user-facing compatibility.
- **Out of scope, flagged for later:** embedding ingested blobs *in a bundle*
  would touch the compatibility-guaranteed container and needs its own issue.
- **CLI flag additions** are explicitly allowed as non-breaking
  ([`Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:140),
  [`Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:153)),
  but the *proposed* flags in §4.2 must not be shipped before the fragment/wiki
  update that accompanies them.

## 5. Security and verification-guarantee boundaries (blunt)

### 5.1 What is proven, and what is emphatically not

**Proven (checked, enforced, hard-error on failure):**

- the file is a well-formed `.npy` within the accepted subset (§3.1);
- the element count matches the declared `[T; N]` (and rank/order/shape are
  handled by exactly one documented rule, §3.2);
- the element kind/width matches the declared element type exactly;
- nothing was ingested partially: any failure means **no output at all**, in
  keeping with "no proof, no build"
  ([`Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:64)).

**NOT proven — and this must be stated in the wiki page, not buried:**

- **Provenance.** Nothing about how the data was produced. Not that it came from
  the claimed model, not that it was trained correctly, not that it is the right
  revision, not that it is numerically sane.
- **Values.** The verifier cannot reason about the loaded values at all, for two
  independent, citable reasons: module-level state is opaque to the verifier and
  contracts mentioning a global are **rejected**
  ([`tests/fixtures/check_static_contract_global.curlee`](tests/fixtures/check_static_contract_global.curlee:3)),
  and predicates cannot reference array elements
  ([`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:56)).
  So a Curlee program with ingested weights is verified exactly as much as
  before the weights existed.
- **Integrity/authenticity.** `.npy` carries no checksum. Optional SHA-256
  pinning (§4.2) detects drift against a pinned value, which is integrity, *not*
  authentication — the same honesty the repo already applies to bundle manifests
  ([`SECURITY.md`](SECURITY.md:49)).
- **Float exactness.** In Phase I-B, `f4`/`f8` payloads are copied bit-for-bit
  from the blob into the target format; no rounding is introduced by ingestion,
  but nothing about the *producer's* rounding is checked.

### 5.2 Python, sandboxing, and the build

- **No Python process is invoked**, at build time or any other time, by this
  feature. The ingestion path is a pure C++ byte reader in the compiler. That is
  the whole point of the narrower MVP, and it keeps it clear of the
  sandbox/GIL surface governed by [`SECURITY.md`](SECURITY.md:39) and the
  python-runner harness tests ([`tests/python_runner_tests.cpp`](tests/python_runner_tests.cpp:1)).
- The exporter on the *producer* side (`numpy.save`, or the stdlib-only script in
  §8) runs in the producer's environment, entirely outside Curlee's process
  model.
- **Untrusted-input posture.** The `readme_claims`/bundle stance is that
  externally-supplied bytes are untrusted
  ([`SECURITY.md`](SECURITY.md:43) treats "bundle parser robustness" as in
  scope because "bundles are untrusted input by design"). An ingested `.npy` is
  the same category of input and must meet the same bar: every field validated,
  all lengths cross-checked, **no partial reads** — the discipline already
  modelled by the chunk codec's bounded `Reader`
  ([`chunk_codec.cpp`](src/vm/chunk_codec.cpp:46)).

### 5.3 Malformed / oversized / truncated input

Hard error, always, with the initializer span; never a partial ingest, never a
warning, never a silent default. Enumerated in §4.3, with the fail-closed
behaviour specified in §3.1. A dedicated fuzz/robustness test is part of the
test plan (§8) — the repo already has a fuzz-regression harness pattern: seeds
live in per-area directories under `tests/fuzz_regressions/<area>/` (lexer,
parser, verification, vm) and are replayed by the harness at
[`tests/fuzz_regression_tests.cpp`](tests/fuzz_regression_tests.cpp:1),
registered as `curlee_fuzz_regression_tests`
([`CMakeLists.txt`](CMakeLists.txt:433)) — and a bundle fuzz target
([`tests/bundle_fuzz.cpp`](tests/bundle_fuzz.cpp:1)) to mirror.

## 6. What this feature does and does not give the SNN consumer

Give: a deterministic, reproducible, offline path from a PyTorch checkpoint to a
Curlee-verified program's constant arrays, with the *shape contract* enforced by
the compiler and the whole pipeline still gated by "no proof, no run".

Not give: any claim that the weights are correct, or any ability to write a
Curlee contract *about* them. If the consumer wants the second thing, the honest
next step is a separate fragment-expansion issue: **treat an immutable
`ingest`-initialised static array as verifier-visible constant data** (so
`ensures result == w[0]` becomes provable), which today contradicts the #287
statics-opacity rule ([`check_static_contract_global.curlee`](tests/fixtures/check_static_contract_global.curlee:3))
and must go through Issue + tests + wiki update
([`copilot-instructions.md`](.github/copilot-instructions.md:24)). Proposed in
the completion report as a follow-up, not assumed here.

**Symmetric disclosure (review B4).** That follow-up is also the missing
capability blocking the *other* half of the SNN cell, and the pair of documents
now say so from both sides. [#305 §4.6](plans/issues/10-float-type-verification.md:1)
("Joint limits with #306") states the chain: the cell's central computation
`Σ wᵢ·xᵢ` is a bilinear float product, ingested weights are opaque to the
verifier, and symbolic weight × state products are a hard error — so **no
weight-dependent contract is verifiable under #305 + #306 as decided**, and
#305's AC2 is satisfiable only by a weight-free or literal-weighted **linear**
contract. This doc's half of the same fact is the paragraph above; the follow-up
that closes it is the verifier-visible-constants issue both docs name.

```mermaid
flowchart LR
  A[Python or PyTorch export] --> B[checked-in npy blob]
  B --> C[curlee build or check]
  C --> D{header and shape and kind accepted}
  D -- no --> E[hard error at initializer span]
  D -- yes --> F[freestanding C braced literal list]
  D -- yes --> G[VM array value via existing opcodes]
  F --> H[no provenance claim]
  G --> H
  H --> I[weights opaque to the verifier]
  I --> J[no weight-dependent contract until the follow-up issue lands]
```

```mermaid
flowchart LR
  A[Python or PyTorch export] --> B[checked-in npy blob]
  B --> C[curlee build or check]
  C --> D{header and shape and kind accepted}
  D -- no --> E[hard error at initializer span]
  D -- yes --> F[freestanding C braced literal list]
  D -- yes --> G[VM array value via existing opcodes]
  F --> H[no provenance claim]
  G --> H
```

## 7. Phased plan

### Phase I-A — integer-first ingestion (no #305 dependency)

> **Status: implemented (2026-09-11)** — tracker issue #311, committed on branch
> `issues/305-306-float-and-ingest` (unpushed). Integer element kinds only;
> `[F32; N]`/`[F64; N]` and the `--ingest-root`/`--ingest-hash` flags are **not**
> shipped. Detail: the I-A implementation log in §11. The text below is the plan
> of record; the caps/ceilings quoted in it are superseded by the measured values
> in §4.4 and the log.

- **Goal:** `ingest(...)` works end to end for integer element kinds on the
  hosted VM and the x86_64 freestanding target, with the full diagnostic set.
- **Files likely touched:** `src/lexer/lexer.cpp` (only if a new token is
  needed — a string literal already lexes, so likely none),
  `include/curlee/parser/ast.h`, `src/parser/parser.cpp` (static initializer
  form), `src/resolver/module_loader.cpp` (path resolution root),
  `src/types/type_check.cpp` (initializer↔array type agreement),
  `src/codegen/codegen.cpp` (braced initializer branch + cap handling),
  `src/compiler/emitter*.{cpp,ipp}` (VM lowering via existing array opcodes),
  `src/cli/cli_impl.ipp` (optional `--ingest-root` / `--ingest-hash`),
  and a new reader TU (e.g. `src/interop/npy_reader.cpp` + a header under
  `include/curlee/interop/`) — placement must respect the architecture
  boundaries in [`copilot-instructions.md`](.github/copilot-instructions.md:30).
- **Acceptance criteria:** all §3.1 subset rules enforced; every §4.3 diagnostic
  reachable and golden-covered; `descr ∈ {|u1, <u2, <u4, <u8, <i8}` accepted;
  big-endian/rank-3/fortran-order/truncated/oversized/bad-magic/version all
  rejected with no output; emitted C is a valid braced list; VM execution returns
  the ingested values. **Added by review:** the byte cap **and** the element cap
  are both enforced (§3.3, I7); the `[U64; N]` **value domain** is enforced with
  the existing `U64 out of range` wording and a VM-unrepresentable rejection
  (§3.2, I9); the **VM element ceiling** implied by the u16 constant index is
  computed, enforced and documented, with the bulk-opcode/index-widening
  alternative explicitly chosen or rejected (§4.4, I8).
- **Tests:** see §8.
- **Validation:**
  `cmake --preset linux-debug` →
  `cmake --build --preset linux-debug` →
  `ctest --preset linux-debug -R "codegen|ingest|npy|diagnostic|e2e" --output-on-failure`
  → `bash scripts/smoke.sh` →
  `bash scripts/freestanding_ci.sh --preset linux-debug` →
  `bash scripts/coverage.sh`
  ([`copilot-instructions.md`](.github/copilot-instructions.md:144),
  [`docs/README.md`](docs/README.md:32),
  [`copilot-instructions.md`](.github/copilot-instructions.md:160)).
- **Definition of done:** the round-trip test passes in CI with **no Python
  interpreter required**, coverage gate green, and the wiki page for the ingestion
  path is updated in the same work item
  ([`copilot-instructions.md`](.github/copilot-instructions.md:54)).

### Phase I-B — float payloads (blocked on #305)

- **Goal:** `descr ∈ {<f4, <f8}` map to `F32`/`F64` arrays.
- **Depends on:** #305's type + codegen phases
  ([`plans/issues/10-float-type-verification.md`](plans/issues/10-float-type-verification.md:1) §8
  phases F1–F2), and on `F32`/`F64` being added to the array element allowlist —
  which #305 §5.3 explicitly *excludes* from its MVP, so **this phase requires
  its own element-allowlist issue**
  ([`type.h`](include/curlee/types/type.h:203)). Bit-exactness of the copy is the
  acceptance criterion; no rounding may be introduced by ingestion.
- **Added by review (M18a): float arrays inherit F2's chunk-codec exposure.**
  Adding `[F32; N]`/`[F64; N]` means float constants enter the VM constant pool
  and therefore the chunk codec, which is exactly the exposure #305 §5.4 / U6
  place under the compatibility review. I-B must carry that review (the same one
  F2 carries), not discover it — the bundle `.golden` files are the artefact that
  will move, and diagnostic wording is a non-guarantee while
  `bundle_format_backward_compatibility_within_major` is the promise that must
  hold ([`compatibility-policy.json`](.github/compatibility-policy.json:8),
  [`compatibility-policy.json`](.github/compatibility-policy.json:11)).
- **Acceptance criteria:** a `<f4` blob round-trips bit-exactly into `[F32; N]`
  and the emitted C uses `float`/`double` (per #305 §5.5, x86_64 only), with the
  chunk-codec/bundle review above recorded in the issue.
- **Validation:** as I-A plus `bash scripts/freestanding_ci.sh --preset linux-debug`.

### Phase I-C — large payloads / bundle embedding (separate issues, not MVP)

- Link the blob as a data image and reference it via the `extern static` handoff
  instead of emitting a literal list (§3.3).
- Embedding blobs in a bundle: touches the compatibility-guaranteed container
  ([`compatibility-policy.json`](.github/compatibility-policy.json:16)); needs its
  own issue.
- `python_ffi` (track 2 in the issue) remains out of scope until a real
  *runtime*-interop use case emerges; it is not on this roadmap.

## 8. Test plan (including the round-trip design)

> **Status (2026-09-11): implemented.** Phase I-A's plan below is shipped; the
> caps/ceilings are the measured values — **65536 elements / 512 KiB / 32766 VM
> elements** ([`emitter.cpp`](src/compiler/emitter.cpp:924)) — not the "to be
> measured" figures this section originally carried. The text is retained as the
> plan of record. See the I-A implementation log in §11.

The issue's third criterion is "export a known array from Python, ingest it, and
verify the values match inside a Curlee program" — and CI must not need a PyTorch
install ([`ci.yml`](.github/workflows/ci.yml:24) installs neither numpy nor
PyTorch). Design:

1. **Producer-side exporter, checked in:** `scripts/make_npy_fixture.py`.
   - Default mode is **stdlib-only** (`struct` + `repr`), writing a deterministic
     `.npy` v1.0 file with a 64-byte-aligned header — no numpy needed.
   - `--numpy` mode uses `numpy.save` when available, and the script asserts the
     two modes are **byte-identical** for the accepted subset. This is how the
     "export a known array from Python" step is both reproducible and honest
     about real-numpy compatibility.
   - Documented regeneration, e.g.
     `python3 scripts/make_npy_fixture.py --out tests/fixtures/ingest/w_u8_16.npy`.
2. **Checked-in golden blobs** under `tests/fixtures/ingest/`:
   - `w_u8_16.npy` — 1-D `<u1`, values `0..15` (trivially checkable);
   - `w_u4_8.npy` — 1-D `<u4`;
   - `m_u8_2x8.npy` — rank-2 `<u1`, to lock the row-major flattening rule;
   - malformed siblings: `bad_magic.npy`, `v2.npy`, `fortran.npy`,
     `rank3.npy`, `truncated.npy`, `trailing.npy`, `shape_mismatch.npy`,
     `kind_mismatch.npy`, `oversized.npy`; **added by review (I7/I8/I9):**
     `too_many_elements.npy` (the element cap), `too_many_bytes.npy` (the byte
     cap), `vm_ceiling.npy` (the u16 constant-index ceiling),
     `u64_over_2_32.npy` and `u64_over_2_63.npy` (the `[U64; N]` value domain).
3. **Value round-trip inside Curlee (the AC).** **Revised by review (I10):** the
   earlier text said the existing `tests/run` harness "asserts the exact
   integer". It does not, and a `tests/run` fixture alone therefore cannot
   satisfy AC3. The harness at
   [`tests/e2e_tests.cpp`](tests/e2e_tests.cpp:37) only checks that lex, parse,
   resolve, type-check, verify and the VM run **succeed** — the `run_vm` branch
   at [`tests/e2e_tests.cpp`](tests/e2e_tests.cpp:78) — plus the span shape of a
   `.fail.curlee` runtime error
   ([`tests/e2e_tests.cpp`](tests/e2e_tests.cpp:43)). There is **no value or
   stdout assertion anywhere in that harness**. The executable artefacts for AC3
   are therefore:
   - **Authoritative (exact values) — the golden path:** a new
     `tests/cli_diagnostics/run_ingest_u8_16.stdout.golden` (plus
     `.stderr.golden`) driven by a `curlee run` case in
     [`tests/cli_diagnostics_golden_tests.cpp`](tests/cli_diagnostics_golden_tests.cpp:1),
     which captures stdout, compares it to the `.stdout.golden` and asserts the
     process exit code
     ([`tests/cli_diagnostics_golden_tests.cpp`](tests/cli_diagnostics_golden_tests.cpp:770));
     the existing pattern is
     [`tests/cli_diagnostics/run_array_vm.stdout.golden`](tests/cli_diagnostics/run_array_vm.stdout.golden:1).
     The program prints a value derived from several elements (e.g.
     `w[0] * 100 + w[15]`), so the printed line **is** the round-trip assertion.
   - **Supplementary (executes at all):** `tests/run/ingest_u8_16.curlee` stays.
     `tests/run/` **is** auto-globbed — the harness walks the directory
     ([`tests/e2e_tests.cpp`](tests/e2e_tests.cpp:132)) with a `.curlee` extension
     filter ([`tests/e2e_tests.cpp`](tests/e2e_tests.cpp:139), and
     `*.fail.curlee` means expected VM failure at
     [`tests/e2e_tests.cpp`](tests/e2e_tests.cpp:43)) — so it needs no wiring, but
     it proves *execution*, not *value*. Both are kept.
   - **Codegen golden (authoritative for the emitted data):**
     `tests/codegen/ingest_u8_16.curlee` + `.expected` asserting the exact braced
     initializer text, driven by the existing harness
     ([`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:60)). `tests/codegen/`
     is **not** auto-discovered: the fixture name must be added to the hard-coded
     array at [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:160) (or, if it
     needs `--define`s, to the `run_positive_define_case` call at
     [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:175)) **and** to the
     synced comment list at
     [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:146) that the
     orphan-golden audit reads, or
     [`scripts/check_orphan_goldens.py`](scripts/check_orphan_goldens.py:1) fails.
   - **`[U64; N]` value-domain cases (I9) — as shipped.** A codegen golden whose
     top element is **`2^32 − 1`** (the top of the accepted domain: `static
     uint64_t u[8] = {1, 2, 3, 4, 5, 6, 7, 4294967295};`,
     [`codegen_tests.cpp`](tests/codegen_tests.cpp:241)); a **rejection** golden
     for an element `>= 2^32` (`ingest_u64_over_2_32.golden`); and a rejection
     golden for an element `>= 2^63` on the VM path (unrepresentable as
     `int64_t`, `ingest_u64_over_2_63.golden`). The earlier "above 2^32
     round-trip" wording is superseded — see §3.2.
   - **`<u8` round-trip width case (I9):** a `tests/run` + golden pair whose
     values exercise a magnitude the `0..15` fixtures do not — this is the case
     the earlier draft's fixture choice hid.
   - **Not** a contract-level check — a contract mentioning the global array is
     *rejected* today
     ([`check_static_contract_global.curlee`](tests/fixtures/check_static_contract_global.curlee:3)).
     If the follow-up opacity issue (§6) lands, add the contract form then.
4. **Diagnostics goldens:** `tests/diagnostics/ingest_*.curlee` + `.golden` using
   the `[[span]]` marker convention
   ([`tests/diagnostics/README.md`](tests/diagnostics/README.md:3)), registered in
   the existing golden TU
   ([`tests/diagnostic_golden_tests.cpp`](tests/diagnostic_golden_tests.cpp:1)) —
   one golden per §4.3 row at minimum. **Added by review:** the set must cover the
   rows this revision introduced — the **byte cap** (`too_many_bytes`, I7), the
   **VM element ceiling** (`vm_ceiling`, I8) and the two **`[U64; N]` value-domain**
   rows (`u64_over_2_32`, `u64_over_2_63`, I9) — not only
   shape/kind/position/magic/version.
5. **Truncation/fuzz robustness:** a unit test feeding truncated prefixes of a
   valid blob (every prefix length must fail cleanly, never partially ingest) and
   a fuzz-regression seed pair under `tests/fuzz_regressions/<area>/` — the
   existing convention: `lexer`, `parser`, `verification`, `vm` — replayed by
   [`tests/fuzz_regression_tests.cpp`](tests/fuzz_regression_tests.cpp:1), in the
   spirit of the bundle fuzz target ([`tests/bundle_fuzz.cpp`](tests/bundle_fuzz.cpp:1)).
6. **Orphan-golden hygiene:** [`scripts/check_orphan_goldens.py`](scripts/check_orphan_goldens.py:1)
   must stay clean with the new fixtures.
7. **Coverage:** `bash scripts/coverage.sh` back to the enforced level
   ([`copilot-instructions.md`](.github/copilot-instructions.md:160)).

## 9. Non-goals (explicit)

- **Full `python_ffi`** and any live/runtime Python interop (track 2 in the
  issue).
- **Any network download** at build or run time; no remote registries
  ([`Modules-and-Imports.md`](wiki/Modules-and-Imports.md:24)).
- **Tensors, matmul, reductions, quantisation schemes, any numerical stdlib.**
  Ingestion loads a flat array; it does not interpret it.
- **Float element kinds and `F32`/`F64` arrays** outside Phase I-B (which is
  blocked on #305 *and* on an element-allowlist expansion).
- **Ingesting into local `let` arrays**, function parameters, struct fields, enum
  payloads or return values — module-level `static` arrays only.
- **Writing/exporting** arrays from Curlee (one direction only).
- **Bundle embedding** of blobs (Phase I-C) and **provenance/verification of the
  data** (never — see §5.1).
- **Multi-file/streaming/huge datasets**; the cap in §3.3 is deliberate.

## 10. Open risks

| Risk | Mitigation |
|---|---|
| Emitted literal lists inflate the PVH image load size (`.data` not `.bss`) | Measure in I-A against the freestanding CI flow ([`freestanding_ci.sh`](scripts/freestanding_ci.sh:80)); escalate to Phase I-C linking if it bites |
| Compile time for a 65536-element literal list | Measure; lower the cap if needed (cap is a documented MVP choice, §3.3) |
| The 4096-element cap ([`codegen.cpp`](src/codegen/codegen.cpp:1231)) is enforced in a *different* code path than the new one, so a future refactor could silently re-cap ingestion | Explicit acceptance criterion: ingestion is not subject to the repeat-list cap; a test with >4096 elements locks it |
| Rank-2 row-major flattening is a silent-corruption hazard if documented loosely | Locked by `m_u8_2x8.npy` + an assertion in the spec (§3.2) and a test |
| Path resolution diverging from import roots (two different "where is this file" rules) | Reuse import root #1 semantics ([`Modules-and-Imports.md`](wiki/Modules-and-Imports.md:103)) and document it in the same wiki page |
| Users believing ingested data is verified | §6 + the wiki page must say it is not, prominently |
| `.npy` 2.0/3.0 files rejected → consumer confusion | Version-specific diagnostic with the accepted versions named |
| **Added by review (I8):** a silent constant-index wrap past 65536 constants on the VM path | Enforce and document the ~32766-element VM ceiling (§4.4) with its own diagnostic and a `vm_ceiling.npy` golden; choose the bulk-opcode/widening route explicitly if the ceiling is unacceptable |
| **Added by review (I9):** ingested `[U64; N]` values outside `0 <= value < 2^32` (or `>= 2^63`) crossing into codegen or the VM | Apply the existing `Int`→`U64` domain rule in the reader with the existing diagnostic (§3.2, §4.3); `u64_over_2_32.npy` / `u64_over_2_63.npy` goldens |
| **Added by review (I7):** the cap drifting because it is stated in only one unit | §3.3 states elements **and** bytes; both are enforced and both have a golden (`too_many_elements.npy`, `too_many_bytes.npy`) |

## 11. Uncertainties (explicitly not resolved)

**Revised by review (2026-09-11):** U2 and U6 are now *decided or bounded* by
this revision and are annotated below; U7 is new and is an explicit open
decision. U1, U3, U4, U5 are unchanged.

| # | Uncertainty | How to resolve |
|---|---|---|
| U1 | Whether a Curlee *contract* can ever reference an ingested array's elements. Current evidence says no, twice over ([`check_static_contract_global.curlee`](tests/fixtures/check_static_contract_global.curlee:3), [`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:56)) | Confirm during I-A by attempting the contract form; the round-trip AC is designed not to depend on it |
| U2 | Exact behaviour of `ArrayNew` + N×`ArraySet` at the ceiling (bytecode size, VM flags) | **Resolved in I-A (measured).** The u16 constant index makes the VM path ceiling exactly **32766** elements (`N <= (65536 − 3) / 2`, [`emitter.cpp`](src/compiler/emitter.cpp:924)), strictly below the 65536-element reader cap and enforced with its own diagnostic; pinned by `tests/cli_diagnostics/run_vm_ceiling.stderr.golden`. The bulk-opcode / index-widening alternative was **not** taken, so the "no bytecode layout change" claim stands. |
| U3 | PVH load-size impact of literal-list `.data` for the 64 KiB case | Measure with the freestanding CI flow |
| U4 | Whether real `numpy.save` output is byte-identical to the stdlib writer for the accepted subset (header padding choices, `descr` spelling) | Run `scripts/make_npy_fixture.py --numpy` vs default on a machine with numpy; the script asserts identity |
| U5 | Whether the path-resolution root should be the source file's directory or the entry file's directory when they differ | Decide in I-A; recommend source-file directory (matches import root #1) and document |
| U6 | Whether `ingest` needs a lexer token at all | **Decided by this revision (M18b, §4.1): no lexer token.** `ingest` is a *contextual* keyword — the parser matches the identifier only in the static-array-initializer position. Re-open only if one-token lookahead proves ambiguous there. |
| U7 | **Open decision (review I9): should `<u8` stay in Phase I-A?** Retaining it carries the value-domain restrictions of §3.2 (`0 <= value < 2^32` from the existing `Int`→`U64` gate, and `< 2^63` for VM representability). Dropping it defers the full 64-bit range to Phase I-C's linked-data-image path, at the cost of I-A covering one fewer dtype. | **Not decided here.** Stated with its cost rather than silently chosen; the recommendation is to keep `<u8` in I-A with the restrictions documented and tested (above), because dropping it removes the only wide-integer path from the MVP. The owner must confirm before the I-A issue is filed. |

### Evidence log (verified 2026-09-11)

The environment the verification-facing claims in this spec rest on. Environment:
system shared `libz3` **4.13.3.0**; `curlee 1.3.0 sha=34891536 build=Debug`. The
`CMakeCache.txt` and header lines were opened and confirmed directly while
folding this evidence in; the `pkg-config` / `ldd` / `nm` outputs are from the
verification pass.

| Fact | Command | Result |
|---|---|---|
| Effective Z3 version | `pkg-config --modversion z3` | `4.13.3.0` (system shared library; the vendored `z3-4.12.5` FetchContent pin is unused) |
| Version header | `grep -n 'Z3_FULL_VERSION' /usr/include/z3_version.h` | `#define Z3_FULL_VERSION "4.13.3.0"` (line 7) |
| Build uses system Z3 | `grep -n 'CURLEE_USE_SYSTEM_Z3\|PC_Z3_VERSION' build/linux-debug/CMakeCache.txt` | `CURLEE_USE_SYSTEM_Z3:BOOL=ON` (:297); `PC_Z3_VERSION:INTERNAL=4.13.3.0` (:637) |
| Linked library | `ldd ./build/linux-debug/curlee \| grep -i z3` | `libz3.so.4 => /lib/x86_64-linux-gnu/libz3.so.4` |
| FPA header split | `grep -c 'Z3_fpa_' /usr/include/z3_api.h` | 0 — the FPA C API declarations are in `/usr/include/z3_fpa.h` |
| FPA exported symbols | `nm -D --defined-only /usr/lib/x86_64-linux-gnu/libz3.so \| grep -c 'Z3_mk_fpa_'` | 63 |
| Vendored pin unused | `ls third_party` | no such directory — `GIT_TAG z3-4.12.5` is only the fallback for hosts with no system Z3 |

This touches this spec only indirectly: ingestion adds **no** new solver theory
(§5.1), so the effective Z3 version does not change the I-A guarantees. It is
recorded so both plan docs state the same environment.

### Review log (2026-09-11)

An **independent adversarial technical review** was run over this spec and
[#305's decision doc](plans/issues/10-float-type-verification.md:1) by a separate
session. Verdict: **CHANGES REQUIRED** — the core direction (the `.npy` format
decision, the `ingest(...)` surface, the shape/kind checking, the provenance
boundaries, and the phase split) was judged sound and retained. Recorded here so
the revision history is auditable alongside the evidence log above.

| Item | What changed in this revision |
|---|---|
| I7 | §3.3's cap is now stated in **bytes and elements** (65536 elements / 512 KiB payload / 512 KiB + preamble file), and the "matches the 64 KiB static-buffer precedent" rationale is **inverted**: that precedent is a `{0}` `.bss` zero-fill (§2.2b, §4.5), not a literal list. |
| I8 | §4.4 now documents the **u16 constant-index ceiling** (`emit_constant` → `emit_u16`, ~32766 elements on the VM path) and states that the bulk-opcode / index-widening alternative **withdraws** the "no bytecode layout change" claim and carries a compatibility review. New diagnostic row + fixture + AC. |
| I9 | §3.2 now states the **`[U64; N]` value domain**: VM elements are `int64_t` (`< 2^63`), and the existing `Int`→`U64` gate (`0 <= value < 2^32`) applies to ingested values with the same diagnostic. New §4.3 rows, fixtures and tests; the "drop `<u8`" alternative is U7. |
| I10 | §8 item 3 retargeted: the **value assertion lives in the golden path** (`tests/cli_diagnostics_golden_tests.cpp` + `.stdout.golden`), because `tests/run` only checks success and `.fail.curlee` spans. |
| M18a | Phase I-B now notes that float **arrays** inherit F2's chunk-codec/bundle exposure (§4.6 names). |
| M18b | §4.1's `ingest` framing is now a **decision** (contextual keyword, IDENT-matched production) with the single criterion for overturning it; U6 closed. |
| B4 | §6 gains the **symmetric disclosure** pointing at #305 §4.6, so a reader of either doc learns that no weight-dependent contract is verifiable under the two decisions. |
| — | Unchanged by review, deliberately: the `.npy` (v1.0, LE, C-order) decision and the accepted subset; the `ingest(...)`-only-in-a-static-initializer surface; the declared-`[T; N]`-is-shape / blob-is-data rule; the row-major rank-2 rule; the "no provenance, no value claims" boundary; the I-A/I-B/I-C split. |

### I-A implementation log (2026-09-11)

**Phase I-A (integer-kind constant-array ingestion) is implemented and verified.**
Tracker issue **#311** (the implementation issue for #306 track 1). Float payloads
(I-B) and the toolchain/embedding work (I-C) are **not** shipped. Every
`file:line` below was opened and confirmed during this close-out; the gate numbers
are as reported by the I-A session.

**What I-A delivered (concise):**

- **`.npy` v1.0 reader** — a pure byte reader with no file I/O and no global state
  ([`npy_reader.h`](include/curlee/interop/npy_reader.h:12)), accepting
  `descr ∈ {|u1, <u2, <u4, <u8, <i8}`
  ([`npy_reader.h`](include/curlee/interop/npy_reader.h:42)), little-endian, C
  order, rank 1 or 2, with row-major flattening; the payload decodes to raw
  little-endian bit patterns
  ([`npy_reader.cpp`](src/interop/npy_reader.cpp:491)).
- **`ingest(<string literal>)`**, accepted **only** as the initializer of a
  module-level `static` array; anywhere else it is a span-precise hard error
  ([`ingest.cpp`](src/resolver/ingest.cpp:280)).
- **The path rule of §4** (lexical checks + canonical containment + regular-file
  check + control-character rejection + one descriptor with a `(dev, ino)`
  identity check), implemented in [`ingest.cpp`](src/resolver/ingest.cpp:268).
- **Caps/ceilings, as measured (this replaces every "to be measured" wording,
  e.g. §10 U2):** element cap **65536**
  ([`ingest.cpp`](src/resolver/ingest.cpp:26)); byte cap **512 KiB = 524288**
  ([`ingest.cpp`](src/resolver/ingest.cpp:27)); and the **VM constant-pool ceiling
  of 32766 elements** (`N <= (65536 − 3) / 2`,
  [`emitter.cpp`](src/compiler/emitter.cpp:924)), which is the binding limit on
  the VM path and is enforced with its own diagnostic
  (`tests/cli_diagnostics/run_vm_ceiling.stderr.golden`).
- **Check ordering: kind → shape → byte cap → element cap → payload length.**
  Declared kind vs blob `descr` first
  ([`ingest.cpp`](src/resolver/ingest.cpp:418)), then element-count/shape
  ([`ingest.cpp`](src/resolver/ingest.cpp:424)), then the byte cap and the element
  cap ([`ingest.cpp`](src/resolver/ingest.cpp:430)), and only then the exact
  payload length ([`ingest.cpp`](src/resolver/ingest.cpp:443)). The order is
  deliberate and documented ([`npy_reader.h`](include/curlee/interop/npy_reader.h:83)):
  the ceilings are decidable from the header alone, so an oversized blob reports
  the ceiling rather than a truncation — which is what makes the spec's own
  examples (`shape_mismatch`, `too_many_bytes`, `too_many_elements`) reproduce
  with the wording they document.
- **CRLF rejected / trailing comma tolerated.** A CRLF-terminated header is outside
  the accepted subset (`tests/cli_diagnostics/ingest_crlf_header.golden`), while
  the trailing comma NumPy emits is tolerated with empty stderr
  (`tests/cli_diagnostics/ingest_trailing_comma.golden`; the leniency is wired at
  [`cli_diagnostics_golden_tests.cpp`](tests/cli_diagnostics_golden_tests.cpp:2268)).
- **Generator + blobs.** A stdlib-only generator with an optional `--numpy`
  cross-check produced the checked-in blobs and malformed siblings under
  `tests/fixtures/ingest/` ([`scripts/make_npy_fixture.py`](scripts/make_npy_fixture.py));
  the reader's own tests include an **exhaustive prefix-truncation sweep** — every
  prefix of a valid blob must fail cleanly
  ([`npy_reader_tests.cpp`](tests/npy_reader_tests.cpp:249)).
- **Intentionally header-only oversized fixtures.** `too_many_elements.npy` and
  `too_many_bytes.npy` carry a valid header and no full payload, which is
  legitimate precisely because the ceilings are decided from the header before any
  payload read (the ordering above); the goldens assert the ceiling wording, not a
  truncation.
- **The §3.2 / §4.5 contradiction, and how it was resolved.** §3.2 asked for a
  round-trip case **above 2^32**, while §4.5 said the existing `Int`→`U64` gate
  (`0 <= value < 2^32`) rejects an out-of-domain element *before* emission — the
  two cannot both hold. Shipped resolution: the **top of the accepted `[U64; N]`
  domain is `2^32 − 1`**, asserted by the codegen test
  (`static uint64_t u[8] = {1, 2, 3, 4, 5, 6, 7, 4294967295};`,
  [`codegen_tests.cpp`](tests/codegen_tests.cpp:241)), and a value `>= 2^32` is a
  **rejection** case (`ingest_u64_over_2_32.golden`), not a round-trip. A value
  `>= 2^63` is rejected as VM-unrepresentable (`ingest_u64_over_2_63.golden`).
  §3.2's "round-trip above 2^32" wording is therefore superseded by the shipped
  domain, as the I-A phase was required to do.

**The I-A verification defects (defect → cause → fix → pinning artefact).**

| Defect | Cause | Fix | Pinning artefact |
|---|---|---|---|
| A symlink whose target escaped the declaring directory could be ingested (relative or absolute) — the outside file's bytes entered the program | The path rule was **lexical only** (relative, no `..`, not absolute), and a symlink satisfies it | Canonicalise the resolved path and require containment inside the canonical declaring directory | [`ingest_robustness_tests.cpp`](tests/ingest_robustness_tests.cpp:207) (escaping symlink + absolute symlink) |
| A directory / FIFO / device named by the path could reach `open` and block or misbehave | No regular-file requirement | `::stat` by name first (never blocks on a FIFO) plus a `fstat` on the descriptor, both requiring a regular file | [`ingest_robustness_tests.cpp`](tests/ingest_robustness_tests.cpp:140); golden `tests/cli_diagnostics/ingest_directory.golden` |
| A **TOCTOU escape**: the containment check and the payload read were both by *name*, so a writer inside the directory could swap the blob for an escaping symlink between them — reproduced as a silent `curlee run: result 41` from the *outside* file | Check and read did not share a filesystem object | Open **once** (`O_NOFOLLOW | O_NONBLOCK`), `fstat` the descriptor, require the same `(st_dev, st_ino)` the check saw, re-establish containment **from the descriptor**, and read through that descriptor | [`ingest_robustness_tests.cpp`](tests/ingest_robustness_tests.cpp:285) (the probabilistic swap harness) |
| A NUL (or other control byte) in the path literal would silently truncate the string before `open(2)`, reading a *different* file with no diagnostic | The literal was passed to `open` unvalidated | Reject control characters with a span-precise diagnostic before any filesystem call | [`ingest_robustness_tests.cpp`](tests/ingest_robustness_tests.cpp:344) (raw-NUL case) |

**Standing boundary (not a defect):** a **hard link** whose inode lies outside the
declaring directory but whose *name* is inside it remains readable. A path rule
cannot see inode provenance; this is stated in §4 rather than silently assumed.

**Not shipped (I-A boundary):** float payloads (`<f4`/`<f8`) and
`[F32; N]`/`[F64; N]` (I-B — needs #305 and the element-allowlist expansion #310);
`--ingest-root` / `--ingest-hash`; large-payload linking and bundle embedding (I-C).

**Gates at the end of the work** (as reported; this close-out had no shell and did
**not** re-run them): `ctest --preset linux-debug` **105/105**;
`scripts/smoke.sh` **passed**; `scripts/freestanding_ci.sh` **passed**;
`scripts/check_orphan_goldens.py` **0 orphans**; `scripts/quality_audit.py`
**49 total violations, all soft, +2 net** versus the pre-work baseline;
**coverage chronically red** (≈91.5% line vs the 94% script default and the 100%
CI target) under issue **#302**. No pre-existing golden was modified or deleted.
**Value assertions** live in the `tests/cli_diagnostics` stdout/exit goldens
(`run_ingest_u8_16.*`, `run_ingest_kinds.*`, `run_ingest_u8_5000.*`), because the
`tests/run` harness asserts success only (I10).

**I-A status:** implemented and committed on branch
`issues/305-306-float-and-ingest`; **unpushed** (the branch has no upstream;
`origin/develop` exists and has diverged).

## 12. Gating note

Implementation requires a follow-up issue labelled `status:ready`
([`copilot-instructions.md`](.github/copilot-instructions.md:81)). **Status
correction (2026-09-11):** that follow-up was **#311**, and phase I-A is now
implemented and committed on branch `issues/305-306-float-and-ingest`
(**unpushed**); #306 itself was `status:needs-spec` / `milestone:post-mvp` when
this spec was written. Any change that alters what
the verifier can prove needs an Issue + tests + a wiki update
([`copilot-instructions.md`](.github/copilot-instructions.md:24)) — which is why
§5.1/§6 route the "contracts over ingested data" idea to a separate issue (#312)
rather than assuming it here.

## 13. Blast radius on the wiki

**Status correction (2026-09-11): the wiki pages below are now committed in the
wiki repo (three commits, unpushed), not pending.**

- [`wiki/Modules-and-Imports.md`](wiki/Modules-and-Imports.md:1) — **recorded and
  shipped-framed**: the ingestion path is documented as *implemented for integer
  element kinds*, with its (lack of) provenance guarantees, on the same page
  because the feature is a deterministic *local-root file resolution* rule
  ([`Modules-and-Imports.md`](wiki/Modules-and-Imports.md:103)); imports and
  ingestion differ only in what is being resolved (source modules vs data). No new
  wiki page was warranted.
- [`wiki/Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:1) —
  **recorded** with the I-A shipped surface and the I-B/I-C exclusions.
- [`wiki/Language-Syntax.md`](wiki/Language-Syntax.md:1) — **recorded** for the
  shipped `ingest(...)` initializer form, alongside the shipped float syntax.
- [`wiki/Verification-Scope.md`](wiki/Verification-Scope.md:1) — **§4.7 (the float
  fragment) now exists** in the wiki repo (three commits, unpushed). Ingestion does
  **not** change what is provable (§5.1), so no ingestion-specific fragment change
  is required for I-A; the page *will* need an update if the §6 opacity follow-up
  (#312) lands.
- `wiki/Home.md` — no navigation change needed; no new pages are created.

## 14. Acceptance criteria for #306 track 1 (traceability)

| Issue criterion | Where satisfied |
|---|---|
| A documented interchange format (reuse if one fits) | §3 (`.npy` 1.0 subset, with the survey in §2.3) |
| A build-time step that ingests that format and emits Curlee constant array data of the declared shape | §4.1–§4.5, Phase I-A (§7) |
| A round-trip test: export from Python, ingest, verify values match inside a Curlee program | §8 items 1–3 — **Revised by review (I10: the value check is the `tests/cli_diagnostics` stdout/exit golden, not the `tests/run` harness)** |
| A wiki page describing the ingestion path and its (lack of) verification guarantees | [`wiki/Modules-and-Imports.md`](wiki/Modules-and-Imports.md:1) update + §5.1/§6 of this doc |
