# Title: Floating-point type (`F32`/`F64`) and its verification strategy — the decision doc

Issue: https://github.com/w4ffl35/curlee/issues/305 (label `status:needs-spec`, `milestone:post-mvp`)

Related follow-up work cited in the issue: #268 (assignment statements), and the
existing pattern docs [`plans/issues/07-assignment-statements.md`](plans/issues/07-assignment-statements.md:1)
and [`plans/issues/09-bitwise-ops.md`](plans/issues/09-bitwise-ops.md:1).

> **Status: decision accepted; F1 + F2 + F3 all implemented, committed on branch
> `issues/305-306-float-and-ingest`, not yet pushed.** The decision is documented
> and accepted here, and all three layers are now implemented and adversarially
> verified:
> - **F1 (front end)** — `F32`/`F64` literals, the two type names (no bare
>   `Float`), the arithmetic/comparison type rules, explicit-only `f32(...)`/
>   `f64(...)` conversions, and span-precise hard errors for every out-of-scope
>   float construct; float programs pass `curlee check`.
> - **F2 (execution)** — float values compute: new VM `ValueKind`s, 13 float
>   opcodes ([`bytecode.h`](include/curlee/vm/bytecode.h:95)), a shortest-round-trip
>   decimal formatter ([`float_format.h`](include/curlee/base/float_format.h:37)),
>   chunk constant kinds 4/5 (v2-gated), and x86_64 freestanding `float`/`double`
>   emission, including `curlee build --link` (issue #314: the boot stub now
>   enables SSE, so the kernel compiles with SSE2 and agrees with the VM).
>   **i386 freestanding keeps the §5.5 hard error** (the boot flag set
>   `-mno-sse -mno-sse2` forces x87 and would make the kernel disagree with the
>   verified VM).
> - **F3 (verification)** — float contracts via the §4.3 linear real model with an
>   error budget; [`check_float_contract_linear.curlee`](tests/fixtures/check_float_contract_linear.curlee:1)
>   verifies end to end. Four false proofs found by the F3 verification were
>   fixed. Standing limitations: the §4.6 weighted-sum limit (a symbolic
>   weight × state product is out of fragment), computed-float equality, and the
>   other items named in the §11 F3 log.
> Details: the §11 F1, F2 and F3 implementation logs; the §12.2 table records the
> tracker state. The workspace changes are **committed on the branch and
> unpushed**, not uncommitted.

## 1. Problem statement / motivation

Curlee's verified fragment has no floating-point or real-number type. Every type
in the language today is an integer or a boolean: `TypeKind` is `Int, Bool,
String, Unit, Capability, Vec, Set, Struct, Enum, U8, U16, U32, U64, Phys,
Array` ([`type.h`](include/curlee/types/type.h:19)) and the only numeric core
types resolvable from source names are `Int, Bool, String, Unit, U8, U16, U32,
U64` ([`type.h`](include/curlee/types/type.h:210)). The arithmetic type rule is
literally "arithmetic operators expect Int operands"
([`type_check.cpp`](src/types/type_check.cpp:813)), and the predicate
type system has exactly two sorts, `Int` and `Bool`
([`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:43)).

That is a hard blocker for any numerical/scientific or ML workload, not a
missing convenience.

**Concrete consumer (from #305).** A sibling project — a spiking neural network
toolkit for lunar-rover vision, trained on real event-camera data — is
evaluating Curlee/JOE as a future high-assurance inference runtime.
"Formally-verified drivers *and* a formally-verified model runtime" is the
differentiator for a safety-critical space deployment. Today it is impossible:
SNN membrane potentials, weights and thresholds are all floating point, and
there is no way to express them in the language, let alone verify contracts over
them. #306 (constant-array ingestion) depends on this issue for anything beyond
integer weights
([`plans/issues/11-constant-array-ingestion.md`](plans/issues/11-constant-array-ingestion.md:1)).

**Revised by review (B4) — what the MVP does *not* deliver for this consumer.**
The motivation above is the *goal*; it is not the MVP deliverable. The SNN cell
the consumer actually runs needs `Σ wᵢ·xᵢ` with the weights arriving from a
checkpoint, and under the two decisions taken together (this doc + #306) **no
weight-dependent contract is verifiable**. §4.6 states the gap precisely and
routes the missing capability to a follow-up issue. Do not read this section as
a promise that #305's acceptance criterion 2 covers that cell.

The MVP scope and the two candidate verification strategies come from the issue
body; this document decides between them and pins the day-one IEEE-754 questions
the issue explicitly demands.

## 2. Current-state grounding (all claims cited to source)

### 2.1 Types

- `TypeKind` enumerates every type kind ([`type.h`](include/curlee/types/type.h:19));
  `U8/U16/U32/U64` exist but are freestanding-only element kinds — the
  array-element allowlist is `Int, U8, U16, U32, U64` exactly, and it is
  explicit that Bool arrays are out of MVP scope
  ([`type.h`](include/curlee/types/type.h:203)).
- `Type` carries `kind`, `name`, `element_kind`, `element_name`, `array_len`
  ([`type.h`](include/curlee/types/type.h:50)); equality is structural
  ([`type.h`](include/curlee/types/type.h:64)).
- Diagnostics stringify via `to_string(TypeKind)` ([`type.h`](include/curlee/types/type.h:119))
  and `to_display_string` for array types ([`type.h`](include/curlee/types/type.h:184)).
- There is exactly one place core scalar type names are resolved
  ([`type.h`](include/curlee/types/type.h:210)) and one place array element
  kinds are validated ([`type.h`](include/curlee/types/type.h:203)) — a new
  primitive touches a small, known surface.

### 2.2 Lexer and parser: literals are integer-only

- The lexer enters number scanning only on `std::isdigit` and consumes `[0-9_]+`,
  plus hex digits once `0x` has been seen. `_` or a `0x` prefix forcibly sets
  `phys_addr_form`, which is what produces `PhysAddrLiteral`; everything else
  becomes `IntLiteral` ([`lexer.cpp`](src/lexer/lexer.cpp:52),
  [`lexer.cpp`](src/lexer/lexer.cpp:59),
  [`lexer.cpp`](src/lexer/lexer.cpp:87)).
- **Pre-F1 state (the grounding this decision was made against; F1 has since
  changed it).** There was no handling of `.` or `e`/`E` inside numbers, so `1.5`
  lexed as `IntLiteral("1")`, `Dot`, `IntLiteral("5")` and `1e3` as
  `IntLiteral("1")`, `Identifier("e3")`. F1 added a `FloatLiteral` token with
  fractional and exponent forms (and a bare `1.` is now a lex error); see the §11
  F1 implementation log for the current behaviour.
- `TokenKind` has exactly two numeric kinds: `IntLiteral` and `PhysAddrLiteral`
  ([`token.h`](include/curlee/lexer/token.h:21), [`token.h`](include/curlee/lexer/token.h:25));
  the comment there states the design intent that "generic expression consumers
  (emitter, verifier) never see non-decimal lexemes".
- `parse_type` handles `[T; N]`, `cap …`, a bare identifier, and `Ident<arg>`
  ([`parser.cpp`](src/parser/parser.cpp:674), [`parser.cpp`](src/parser/parser.cpp:714),
  [`parser.cpp`](src/parser/parser.cpp:762)). Array lengths are folded from
  literals and `--define` build constants, with an overflow guard
  ([`parser.cpp`](src/parser/parser.cpp:665)).
- Integer literal AST nodes keep a lexeme **string**, not a value: `IntExpr`
  ([`ast.h`](include/curlee/parser/ast.h:114)). A float literal therefore needs
  either a new node or a documented lexeme convention, and float literals cannot
  reuse the "decimal integer lexeme" invariant that downstream consumers rely on.

### 2.3 Verification: Int/Bool only, QF_LIA + a bit-vector excursion

- The documented MVP fragment is "quantifier-free linear integer arithmetic +
  booleans (roughly: QF_LIA) plus equality"
  ([`Verification-Scope.md`](wiki/Verification-Scope.md:93)); `Int` maps to Z3
  `Int`, `Bool` to Z3 `Bool` ([`Verification-Scope.md`](wiki/Verification-Scope.md:97)).
- Predicate lowering has exactly two predicate sorts and three variable maps
  (`int_vars`, `bool_vars`, `array_vars`) — and the array map is explicitly
  unusable from predicates: "predicates are Int/Bool-only and cannot reference
  array elements"
  ([`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:56)).
- Every arithmetic/comparison case in the predicate path demands `Int`
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:271),
  [`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:249)). The
  `*` case rejects two symbolic non-literal factors with `non-linear
  multiplication is not supported`
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:291)).
- The fragment has **already** been extended once beyond pure LIA: bitwise ops on
  `Int` are lowered through Z3's bit-vector theory via `int2bv(64, x)` /
  `bv2int(_, signed)` ([`checker.cpp`](src/verification/checker.cpp:1943),
  [`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:334)) and
  the wiki documents the model
  ([`Verification-Scope.md`](wiki/Verification-Scope.md:120)). That is the
  precedent for *how* a fragment extension is allowed to happen (see §3).
- There is also an existing **opt-in power mode**: `CURLEE_VERIFY_HIGHER_POWER=1`
  relaxes the non-linear-multiplication rule while keeping "unsupported
  constructs still produce hard diagnostics" and "solver `unknown` remains a
  verification failure path"
  ([`Verification-Scope.md`](wiki/Verification-Scope.md:131)). This is the
  exact mechanism shape the Float decision reuses for its escalation path.
- The solver wrapper is minimal: a bare `z3::solver` over a `z3::context`
  ([`solver.cpp`](src/verification/solver.cpp:9)), `check()` maps Z3 results onto
  `Sat/Unsat/Unknown` ([`solver.cpp`](src/verification/solver.cpp:35)). **No
  `set-logic`, no timeout, no resource limit is configured anywhere.** An
  obligation is discharged by asserting its negation and requiring `unsat`. The
  generic obligation check is `check_obligation`
  ([`checker.cpp`](src/verification/checker.cpp:2447)), which pushes the facts
  and then `solver_.add(!obligation)`
  ([`checker.cpp`](src/verification/checker.cpp:2460)) — **Revised by review
  (M16):** the earlier citation pointed at `checker.cpp:2422`, which is inside
  `check_array_index_bounds` ([`checker.cpp`](src/verification/checker.cpp:2411)),
  one function early. `unknown` is surfaced to the user as a failure
  ("… (solver returned unknown)",
  [`checker.cpp`](src/verification/checker.cpp:2473)) — fail-closed, which is
  correct, but it means an undecided theory shows up as a *spurious verification
  failure on a legitimate program*.
- **Revised by review (M11):** the verifier's cost model is a *symbolic WCET
  model*, not an arithmetic-operation counter, and §4.3 does **not** use it.
  `CostModel` ([`cost_model.h`](include/curlee/verification/cost_model.h:18))
  assigns one fuel unit per statement/expression *instruction* (`let`, `if`,
  `while`, call, `return`, expression statement —
  [`cost_model.h`](include/curlee/verification/cost_model.h:18)) and would count
  loads and jumps as well, with a fail-closed policy for unbounded loops
  ([`cost_model.h`](include/curlee/verification/cost_model.h:70)). The float
  error budget is derived per operator from the expression tree (§4.3 step 3).
- **Citation rule:** `src/verification/checker.cpp` is the live verifier
  implementation, so every verifier citation in this document points there.

### 2.4 Z3 version, and whether FPA is reachable in this build

- The build prefers a **system** Z3 (`CURLEE_USE_SYSTEM_Z3` defaults `ON`,
  [`CMakeLists.txt`](CMakeLists.txt:50) → `find_package(Z3)`,
  [`CMakeLists.txt`](CMakeLists.txt:54)), resolved by `cmake/FindZ3.cmake`
  through pkg-config / `find_library`
  ([`FindZ3.cmake`](cmake/FindZ3.cmake:8)).
- When no system Z3 is found, CMake **fetches and builds Z3 4.12.5**:
  `GIT_TAG z3-4.12.5` ([`CMakeLists.txt`](CMakeLists.txt:69), wrapped into
  `Z3::Z3` at [`CMakeLists.txt`](CMakeLists.txt:86)). A dedicated CI job exists
  to prove that path works with no `libz3-dev` installed
  ([`ci.yml`](.github/workflows/ci.yml:79), [`ci.yml`](.github/workflows/ci.yml:96)).
  The same pin is described in [`SECURITY.md`](SECURITY.md:50). **This is an
  unused fallback, not the build in this workspace:** `CURLEE_USE_SYSTEM_Z3`
  defaults `ON` and is `ON` in the debug tree, so the FetchContent branch is
  never entered locally.
- **U1 resolved: the effective Z3 is the system shared library 4.13.3.0**, not
  the 4.12.5 pin. In the debug build tree:
  `CURLEE_USE_SYSTEM_Z3:BOOL=ON` ([`CMakeCache.txt`](build/linux-debug/CMakeCache.txt:297)),
  `Z3_INCLUDE_DIR:PATH=/usr/include` ([`CMakeCache.txt`](build/linux-debug/CMakeCache.txt:366)),
  `Z3_LIBRARY:FILEPATH=/usr/lib/x86_64-linux-gnu/libz3.so` ([`CMakeCache.txt`](build/linux-debug/CMakeCache.txt:378)),
  `PC_Z3_VERSION:INTERNAL=4.13.3.0` ([`CMakeCache.txt`](build/linux-debug/CMakeCache.txt:637));
  `/usr/include/z3_version.h` defines `Z3_FULL_VERSION "4.13.3.0"`
  ([`z3_version.h`](../../../../usr/include/z3_version.h:7)); `pkg-config
  --modversion z3` → `4.13.3.0`; and
  `ldd ./build/linux-debug/curlee | grep -i z3` →
  `libz3.so.4 => /lib/x86_64-linux-gnu/libz3.so.4`. **Do not infer from the
  `GIT_TAG z3-4.12.5` line that 4.12.5 is live** — it is only the fallback for
  hosts with no system Z3. Exact probes and results: §11 evidence log.
- **FPA availability — U2 resolved in the stronger direction: FPA is present in
  the library actually linked**, not merely reachable in principle. Two separate
  claims must still be kept apart:
  1. *API availability.* Confirmed. The linked `libz3.so` (4.13.3.0) exports the
     floating-point C API, and the C++ surface is present in the very header the
     verifier already includes
     ([`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:12)
     → `<z3++.h>`). The real API shape in `/usr/include/z3++.h` (line numbers
     verified directly):
     `sort fpa_sort(unsigned ebits, unsigned sbits)` (:290),
     `sort fpa_rounding_mode_sort()` (:299),
     `expr fpa_const(char const *, unsigned, unsigned)` (:392),
     `expr fpa_val(double)` (:427) / `fpa_val(float)` (:428),
     `fpa_nan(sort const &)` (:429), `fpa_inf(sort const &, bool)` (:430),
     `mk_is_inf()` (:939), `mk_is_nan()` (:949),
     `mk_is_subnormal()` (:969), `mk_to_ieee_bv()` (:989),
     `Z3_mk_fpa_to_fp_bv` (:1001); `context::fpa_sort` (:3489),
     `context::fpa_const` (:3773), `context::fpa_val` (:3817),
     `context::fpa_nan` (:3819), `context::fpa_inf` (:3820).
     **Float sorts are spelled `fpa_sort(ebits, sbits)` — the identifiers
     `Float16`, `Float32` and `Float64` do not exist in `z3++.h`.** A
     verification pass additionally measured **63 exported `Z3_mk_fpa_*`
     symbols** in `/usr/lib/x86_64-linux-gnu/libz3.so` (§11 evidence log).
     *Header-split caveat:* the C API FPA declarations live in
     `/usr/include/z3_fpa.h`, **not** in `z3_api.h` (`Z3_fpa_` occurs 0 times in
     `z3_api.h`), so a probe that greps only `z3_api.h` falsely suggests FPA is
     absent.
  2. *Practical decidability on real obligations.* Z3 decides floating-point
     formulas by bit-blasting operations into SAT — a decidable procedure in
     principle. The cost grows very non-linearly with the number of *symbolic*
     operations and with symbolic exponent ranges, and Z3 returns `unknown`
     (rather than a wrong answer) when it exhausts its budget. Since Curlee sets
     **no timeout** ([`solver.cpp`](src/verification/solver.cpp:35)) and treats
     `unknown` as failure ([`checker.cpp`](src/verification/checker.cpp:2473)),
     adopting a floating-point theory by default would convert "the fragment is
     small and fast" into "some legitimate programs cannot be verified, for
     reasons that look like solver flakiness". This is the crux of the decision
     in §4.
- **U3 stays open.** Whether the floating-point theory under the logic name
  `QF_FP` can discharge the SNN obligation shapes within an edit-time budget is
  *not* settled. The logic name cannot be confirmed from the installed headers —
  `QF_FP` occurs 0 times anywhere under `/usr/include/`, because logic strings
  are passed by name through the parameter API
  (`Z3_solver_set_params`, [`z3_api.h`](../../../../usr/include/z3_api.h:6899),
  with `Z3_mk_params` [:1723](../../../../usr/include/z3_api.h:1723) and
  `Z3_params_set_symbol` [:1765](../../../../usr/include/z3_api.h:1765)) — and
  the `z3` CLI is **not installed**, so there is no command-line probe either.
  U3 remains in the open list in §11 and is answerable only by a time-boxed
  benchmark on the F4 path.

### 2.5 VM: one numeric representation, no float opcodes

- `ValueKind` is `Int, Bool, String, Unit, Struct, Enum, Vec, Set, Array`
  ([`value.h`](include/curlee/vm/value.h:32)); there is a single numeric field,
  `std::int64_t int_value` ([`value.h`](include/curlee/vm/value.h:53)). Fixed-size
  arrays exist in the VM since #300 and store every element as `ValueKind::Int`
  with the element *name* carried for display parity
  ([`value.h`](include/curlee/vm/value.h:151),
  [`value.h`](include/curlee/vm/value.h:173)).
- `OpCode` has integer-only arithmetic: `Add, Sub, Mul, Div, Neg, Not, Equal,
  NotEqual, Less, …, Mod`, the bitwise family, and the array opcodes
  ([`bytecode.h`](include/curlee/vm/bytecode.h:19),
  [`bytecode.h`](include/curlee/vm/bytecode.h:76)). A float path needs new
  opcodes *or* a type-tagged constant/op scheme — the MVP recommendation is new
  opcodes (§5.4).
- `Chunk` stores constants as `std::vector<Value>`
  ([`bytecode.h`](include/curlee/vm/bytecode.h:88)), and the serialized chunk
  encoding is little-endian fixed-width plus length-prefixed strings with a
  bounds-checked reader that returns `nullopt` rather than reading partially
  ([`chunk_codec.cpp`](src/vm/chunk_codec.cpp:25), [`chunk_codec.cpp`](src/vm/chunk_codec.cpp:46)).
  Adding a `ValueKind::Float` therefore touches the VM, the emitter and the
  bundle/chunk codec — a real blast radius, and one that interacts with
  [`compatibility-policy.json`](.github/compatibility-policy.json:12)'s
  "internal VM bytecode layout" non-guarantee (layout may change; bundle
  *format version* may not, within a major).

### 2.6 Codegen and the 32-bit soft-float situation

- The type mapping is a single small function: `Int→int64_t`, `Bool→_Bool`,
  `U8/U16/U32/U64→uintN_t` ([`codegen.cpp`](src/codegen/codegen.cpp:344),
  [`codegen.cpp`](src/codegen/codegen.cpp:377)).
- Fixed-size arrays lower to plain C arrays `T name[N]`, and **only** with an
  array *repeat* literal initializer `[v; N]`
  ([`codegen.cpp`](src/codegen/codegen.cpp:1499),
  [`codegen.cpp`](src/codegen/codegen.cpp:1186)); the non-zero-repeat path is
  hard-capped: `count == 0 || count > 4096` is an error
  ([`codegen.cpp`](src/codegen/codegen.cpp:1231)). (This matters to #306, §3 of
  that doc.)
- **There are no soft-float helpers.** `runtime/libgcc32_helpers.c` supplies only
  64-bit *integer* libgcc-ABI helpers (`__muldi3`, `__udivdi3`, …) and says so in
  its header ([`libgcc32_helpers.c`](runtime/libgcc32_helpers.c:1)); a search of
  `runtime/` finds no `__addsf3`/`__mulsf3`/`__divsf3`/`__floatdidf`/`__fixdfdi`
  family symbol.
- The i386 freestanding path is compiled with **SSE explicitly disabled**:
  `-mno-sse -mno-sse2` in the CI flow and in `curlee build --link --arch i386`,
  for the documented reason that the 32-bit boot path never sets `CR4.OSFXSR`.
  On i386 that leaves x87 for any float code. (The x86_64 `--link` path used
  to share this flag set; since issue #314 the 64-bit boot stub enables SSE
  and the kernel compiles with SSE2 plus `-ffp-contract=off`.)
- Consequence for this decision: on i386, (a) x87 evaluates `float`/`double` in
  80-bit excess precision unless forced otherwise, which breaks any clean
  single-rounding error model, and (b) `int64_t ↔ double` conversions call
  libgcc helpers that this runtime does not provide. Both make **i386
  freestanding Float support a hard-error-by-default** in the MVP (§5.5), with
  the x86_64 PVH target and the hosted VM as the supported targets.

### 2.7 Policy constraints this decision must satisfy

- The pinned fragment may only be expanded via **an Issue with acceptance
  criteria + tests + a wiki update**
  ([`copilot-instructions.md`](.github/copilot-instructions.md:24)) and the
  wiki page **Verification-Scope** must be kept in sync
  ([`copilot-instructions.md`](.github/copilot-instructions.md:53)).
- Out-of-scope predicate constructs must be **hard errors with precise spans**,
  never silently ignored ([`copilot-instructions.md`](.github/copilot-instructions.md:133),
  [`Verification-Scope.md`](wiki/Verification-Scope.md:158)).
- Code changes require an issue gated `status:ready`
  ([`copilot-instructions.md`](.github/copilot-instructions.md:81)); both #305
  and #306 currently carry `status:needs-spec`.
- Landing code requires the 100% coverage gate
  ([`copilot-instructions.md`](.github/copilot-instructions.md:160)).

## 3. What the decision must respect

Three project values constrain the choice, and they are not negotiable
preferences — they are the product:

1. **"No proof, no run."** Verification failure is the correct outcome when
   something cannot be proven. But "the solver gave up" must not become a
   routine failure mode, or the gate becomes noise and users route around it.
2. **Small decidable fragment.** The fragment is pinned and expands only
   deliberately ([`copilot-instructions.md`](.github/copilot-instructions.md:24),
   [`Verification-Scope.md`](wiki/Verification-Scope.md:93)).
3. **Determinism and edit-time speed.** Determinism of verification is a stated
   stability promise ([`Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:133)),
   and the goals include being "deterministic and fast enough to run on every
   edit" ([`Verification-Scope.md`](wiki/Verification-Scope.md:18)).

A fourth, soundness-critical consideration is specific to floats and is the
reason the naive version of option (b) is unacceptable:

4. **The model must be sound with respect to the execution.** If contracts are
   proven over mathematical reals but the program executes IEEE binary
   arithmetic, then "proved" does not imply "holds at runtime". Shipping that
   under a "no proof, no run" banner would be a *false* guarantee — worse than
   having no float support at all. So option (b) is only admissible in a form
   that carries an explicit rounding-error argument (§4.2).

## 4. Decision

### 4.1 Recommendation (single, explicit)

**Adopt option (b): a conservative real-arithmetic abstraction — but a *sound*
one — and leave real `QF_FP` as a separately gated escalation path, never the
default.**

In one sentence: `F32`/`F64`-typed contract atoms are lowered to Z3 **`Real`** in
a **linear** sub-fragment, each float-valued term carrying an explicit
**absolute-error term**, and an `F32`/`F64` obligation is discharged only when
the
proved property holds with a **margin exceeding the accumulated error budget**;
obligations that cannot be expressed in that shape are **hard errors** with a
precise span, and a user who genuinely needs exact IEEE semantics can opt into
an exact `QF_FP` path (future, gated, mirrors
`CURLEE_VERIFY_HIGHER_POWER`, [`Verification-Scope.md`](wiki/Verification-Scope.md:131)).

### 4.2 Why (b) and not (a), justified against the three values

- **Against "small decidable fragment".** `QF_FP` is a large theory: two carrier
  sorts per format plus rounding-mode and special-value structure, decided by
  bit-blasting to SAT (§2.4). Option (b) adds only `Real` terms restricted to
  **linear** formulas plus `Int`-valued error terms — i.e. it composes
  `QF_LRA` + `QF_LIA` + `Bool`, all of which the project already has machinery
  and tests for. Non-linear float products are rejected exactly like non-linear
  `Int` products are today
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:291)), so
  the fragment does not drift into `QF_NRA`. The fragment grows by one small,
  documented classical theory, not by a new decision procedure.
- **Against determinism / solver cost.** The solver has **no timeout and no
  logic set** ([`solver.cpp`](src/verification/solver.cpp:35)) and `unknown` is a
  hard verification failure ([`checker.cpp`](src/verification/checker.cpp:2473)).
  Under `QF_FP`, `unknown` becomes a realistic outcome for any obligation with
  several symbolic float operations, so legitimate programs would fail *for
  reasons the user cannot act on* — turning the verification gate into noise and
  inviting people to disable it. `QF_LRA` in the shapes this design admits
  (linear real constraints with rational coefficients) is decided by simplex
  over the rationals; it does not bit-blast, and it has no `unknown` cliff of
  the same kind.
- **Against the SNN consumer.** The properties the lunar-rover SNN use case
  actually needs are **bounds and thresholds** — "the membrane potential stays
  within `[v_rest, v_max]`", "a spike fires exactly when `v >= theta`", "weights
  stay within the declared quantisation range". These are real-arithmetic
  *interval* properties. The
  class of bug that only `QF_FP` would catch — a rounding-mode mismatch, a
  cancellation, a NaN leaking through — is not the safety story for this
  consumer; a wrongly-sized potential bound is. Designing for the property class
  the consumer needs, at a cost the toolchain can pay on every edit, is the
  right MVP trade.
  **Revised by review (B4):** the earlier wording claimed (b) "represents
  natively" exactly what this consumer needs. It represents natively the
  interval properties **over the terms it can lower** — and the term this
  consumer needs most, the synaptic weighted sum `Σ wᵢ·xᵢ` with `wᵢ` arriving
  from a checkpoint, it cannot lower at all. See §4.6: the client match is
  partial, and the MVP deliverable is the threshold / leak / bias bounds, not the
  weighted sum.
- **Consistency with how this repo has extended the fragment before.** Bitwise
  operators were added as a *documented conservative model* (`int2bv`/`bv2int`
  over a fixed 64-bit width, [`checker.cpp`](src/verification/checker.cpp:1943),
  [`Verification-Scope.md`](wiki/Verification-Scope.md:120)), not by importing
  the full bit-vector theory into the predicate grammar. Option (b) follows that
  precedent exactly.

### 4.3 The soundness construction (what makes (b) admissible)

This is the part that must be implemented literally; it is the difference
between a conservative abstraction and a false guarantee.

1. **Abstract value — a distinct float carrier, never an `Int`-tagged term.**
   Each `F32`/`F64`-typed term in a contract is lowered to a pair: a real `r`
   (the mathematical value the computation is intended to denote) and an
   `Int`-valued absolute error bound `e >= 0`, with the invariant
   `|value_actual − r| <= e`. In Z3 this is the *relational* encoding
   `r − e <= x_fp <= r + e`, where `x_fp` is the exact value of the runtime
   float — the solver never needs a float sort. **Revised by review (I6):** the
   pair must be a **distinctly tagged carrier**, not an `Int`-typed `z3::expr`.
   Today `PredType` has exactly two values, `Int` and `Bool`
   ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:43)), and
   `TypedExpr` carries a single `z3::expr`
   ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:49)); the
   equality gate only compares `left.type != right.type`
   ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:241)) and
   the ordering gate only `left.type != PredType::Int`
   ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:253)), so
   a float term tagged `Int` would pass both gates and be lowered with integer
   semantics — an unsupported float predicate slipping through as a *proved*
   obligation. Add a float variant to `PredType` carrying `(r, e)` (the
   signatures to touch: `PredType` at
   [`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:43),
   `TypedExpr` at
   [`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:49), the
   declaration of both in
   [`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:43),
   and their verifier mirror `ExprValue`
   ([`checker.cpp`](src/verification/checker.cpp:239)). **Rule: a float atom in
   an `Int` or `Bool` position is a span-precise hard error**, never a coercion.
2. **Parameters and literals.** A float *parameter* has `e = 0` with `r` its
   exact value. A float *literal*'s error term is the exact rounding error of
   representing its decimal value in the target format under round-to-nearest,
   ties-to-even (RNE) — computed at lowering time, not guessed, and exactly `0`
   when the decimal value is representable in the target format. `0.1` as `F64`
   therefore carries a small non-zero error term rather than pretending to be
   exactly `1/10`. **Revised by review (B1):** `e = 0` for a parameter states
   *representation* error only; the value must still be shown finite — step 4.
3. **Operation error — the exact per-operator forward bounds.** **Revised by
   review (I5):** the earlier draft said only "each operation contributes at most
   `u * (magnitude of its operands)`", which omits the cross terms. Error is
   composed *at the operator*, not estimated from an operation count. With
   `u = 2^-24` for `F32` and `2^-53` for `F64` (the unit roundoff for RNE), and
   operands `(r_a, e_a)`, `(r_b, e_b)`:

   | Term | `r` | `e` |
   |---|---|---|
   | `-a` | `−r_a` | `e_a` |
   | `a + b` | `r_a + r_b` | `e_a + e_b + u·\|r_a + r_b\|` |
   | `a − b` | `r_a − r_b` | `e_a + e_b + u·\|r_a − r_b\|` |
   | `a * b` | `r_a·r_b` | `u·\|r_a·r_b\| + \|r_a\|·e_b + \|r_b\|·e_a + e_a·e_b` |
   | `a / b` | `r_a / r_b` | `u·\|r_a/r_b\| + (e_a·\|r_b\| + e_b·\|r_a\|) / (\|r_b\|·(\|r_b\| − e_b))` |

   The `*` row is the composition the earlier draft understated: the cross terms
   `|r_a|·e_b + |r_b|·e_a` and the second-order `e_a·e_b` are **required**, not
   negligible — dropping `|r_a|·e_b` is unsound whenever `|r_a|` is not small, so
   F3 carries a regression test for exactly that shape (`a ≈ 1000` with a tiny
   `e_b`, where omitting the cross term flips the verdict). The `/` row
   additionally requires a **positive floor** on the divisor's magnitude:
   `|r_b| − e_b >= rho > 0` must be proven from the facts. Proving `r_b != 0` is
   **not** sufficient, because the operand error can move the runtime divisor
   across zero, and at runtime IEEE division by zero produces Inf, which the
   model does not have.
   - **Fragment cost (reconciles Risk #2).** `u·|r_a·r_b|` and the cross terms
     are a *real* times an *error variable*, i.e. bilinear, so in general they
     leave `QF_LIA` + `QF_LRA`. They stay inside the linear fragment exactly when
     the operand magnitudes that appear as **coefficients** (`|r_a|`, `|r_b|`)
     are pinned to *constants* by the step-4 magnitude obligation; the term is
     then a constant times an error variable and the formula is linear. If a
     coefficient magnitude cannot be pinned to a constant, the term is out of
     fragment and the obligation is a **hard error** — never a silently
     non-linear solver query.
   - **Revised by review (M11):** the operation count `k` is **not** taken from
     `CostModel` ([`cost_model.h`](include/curlee/verification/cost_model.h:18));
     that is a symbolic fuel/WCET model costing one unit per *instruction*, not
     an arithmetic-operation count (§2.3). The bounds above are derived from the
     expression tree during float lowering.
4. **Magnitude (finiteness) obligation — the side condition is an obligation.**
   **Revised by review (B1):** the earlier draft called finiteness a "side
   condition" without defining an obligation, which is not a theorem and is not
   sound. For every `F32`/`F64` term the enclosing contract must prove
   `|r| <= MAX(F)` (the largest finite value of the format) **and** the
   operand-magnitude bounds `|r_a| <= M_a`, `|r_b| <= M_b` that justify the
   step-3 error terms. This obligation is discharged whenever a float term is
   **compared, returned, or used in a contract**; if it cannot be discharged the
   result is a **verification failure**, never an assumption.
   - *Why it is not vacuous:* in a pure `Real` abstraction "finite" has no
     meaning — `r` is an unbounded real — so `|r| <= MAX(F)` is a real
     obligation that the solver can fail. The shape it closes:
     `let t = a * b; let u = t / 1.0e300; return u;` with
     `a, b ∈ [1.0e200, 1.0e200]` gives, in the reals, `r_u = 1.0e100`, so
     `ensures result <= 2.0e100` is discharged *with margin* — yet at runtime
     `t = Inf`, `u = Inf`, and `Inf <= 2.0e100` is false. With the obligation,
     `|r_t| <= MAX(F64)` is unprovable for `a·b`, so verification fails.
5. **Obligation rule (contract positions) — and the `prove` role.**
   **Revised by review (F3 verification).** A comparison obligation is discharged
   by the operator's **`prove` form** in the step-6 table: the *sufficient*
   condition, over the `(r, e)` invariant `r − e <= x <= r + e`, for the runtime
   IEEE relation to hold. `prove` is one of the three roles every float
   comparison carries (`assume` in the taken branch, `deny` in the not-taken
   branch, `prove` for the obligation itself). The earlier text stated only one
   pair of facts and never named `prove` at all, which is how the strict-relation
   false proofs of the F3 verification survived review. If `prove` is not
   discharged, the obligation fails — conservatively, in the safe direction.
   - **Equality** `a == b` on computed floats has no interval argument and is a
     **hard error** (see §5.2), not a verification failure.
   - A **division** additionally requires the step-3 positive divisor floor and
     the step-4 magnitude obligations.
6. **Control-flow and refinement facts — the per-operator assume/prove/deny table.**
   **Revised by review (F3 verification) — this replaces the earlier single pair
   of facts.** As before (B2), the live verifier lowers an `if`/`while` condition
   and assumes the resulting `Bool` **verbatim** in the then-branch and its
   syntactic negation in the else-branch (the `if` facts at
   [`checker.cpp`](src/verification/checker.cpp:4623), the `while` facts at
   [`checker.cpp`](src/verification/checker.cpp:5105), all funnelled through the
   role-selecting `lower_condition_facts`
   ([`checker.cpp`](src/verification/checker.cpp:2222) →
   [`checker.cpp`](src/verification/checker.cpp:2310)); a `where` refinement is
   pushed through the *same* fact machinery). For floats, one exact lowering is
   **unsound in one of the two branches**, because the float condition implies
   *different* margin-carrying real facts on each side — so the MVP uses
   float-aware branch facts. The earlier text prescribed **one pair of facts for
   both `>=` and `>`**: that gave `>` the unsound **strict** `deny`
   (`r_a − e_a < r_b + e_b`), a contradiction when the operands are equal, so the
   else branch could prove anything (this was an executed false proof; see the F3
   log in §11). The implemented rule is a full **operator-by-operator table**
   (source: [`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:588),
   the facts assembled at
   [`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:611),
   carrier [`BranchFacts`](include/curlee/verification/predicate_lowering.h:90)):

   | Relation | `assume` (taken branch) | `prove` (obligation) | `deny` (not-taken branch) |
   |---|---|---|---|
   | `a > b` | `r_a + e_a > r_b − e_b` | `r_a − e_a > r_b + e_b` (**strict**) | `r_a − e_a <= r_b + e_b` (**non-strict**) |
   | `a < b` | `r_a − e_a < r_b + e_b` | `r_a + e_a < r_b − e_b` (**strict**) | `r_a + e_a >= r_b − e_b` (**non-strict**) |
   | `a >= b` | `r_a + e_a >= r_b − e_b` | `r_a − e_a >= r_b + e_b` | `r_a − e_a < r_b + e_b` |
   | `a <= b` | `r_a − e_a <= r_b + e_b` | `r_a + e_a <= r_b − e_b` | `r_a + e_a > r_b − e_b` |

   Every row is the truthful consequence of the runtime relation under
   `|x − r| <= e`; the exact un-margined relation is **never** assumed in either
   branch (B2), and the roles are mutually consistent (`prove(A) ⇒ A ⇒ assume(A)`
   and `¬A ⇒ deny(A)`). The `>`/`<` rows are the two the earlier text got wrong:
   their `prove` margin is **strict** and their `deny` margin is **non-strict**.
   The `>=`/`<=` rows are non-strict throughout.

   - **The negation rule (also implemented; the earlier text had no rule).**
     **Revised by review (F3 verification).** For a float Boolean `A` whose roles
     are `(assume, prove, deny)`:

     | Form | Implemented as | Why |
     |---|---|---|
     | `assume(!A)` | `deny(A)` | `¬A ⇒ deny(A)` |
     | `prove(!A)` | `¬assume(A)` | `A ⇒ assume(A)` contraposes to `¬assume(A) ⇒ ¬A`, so `¬assume(A)` is *sufficient* for `¬A`. |
     | `deny(!A)` | `assume(A)` | `¬¬A = A` and `A ⇒ assume(A)` |

     **Explicit warning, because this was a real defect:** `deny(A)` is only a
     **necessary** consequence of `¬A`, never a sufficient one, so it must not be
     used as `prove(!A)`. The pre-fix rule used `{deny, deny, assume}` for `!A`,
     which discharged `ensures !(…)` from a relation strictly weaker than the
     claim (an executed false proof; see the F3 log in §11). The implemented
     negation is at
     [`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:833), with
     the derivation recorded beside it. `&&`/`||` combine the roles fieldwise
     (`assume(A∧B)=assume(A)∧assume(B)`, `prove(A∧B)=prove(A)∧prove(B)`,
     `deny(A∧B)=deny(A)∨deny(B)`, and the dual for `∨`).
   - **Where float comparisons are legal:** only as an `if`/`while` condition or
     as a `where` refinement — the positions where the margin-carrying roles can
     be attached. A float comparison in any other `Bool`-valued position (a
     `let b: Bool = a >= b;` binding, a `Bool` argument, a struct field) is a
     span-precise **hard error**, because the verifier would otherwise have to
     invent an exact relation.
   - **`where` refinements:** legal on float **parameters** (their `e = 0`) and on
     **literals** (their `e` is the small rounding residual, decided exactly at
     lowering) — in both cases the refinement is a decision the solver can make
     without a runtime gap; on a **computed**
     float binding they are legal only once the §4.3-margin obligation for that
     relation has been discharged, and the discharged relation is then assumed as
     a real fact (sound, because every downstream obligation re-applies the
     margin rule). A refinement whose lowered form is outside the linear/margin
     fragment is a hard error.
7. **What this buys.** "Proved with margin" ⇒ the corresponding IEEE property
   holds at runtime, for finite operands under RNE. The abstraction is
   conservative: it may reject a true property (when the error budget is too
   loose), but it will not accept a false one.

### 4.4 Honest statement of what the recommendation does NOT catch

- **Exact-bit-pattern properties.** Anything phrased on the IEEE encoding
  (sign bit, exponent, subnormal boundary, `+0.0` vs `-0.0`) is inexpressible.
- **Rounding-mode-sensitive code.** The model assumes RNE. Code that relies on a
  different mode, or on x87 excess precision, is out of scope (and hard-errored
  on i386, §5.5).
- **NaN/Inf semantics.** The model has no NaN/Inf carrier. A program whose
  *runtime* behaviour relies on Inf/NaN propagation is not verified to do so.
- **Ill-conditioned computations.** Cancellation drives the accumulated error
  term up until the comparison margin cannot be met, so verification *fails*
  rather than silently passing. That is the correct direction, but it means
  genuinely ill-conditioned SNN arithmetic may be unverifiable in the MVP.
- **Computations that leave the finite range.** **Revised by review (B1):** an
  overflow to Inf, or a possible underflow into the subnormal range, is not
  silently modelled: it is a **verification failure** raised by the §4.3 step-4
  magnitude obligation. See the §5.6 rows for subnormals and division.
- **Transcendentals.** Everything out of scope in §2 of the issue (exp/log/sqrt/
  trig) stays out; a float expression involving one cannot even be typed.

### 4.5 Fallback / escalation path if (b) proves insufficient

1. **First escalation (recommended, cheap):** the opt-in exact path
   `CURLEE_VERIFY_FP=1` routing `F32`/`F64` predicate atoms to `QF_FP` for that
   invocation only, mirroring `CURLEE_VERIFY_HIGHER_POWER`
   ([`Verification-Scope.md`](wiki/Verification-Scope.md:131)): same discipline
   (`unknown` remains a verification failure), same shape, no change to the
   default fragment. This is a *follow-up* issue, not MVP.
2. **Second escalation:** an explicit bit-level escape hatch using Z3's
   `fpa_to_ieee_bv` on an exact `QF_FP` term, for obligations that must be
   phrased on the encoding. Requires its own issue + tests + wiki update, per
   policy.
3. **Abandonment (what gets removed or rescoped if this decision is rejected).**
   If the project instead chooses real `QF_FP` as the default, then: the §4.3
   error-budget construction is deleted; the `Real` sort disappears from the
   documented fragment so [`Verification-Scope.md` §4.1](wiki/Verification-Scope.md:95)
   gains an FP-sort bullet instead of a Real bullet; the "linear only" Float
   restriction is dropped; the hard-error list in §5.2 shrinks (equal-on-floats
   and non-linear float products become expressible); the escalation env var is
   unnecessary; and the *risk* transferred to the verifier is solver
   nondeterminism/resource exhaustion, which must then be mitigated by a solver
   timeout — and a timeout makes `unknown` common, which under
   [`checker.cpp`](src/verification/checker.cpp:2473) means newly-unverifiable
   programs. Conversely, if a *third* option wins (no float contracts at all, i.e.
   floating point as a computation-only type), then the §5.2 hard-error list becomes the
   whole contract story, `F32`/`F64`-typed atoms are rejected outright, and #306
   Phase I-B loses its verification half. A *fourth* option -- rescoping this
   issue's motivation -- is recorded as an open decision, U7 in §11.

### 4.6 Joint limits with #306 (constant-array ingestion) -- what the two decisions together cannot do

**Revised by review (B4): this subsection is new.** The two decisions were
written as a pair, and each discloses its own half honestly --
[#306 §5.1](plans/issues/11-constant-array-ingestion.md:407) and
[#306 §6](plans/issues/11-constant-array-ingestion.md:472) state plainly that
ingested data can never be contracted over. What neither doc said until now is
that the **composition of the two decisions delivers strictly less than the SNN
motivation in §1**, and this doc in particular did not disclose it. The
counterpart of this section is #306 §6's routing note, which now points back
here.

The chain, each link citable:

1. The SNN cell's central computation is `Σ wᵢ·xᵢ` -- a **bilinear float
   product** of a weight and a state.
2. Under #306 the weights live in module-level `static` arrays populated by
   `ingest(...)`. Such arrays are **opaque to the verifier**: module-level state
   is opaque and a contract mentioning a global is *rejected*
   ([`tests/fixtures/check_static_contract_global.curlee`](tests/fixtures/check_static_contract_global.curlee:3),
   [`tests/fixtures/check_static_requires_global.curlee`](tests/fixtures/check_static_requires_global.curlee:3)),
   and predicates cannot reference array elements at all
   ([`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:56)).
3. If the weights are instead threaded in as `F64` parameters, `w * x` is a
   **symbolic float product**, which §4.3 rejects exactly as non-linear `Int`
   products are rejected today
   ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:291)).

**Conclusion, stated without hedging: no weight-dependent contract is verifiable
under #305 + #306 as decided.** #305's acceptance criterion 2 ("at least one
non-trivial `requires`/`ensures` contract over floats verifies end to end") is
therefore satisfiable only by a **weight-free or literal-weighted *linear*
contract**.

**Specified precisely -- which LIF/SNN computation this does and does not
cover:**

| Part of the cell | Verifiable in the MVP? | Why |
|---|---|---|
| Threshold comparison (`v >= theta`) | **Yes**, via the §4.3 step-6 branch facts | A comparison of two linear terms |
| Leak / decay update (`v <- a*v + b`, literal `a`) | **Yes** | Literal-scaled linear term: the `*` has a literal factor |
| Resting-potential / bias bound (`v + b`) | **Yes** | Linear addend, literal or parameter |
| Membrane-potential range invariant (`v in [v_rest, v_max]`) | **Yes** | Interval property over linear terms |
| Synaptic weighted sum (`Σ wᵢ·xᵢ`, symbolic or ingested `wᵢ`) | **No** | Bilinear float product (parameter form) or opaque global (ingest form) |

**Routing the missing capability.** The follow-up is the one #306 §6 already
names: **verifier-visible immutable `ingest`-initialised constants** -- treat an
`ingest`-populated `static` array as constant data the verifier can read, which
today contradicts the #287 statics-opacity rule and must go through Issue +
tests + a wiki update
([`copilot-instructions.md`](.github/copilot-instructions.md:24)). This doc now
routes that same issue, so a reader of either document learns the limitation.
Note the follow-up is **necessary but not sufficient** for the full cell: even
with verifier-visible constants, `Σ wᵢ·xᵢ` is a symbolic weight-times-state
product unless the sum is unrolled with literal weights, and the literal-weighted
form is the only bilinear shape §4.3 admits.

## 5. Day-one decisions the issue demands

### 5.1 Type naming: `F32` and `F64`. No bare `Float`.

- The existing convention for width-significant numerics is width-explicit:
  `U8/U16/U32/U64` ([`type.h`](include/curlee/types/type.h:31)). `Int`/`Bool`
  are unsuffixed only because they have no competing width.
- `Float` is a width *decision in disguise*: on x86 it would plausibly be `float`
  (F32) or `double` (F64), and on the i386 freestanding path the hardware's
  80-bit x87 register makes that ambiguity actively dangerous (§5.5).
- **Decision:** add `TypeKind::F32` and `TypeKind::F64`
  ([`type.h`](include/curlee/types/type.h:19)), resolvable via
  `core_type_from_name` ([`type.h`](include/curlee/types/type.h:210)). `Float` is
  **not** a keyword and not an alias; writing it yields the existing unknown-type
  diagnostic. No implicit F32↔F64 conversion — mixing them is a type error
  requiring an explicit conversion, because that is exactly where precision bugs
  hide.

### 5.2 Literals, conversions and semantics

- **Literal syntax (proposed):** `DIGITS '.' DIGITS [ ('e'|'E') ['+'|'-'] DIGITS ]`
  or `DIGITS ('e'|'E') ['+'|'-'] DIGITS`. Examples: `1.5`, `0.5`, `1.0e-3`,
  `2e10`. A trailing dot (`1.`) is a **lex error**, not a float — this keeps
  member-style access and the existing integer path unambiguous. Underscore
  separators are allowed in the integer/exponent digit runs, matching the
  existing `_` tolerance. Hex floats are out of scope.
- **Default type / defaulting rule (proposed):** a float literal is *contextually
  typed*. In a position with a known float type (`: F32`, `: F64`, an argument to
  an `F32`/`F64` parameter, an `F32`/`F64` return) it takes that type. With no
  known float type, an unannotated float literal defaults to **`F64`** (the
  C-precedent-safe choice). There is no suffix syntax; no `1.5f`.
- **Rounding of literals:** round-to-nearest, ties-to-even, with the residual
  error folded into the literal's error term (§4.3). This is what allows `0.1`
  to be written at all — requiring exact binary representability would reject
  essentially all real-world decimal literals.
- **Comparisons/equality (proposed):** `==`, `!=`, `<`, `<=`, `>`, `>=` are
  defined on same-typed floats. In the *verifier*, `==`/`!=` on computed floats
  are **hard errors** (`float equality has no margin` style diagnostic) while
  `==`/`!=` on two float *literals* is decided exactly at lowering time; ordering
  comparisons are provable only with the §4.3 margin.
- **Arithmetic (proposed):** `+ - * /` and unary `-` on same-typed floats. `%`
  and all bitwise/shift operators on floats are **hard errors**. **Revised by
  review (I5):** division in a contract requires the §4.3 step-3 **positive
  divisor floor** (`|r_b| − e_b >= rho > 0`, proven from the facts) *and* the
  §4.3 step-4 magnitude obligations. Proving the divisor merely **non-zero is not
  sufficient** — the operand error can move the runtime divisor across zero, and
  the model has no Inf.
- **Int ↔ F32/F64 (recommended: explicit-only).** `f32(i)` / `f64(i)` conversion
  builtins are proposed; an `F32`/`F64` → `Int` truncating conversion is proposed
  for *computation* but **out of scope in contracts** initially (see the wiki
  caveat note in §13). There is no implicit Int→float or float→Int conversion,
  because Int↔float is lossy above 2^24 (`F32`) / 2^53 (`F64`) and
  lossy-by-truncation in the other direction; silent lossy conversion is the
  class of bug this project refuses to leave unmarked.
  *Considered and rejected for MVP:* Java-style implicit widening of an `Int`
  literal in a float position. The precedent does exist in this repo
  (`Int`→`U64` construction, [`Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:71)),
  but it creates two spellings for one value and hides the lossy *runtime* case
  behind a rule that only makes the *literal* case safe.

### 5.3 Interaction with the rest of the language

- **Fixed-size arrays `[T; N]`:** `F32`/`F64` are *not* added to the array
  element allowlist in the MVP
  ([`type.h`](include/curlee/types/type.h:203)) — float arrays/tensors are
  explicitly out of scope, and adding them would immediately raise #306's Phase
  I-B (see §4.6) and the whole memory-layout question. Declaring `[F32; N]` is a
  hard error naming the restriction.
- **Structs / enums:** `F32`/`F64` are *proposed* as storable scalar field and
  payload types (they are plain scalars in C), with the same storable rules the
  scalar types have today. This is low-risk and needs no new layout model.
- **`--define` build constants:** **not** extended. `--define` injects
  non-negative **integers** only ([`cli_impl.ipp`](src/cli/cli_impl.ipp:1837),
  [`cli_impl.ipp`](src/cli/cli_impl.ipp:147)); a float-valued `--define` is out of
  scope. Integer defines remain usable in expression position and in float
  arithmetic only via an explicit `f64(...)`/`f32(...)` conversion.
- **Capabilities:** unaffected. `F32`/`F64` are value types, not capabilities.
  An `F32`/`F64` in a capability signature is a signature-only concern and is out
  of scope for MVP (no stdlib surface uses it).
- **`Phys<T>`:** unaffected and *not* extended. `Phys` element kinds stay
  `U8/U16/U32/U64` ([`type.h`](include/curlee/types/type.h:253)) — MMIO float
  access is out of scope, and the verifier's Phys opacity rules
  ([`Verification-Scope.md`](wiki/Verification-Scope.md:191)) would forbid
  contracting over it anyway.
- **VM vs freestanding split:** see §5.4 and §5.5.
- **Contracts/refinements:** **Revised by review (B2).** A `where` refinement on
  a float **parameter or exact term** is legal (its `e = 0`, so the refinement is
  an exact real fact). On a **computed** float binding it is legal only once the
  §4.3 margin obligation for that relation is discharged, after which the
  relation is assumed as a real fact; anything outside the §4.3 linear/margin
  form is a hard error. Float **comparisons** are legal only in an `if`/`while`
  condition, in a `where` refinement, or as a contract clause — anywhere else
  they are a hard error (§4.3 step 6).

### 5.4 VM

- Add a float numeric carrier (or an `F32`/`F64`-tagged variant) to
  [`value.h`](include/curlee/vm/value.h:32) and new opcodes to
  [`bytecode.h`](include/curlee/vm/bytecode.h:19) for float add/sub/mul/div/neg
  and float comparisons.
- **Compatibility, stated against the policy's own names. Revised by review
  (M13):** the policy has no "container" concept. What it guarantees is
  `bundle_format_backward_compatibility_within_major`
  ([`compatibility-policy.json`](.github/compatibility-policy.json:8)), and it
  **pins `bundle.format_version` at `1`** with
  `removal_allowed_only_on_major_bump`
  ([`compatibility-policy.json`](.github/compatibility-policy.json:17)).
  `internal_vm_bytecode_layout` and `diagnostic_wording_stability` are both in
  the `non_guarantees` list
  ([`compatibility-policy.json`](.github/compatibility-policy.json:10),
  [`compatibility-policy.json`](.github/compatibility-policy.json:11),
  [`compatibility-policy.json`](.github/compatibility-policy.json:12)). So:
  adding an opcode may change bytecode layout and bundle *bytes* without touching
  the guarantee, provided `format_version` is left at `1` (it is not
  repurposed); bundle format backward compatibility within major 1 is the promise
  that must hold. Any change to the chunk codec
  ([`chunk_codec.cpp`](src/vm/chunk_codec.cpp:25)) that adds a serialized value
  kind must be reviewed against those names in the implementation issue.
- Determinism is preserved: IEEE arithmetic is deterministic for the supported
  finite subset.

### 5.5 Freestanding: x86_64 yes, i386 hard error in the MVP

- **x86_64 (PVH) target:** emit the matching C type. The recommendation is to use
  `float` for `F32` and `double` for `F64`, mapped in the existing type-mapping
  function ([`codegen.cpp`](src/codegen/codegen.cpp:344)).
- **i386 target: `F32`/`F64` are rejected with a hard error** in the MVP, for two
  independently sufficient reasons: (1) the boot path disables SSE
  ([`freestanding_ci.sh`](scripts/freestanding_ci.sh:64)) and x87 computes
  `float`/`double` at 80-bit excess precision, which invalidates the single-
  rounding error model in §4.3; (2) `int64_t ↔ double` conversions require
  libgcc helpers that this freestanding runtime does not ship
  ([`libgcc32_helpers.c`](runtime/libgcc32_helpers.c:1)). Lifting this requires
  its own issue, a documented FPU/rounding-mode contract, and either
  `-mfpmath=sse` with SSE enabled or a set of soft-float helpers in
  `runtime/`.
- The error must name the reason and the supported targets; it must be span
  precise, per policy ([`copilot-instructions.md`](.github/copilot-instructions.md:133)).

### 5.6 IEEE 754 in verified contracts: in scope, hard error, or absent

| Feature | Decision | Why |
|---|---|---|
| Finite F32/F64 values | **In scope** | The only case the error-budget model describes |
| Round-to-nearest-even (RNE) | **In scope as the assumed mode** | The IEEE default; the target must not change it (hence §5.5) |
| Ordering comparisons with margin (contract clauses) | **In scope** | §4.3 step 5 |
| Equality on computed floats | **Hard error**, precise span | No interval argument exists; accepting it would be unsound or useless |
| Equality on two float literals | **Decided at lowering time** | Exact, checkable, no solver needed |
| Floating-point comparison in an `if`/`while` condition or a `where` refinement | **In scope**, with the §4.3 step-6 asymmetric branch facts | A single exact lowering is unsound in one of the two branches |
| Floating-point comparison in any other `Bool`-valued position (a `let b: Bool = ...;`, an argument, a field) | **Hard error**, precise span | No fact position to attach the margin-carrying pair; the verifier would have to invent an exact relation |
| Magnitude / finiteness: `\|r\| <= MAX(F)` plus the operand-magnitude bounds `\|r_a\| <= M_a`, `\|r_b\| <= M_b` | **Obligation**, discharged when a float term is compared, returned or used in a contract; unprovable ⇒ **verification failure** | Step 3's error terms presuppose finite operands; without the obligation the model proves real properties the runtime can falsify via Inf (**Revised by review (B1)**) |
| `+0.0` vs `-0.0` | **Out of scope; hard error if a predicate depends on the sign of zero** | The model is real-valued and has no signed-zero carrier |
| NaN and Inf as literals/values | **Absent from the grammar.** Any spelling (`NaN`, `inf`, `Infinity`) is an unknown name → hard error | The logic has no special-value carrier; inventing one silently would be unsound |
| NaN/Inf semantics in contracts | **Hard error** | Considered on day one, decided: not modeled |
| Subnormals | Subnormal-range **literals rejected** (hard error); a result or bound that can underflow into the subnormal range ⇒ **verification failure** via the magnitude obligation | The uniform relative bound `u` does not hold in the subnormal range (**Revised by review (M14)**: "hard error if a predicate requires subnormal behaviour" was unenforceable — there is no such predicate form) |
| Symbolic rounding modes | **Hard error** | Only RNE is modeled; a second mode doubles the theory for no consumer |
| Division by a divisor with no positive floor | **Verification failure** (not an error) unless `\|r_b\| − e_b >= rho > 0` and the magnitude obligations are proven | Proving `r_b != 0` is not enough: the operand error can move the runtime divisor across zero, and Inf is not modeled (**Revised by review (I5)**) |
| `where` refinement on a float binding | Parameters and exact terms: legal. Computed bindings: legal only via the §4.3 margin obligation; otherwise **hard error** | Keeps the fragment bounded (**Revised by review (B2)**) |

Rationale in one line: a verification-first language must decide these
explicitly rather than let the gap be implicit; each row above is either
faithfully modeled or a span-precise hard error, never a silent downgrade.

## 6. Surface summary — shipped, with named exceptions

**Status: implemented.** This section is no longer a proposal. The surface below
is what `curlee check` / `curlee run` / `curlee build` accept today (F1 front
end, F2 execution, F3 contracts), implemented and committed on
`issues/305-306-float-and-ingest` (unpushed). The exceptions are named after the
block and in §4.4/§4.6 and the §11 F2/F3 logs.

```curlee
// SHIPPED surface (issue #305 phases F1 + F2 + F3). Not everything here is
// accepted in every mode — see the exceptions after the block.

// Types
let a: F32 = 0.5;          // contextual typing of a float literal
let b: F64 = 1.0e-3;       // exponent form
let c: F64 = f64(7);       // explicit Int -> F32/F64 conversion
let d: F32 = f32(b);       // explicit F64 -> F32 conversion (lossy, deliberate)

// Contracts over floats: LINEAR, with a provable margin. IN FRAGMENT.
// REVISED BY REVIEW (B3): the previous example was `return v + w * x;`, which
// is a symbolic weight x state product and therefore a hard error under §4.2 /
// §4.3 — it could not demonstrate the contract it was written to demonstrate.
fn neuron_step(v: F64, bias: F64) -> F64
  [ requires v >= 0.0 && v <= 100.0;
    requires bias >= 0.0 && bias <= 1.0;
    ensures result >= 0.0 && result <= 200.0; ]
{
  return v + bias;         // v in [0,100] + bias in [0,1] => result in [0,101]
}

// A LITERAL-scaled linear form is also in fragment (leak / decay shape).
// F3 verification: the shipped fixture needs `301.0`, not `300.0` — the step-5
// margin rule requires the proved gap to dominate the accumulated rounding
// error, so the exact `3.0 * 100.0 = 300.0` bound is NOT in fragment while
// `301.0` is (tests/fixtures/check_float_contract_linear.curlee:18).
fn leak(v: F64) -> F64
  [ requires v >= 0.0 && v <= 100.0;
    ensures result >= 0.0 && result <= 301.0; ]
{
  return 3.0 * v;          // literal factor: linear, so still in fragment
}

// OUT OF FRAGMENT (state this prominently; see §4.2, §4.3, §4.6):
//   fn neuron_step(v: F64, w: F64, x: F64) -> F64 ... { return v + w * x; }
//   ^ a SYMBOLIC weight x state product is a non-linear float product and is a
//     hard error, exactly as a non-linear Int product is today.

// LEGAL: a float comparison in a condition (step-6 truth table)
if (v >= 0.0) { ... }

// HARD ERRORS (implemented diagnostics, each span-precise):
//   ensures result == v + bias;     // float equality has no margin
//   let z: F64 = v * w * x;         // non-linear float product in a contract
//   let flag: Bool = v >= 0.0;      // float comparison outside a condition /
//                                   // refinement / contract position (§4.3 step 6)
//   let bad = w * x;                // symbolic weight x state: out of fragment
//
// VERIFICATION FAILURES (not hard errors):
//   ensures result < 200.0;         // no margin: error budget not dominated
//   ensures result <= 200.0;        // magnitude obligation unprovable if the
//                                   // term can overflow to Inf (B1)
```

**Prominent boundary (unchanged decision, now a shipped restriction):** a
**symbolic weight × state product is out of fragment** — `v + w * x` with both
`w` and `x` symbolic is rejected, and so is any weight that arrives from an
`ingest`-populated `static` array (§4.6). The in-fragment contract shapes are
linear: `v + bias`, `a * v` with a *literal* `a`, and comparisons of such terms.
The rejection is pinned by
[`check_float_reject_nonlinear_product.curlee`](tests/fixtures/check_float_reject_nonlinear_product.curlee:1).

**Exceptions to "shipped".** The surface is implemented on the hosted VM and the
x86_64 freestanding C target, including `curlee build --link` (issue #314:
the boot stub enables SSE, so float kernels agree with the VM — pinned by
the float-kernel qemu boot step in `scripts/freestanding_ci.sh`). Named as
exceptions, not omissions: i386 freestanding rejects `F32`/`F64` (§5.5);
computed float equality is a hard error; `F32`/`F64` are not array element
kinds (§5.3; #310); and the weighted-sum contract is out of fragment (§4.6;
#312). See the §11 F2/F3 logs for the full list.

The literal syntax and type names are recorded as shipped surface in the wiki
([`wiki/Language-Syntax.md`](wiki/Language-Syntax.md:1) and
[`wiki/Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:1)),
not as a proposal.

## 7. Non-goals (explicit)

- **Transcendentals** (`exp`, `log`, `sqrt`, trig, activations). Deferred exactly
  as the issue says; they cannot even be *typed* in the MVP because no operand
  kind accepts them in a contract.
- **Tensors / matmul / reductions / any numerical stdlib.** Float arrays are
  excluded from the element allowlist (§5.3).
- **Symbolic bilinear float terms — the synaptic weighted sum.** Two symbolic
  float factors multiplied (`w * x`) are a hard error in the MVP, whether the
  weights are parameters or ingested constants (§4.2, §4.6). This is the single
  largest non-goal in this document and it is disclosed in §4.6, not buried.
- **A float `Vec`.** `Vec` element kinds are `Int`/`Bool`
  ([`value.h`](include/curlee/vm/value.h:25)).
- **`F32`/`F64` in `String`/formatting surfaces** (hosted `print` of a float).
  Deliberately unspecified here; it is a stdlib/hosted question, not a
  verification one.
- **`Phys<F32>`/`Phys<F64>` MMIO float access.**
- **Automatic float-interval inference / abstract-interpretation-based float
  verification.** The MVP lowers explicitly-typed float atoms only.
- **Any second theory or quantifier.** No `forall`/`exists`, no `QF_NRA`, no
  `QF_FP` in the default path.
- **A `Float` bare alias** (§5.1).

## 8. Phased implementation plan

Each phase is independently verifiable and shippable. Validation commands are the
repo's standard ones ([`copilot-instructions.md`](.github/copilot-instructions.md:144),
[`docs/README.md`](docs/README.md:32),
[`freestanding_ci.sh`](scripts/freestanding_ci.sh:15),
[`copilot-instructions.md`](.github/copilot-instructions.md:160)).

### Phase F1 — Lexer + type spelling + type-check (no codegen, no contracts)

> **Status: implemented (2026-09-11)** — committed on branch
> `issues/305-306-float-and-ingest`, unpushed; see the F1 implementation log in
> §11 for what shipped, the three verification rounds, and the open items. The
> text below is the plan of record, unchanged.

- **Goal:** `F32`/`F64` exist as types; float literals lex, parse and type-check;
  every out-of-scope use is a span-precise hard error.
- **Files likely touched:** `include/curlee/lexer/token.h`,
  `src/lexer/lexer.cpp`, `include/curlee/parser/ast.h`, `src/parser/parser.cpp`,
  `include/curlee/types/type.h`, `src/types/type_check.cpp`,
  `src/types/type_check.cpp`.
- **Acceptance criteria:** `FloatLiteral` token kind with correct lexing of
  `1.5`, `0.5`, `1.0e-3`, `2e10`, rejects `1.` and `1e`; `F32`/`F64` resolve from
  names; arithmetic/compare arity+type rules implemented; `%`/bitwise on floats
  rejected; implicit F32↔F64 and Int↔F32/F64 rejected with distinct diagnostics;
  `[F32; N]` rejected; `Float` bare name rejected as unknown type.
- **Tests:** lexer unit tests (new cases in `tests/lexer_tests.cpp`); type-check
  fixtures under `tests/fixtures/` (positive + negative); golden diagnostics under
  `tests/diagnostics/` using the `[[span]]` marker convention
  ([`tests/diagnostics/README.md`](tests/diagnostics/README.md:3)) hooked into
  `tests/diagnostic_golden_tests.cpp`.
- **Validation:** `cmake --preset linux-debug` →
  `cmake --build --preset linux-debug` →
  `ctest --preset linux-debug -R "lexer|type_check|diagnostic" --output-on-failure`
  → `bash scripts/coverage.sh`.
- **Definition of done:** all of the above green and the coverage gate at its
  enforced level. **Revised by review (M12):** the earlier DoD was
  self-contradictory — `curlee check` never codegens, so a program that
  type-checks makes `check` succeed. The correct statement: F1's own fixtures
  must **pass `curlee check`** (lex → parse → resolve → type-check; float
  *contracts* are F3 and are hard errors until then), while **`curlee build`**
  and **`curlee run`** on a float program must fail cleanly without crashing,
  because codegen and VM support are F2. "Fails cleanly (codegen still
  unsupported)" describes `build`/`run`, not `check`.

### Phase F2 — Codegen (freestanding C) + VM execution

> **Status: implemented (2026-09-11)** — tracker issue #307, delivered on branch
> `issues/305-306-float-and-ingest` (committed, unpushed). i386 freestanding and
> `curlee build --link` fail closed on `F32`/`F64` (the `--link` exclusion is
> issue #314). Detail: the F2 implementation log in §11. The text below is the
> plan of record, unchanged.

- **Goal:** float values compute. `curlee build --target freestanding-c` emits
  `float`/`double`; the VM executes float arithmetic and comparisons; i386
  freestanding rejects `F32`/`F64` with the §5.5 diagnostic.
- **Files likely touched:** `src/codegen/codegen.cpp`,
  `include/curlee/codegen/codegen.h`, `include/curlee/vm/value.h`,
  `include/curlee/vm/bytecode.h`, `src/compiler/emitter.cpp`,
  `src/compiler/emitter.cpp`, `src/vm/vm.cpp`, `src/vm/vm.cpp`,
  `src/vm/chunk_codec.cpp`.
- **Acceptance criteria:** `F32→float`, `F64→double` in the C mapping
  (**x86_64 only**, per §5.5); float literals emitted with a decimal/exponent
  spelling that round-trips; new float opcodes executed deterministically;
  `curlee run` fixtures produce expected results (including a float comparison
  used as a runtime condition — runtime semantics are exact IEEE, independent of
  the §4.3 verifier rule); i386 target emits the hard error; chunk codec
  round-trips a float constant (with the §5.4 compatibility review, stated
  against the policy's guarantee names, noted in the issue).
- **Tests:** `tests/codegen/float.curlee` + `.expected` (golden C text, via the
  existing `run_positive_case` harness,
  [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:60)). Note that
  `tests/codegen/` is **not** auto-discovered: the fixture name must be added to
  the hard-coded list at
  [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:160) *and* to the synced
  comment list at [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:146) that
  the orphan-golden audit reads (a `--define`-driven golden goes through the
  separate `run_positive_define_case` path,
  [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:175)), or
  [`scripts/check_orphan_goldens.py`](scripts/check_orphan_goldens.py:1) fails.
  VM run fixtures under `tests/run/` (issue #300 established that path; that
  directory **is** auto-globbed — see §9); chunk-codec round-trip unit tests in
  `tests/chunk_codec_tests.cpp`.
- **Validation:** build + `ctest --preset linux-debug -R "codegen|chunk_codec|run" --output-on-failure`
  + `bash scripts/smoke.sh` + `bash scripts/freestanding_ci.sh --preset linux-debug`
  + `bash scripts/coverage.sh`.
- **Definition of done:** a float program runs end-to-end on the VM and emits
  compilable freestanding C for x86_64; no new coverage gaps.

### Phase F3 — Verifier: the Real + error-term abstraction and one non-trivial contract

> **Status: implemented (2026-09-11)** — tracker issue #308, delivered on branch
> `issues/305-306-float-and-ingest` (committed, unpushed). Four false proofs found
> during verification were fixed; the §4.3 steps 5–6 assume/prove/deny truth table
> is the corrected rule. Detail: the F3 implementation log in §11. The text below
> is the plan of record, unchanged.

- **Goal:** the issue's acceptance criterion "at least one non-trivial
  `requires`/`ensures` contract over `F32`/`F64` values verifies end to end" is
  met, using §4.3 — with the **linear** contract shape of §6 (B3), not a
  symbolic weight × state product, and with the joint limit in §4.6 (B4) stated
  in the phase's own acceptance text.
- **Files likely touched:** `include/curlee/verification/predicate_lowering.h`,
  `src/verification/predicate_lowering.cpp`, `src/verification/checker.cpp`.
  **Revised by review (I6 + M11):** the float carrier is added in
  `predicate_lowering.h` (`LoweringContext` at
  [`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:43))
  and `predicate_lowering.cpp` (`PredType` at
  [`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:43),
  `TypedExpr` at
  [`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:49)), and the
  verifier mirror `ExprValue` in
  [`checker.cpp`](src/verification/checker.cpp:239). The condition-lowering sites
  that must return the §4.3 step-6 branch-fact **pair** are the `if` at
  [`checker.cpp`](src/verification/checker.cpp:3478) and the `while` at
  [`checker.cpp`](src/verification/checker.cpp:3882); the refinement fact paths
  are at [`checker.cpp`](src/verification/checker.cpp:3276) and
  [`checker.cpp`](src/verification/checker.cpp:4352). `cost_model.cpp` is **not**
  touched (M11: the error budget is derived per operator, not from the WCET
  model). Citations in this phase must be to the live `checker.cpp`.
- **Acceptance criteria:**
  1. float predicates lower to a **distinctly tagged** `(r, e)` carrier — `Real`
     plus an `Int` error term — and a float atom in an `Int`/`Bool` position is a
     span-precise **hard error** (I6);
  2. comparison obligations require a strictly dominating margin (step 5);
  3. float equality on computed values is a hard error with a precise span;
  4. the **magnitude/finiteness obligation** (step 4) is discharged on
     compare/return/contract use, and an unprovable magnitude is a **verification
     failure** (B1);
  5. the per-operator bounds of step 3 are implemented **with the cross terms**,
     and division requires the **positive divisor floor** (I5);
  6. float comparisons in `if`/`while` conditions install the **asymmetric branch
     facts** of step 6, and a float comparison outside a condition/refinement/
     contract position is a hard error (B2);
  7. non-linear float products rejected with the existing wording style;
  8. a **linear** bound contract (§6: `v + bias`, or a literal-scaled `a * v`)
     verifies; a *deliberately* tight contract fails with a counterexample model,
     demonstrating the abstraction rejects rather than silently passes.
- **Tests (each new rule has a named case):** verifier cases in the existing
  verifier-bearing targets —
  [`tests/verification_checker_tests.cpp`](tests/verification_checker_tests.cpp)
  and
  [`tests/verification_predicate_lowering_tests.cpp`](tests/verification_predicate_lowering_tests.cpp),
  registered as `curlee_verification_checker_tests`
  ([`CMakeLists.txt`](CMakeLists.txt:1079)) and
  `curlee_verification_predicate_lowering_tests`
  ([`CMakeLists.txt`](CMakeLists.txt:1066)). **`tests/verification/` does not
  exist as a directory** — if a new fixture directory is wanted it must be
  created and registered with its own `add_executable` + `add_test` (pattern:
  [`CMakeLists.txt`](CMakeLists.txt:195)) — plus golden diagnostics for the
  hard-error cases. Named cases:
  | Rule | Test case | Kind |
  |---|---|---|
  | B1 magnitude obligation | `float_magnitude_unprovable_fails` (`a * b` with `a, b ∈ [1.0e200, 1.0e200]`, `ensures result <= 2.0e100`) | negative, solver failure |
  | B1 magnitude obligation (positive) | `float_magnitude_provable_ok` (same shape with `a, b ∈ [1.0, 2.0]`) | positive |
  | B2 branch facts, taken | `float_cond_taken_branch_fact` (the review's counterexample: `v ∈ [-1,1]`, `w ∈ [0,1.0e15]`, `let a = v + w; if (a >= 1.0e15) { return v; }` with `ensures result >= 0.0`) | negative — must NOT discharge |
  | B2 branch facts, not taken | `float_cond_else_branch_fact` (mirror shape using the else fact) | negative |
  | B2 comparison outside a legal position | `float_compare_bool_binding_rejected` (`let flag: Bool = a >= b;`) | hard error, golden diagnostic |
  | I5 multiplication cross term | `float_mul_cross_term_margin` — `a ≈ 1000` with a tiny `e_b`; **fails if the `\|r_a\|·e_b` term is dropped** | negative regression |
  | I5 division floor | `float_div_no_floor_fails` (divisor provably non-zero but no positive floor) and `float_div_floor_provable_ok` | negative + positive |
  | I6 sort-tag slip-through | `float_atom_in_int_position_rejected` (a float term in an `Int`/`Bool` predicate slot) | hard error, span |
  | Ordering margin (step 5) | `float_ordering_insufficient_margin_fails` | negative |
- **Validation:** build + `ctest --preset linux-debug -R "verif|predicate|checker" --output-on-failure`
  + `bash scripts/smoke.sh` + `bash scripts/coverage.sh`.
- **Definition of done:** the linear contract verifies, the rejection cases fail
  with precise spans, the magnitude obligation and the branch facts are covered
  by the named cases above, and the wiki **Verification-Scope** update is part of
  the same change (policy requirement, [`copilot-instructions.md`](.github/copilot-instructions.md:53)).

### Phase F4 — Escalation path (separate issue; not MVP)

- **Goal:** `CURLEE_VERIFY_FP=1` opts into exact `QF_FP` lowering for float
  atoms, mirroring `CURLEE_VERIFY_HIGHER_POWER`
  ([`Verification-Scope.md`](wiki/Verification-Scope.md:131)).
- **Acceptance criteria:** with the env var unset, behavior is byte-identical to
  F3; with it set, the equal-on-computed-floats hard error relaxes to an exact
  obligation; `unknown` remains a verification failure; a solver timeout is
  introduced *only* on this path and documented.
- **Validation:** as F3, plus a golden test asserting the env-gated relaxation.
- **Definition of done:** opt-in only, default behavior unchanged, wiki updated.

### Phase F5 — i386 / soft-float (separate issue; explicitly deferred)

Out of scope here by decision (§5.5). Would require a rounding-mode/FPU contract
and either SSE enablement or shipped soft-float helpers.

## 9. Test plan

- **Lexer:** new cases in [`tests/lexer_tests.cpp`](tests/lexer_tests.cpp:1) for
  each literal form plus the negative forms (`1.`, `1e`, `1e+`, hex float).
- **Type-check:** `tests/fixtures/check_float_*.curlee` following the existing
  `tests/fixtures/` naming precedents — positive (typed literals, arithmetic,
  comparisons, explicit conversions) and negative (`%` on floats, bitwise on
  floats, implicit F32↔F64, implicit Int↔float, `[F32; N]`).
- **Golden diagnostics:** `tests/diagnostics/float_*.curlee` + `.golden` with the
  `[[…]]` span marker ([`tests/diagnostics/README.md`](tests/diagnostics/README.md:3)),
  registered in [`tests/diagnostic_golden_tests.cpp`](tests/diagnostic_golden_tests.cpp:1).
  Must include the out-of-scope-contract hard error (the issue's negative case)
  and the i386-rejection error.
- **Codegen:** `tests/codegen/float.curlee` + `float.expected`, driven by the
  existing positive harness ([`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:60)),
  matching the style of e.g. [`tests/codegen/arith.expected`](tests/codegen/arith.expected:1).
  **Register the fixture explicitly:** `tests/codegen_tests.cpp` does not
  auto-discover `tests/codegen/*`, it holds a fixture-name array at
  [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:160) plus a synced comment
  list at [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:146); add the new
  name to both (and, for a `--define`-driven golden, to the
  `run_positive_define_case` call at
  [`tests/codegen_tests.cpp`](tests/codegen_tests.cpp:175)) or
  [`scripts/check_orphan_goldens.py`](scripts/check_orphan_goldens.py:1) fails.
- **VM execution:** `tests/run/float_arithmetic.curlee` (and friends) — the
  `tests/run/` fixture path established by the arrays-in-VM work (#300). Unlike
  `tests/codegen/`, `tests/run/` **is** auto-globbed: the harness walks the
  directory ([`tests/e2e_tests.cpp`](tests/e2e_tests.cpp:132)) with a `.curlee`
  extension filter ([`tests/e2e_tests.cpp`](tests/e2e_tests.cpp:139)), and a
  `*.fail.curlee` name means "expected VM failure"
  ([`tests/e2e_tests.cpp`](tests/e2e_tests.cpp:43)) — so these fixtures need no
  wiring.
- **Verifier:** a positive **linear** `F32`/`F64` contract (the non-trivial
  end-to-end criterion) and negatives: insufficient margin, float equality, and
  — **Revised by review (B1/B2/I5/I6)** — the new rules, each with the named case
  listed in F3's table: the **magnitude obligation** (`float_magnitude_unprovable_fails`,
  plus the positive `float_magnitude_provable_ok`), the **branch facts**
  (`float_cond_taken_branch_fact`, `float_cond_else_branch_fact`, and the
  hard-error `float_compare_bool_binding_rejected`), the **multiplication cross
  term** (`float_mul_cross_term_margin`, which fails if `|r_a|·e_b` is dropped),
  the **divisor floor** (`float_div_no_floor_fails` / `float_div_floor_provable_ok`)
  and the **sort-tag slip-through** (`float_atom_in_int_position_rejected`).
  Added to
  [`tests/verification_checker_tests.cpp`](tests/verification_checker_tests.cpp) /
  [`tests/verification_checker_tests.cpp`](tests/verification_checker_tests.cpp)
  and
  [`tests/verification_predicate_lowering_tests.cpp`](tests/verification_predicate_lowering_tests.cpp)
  (see the F3 anchor note above; `tests/verification/` is not a real directory).
  Golden diagnostics for the hard-error cases use the `[[span]]` marker
  convention ([`tests/diagnostics/README.md`](tests/diagnostics/README.md:3)).
  **Note the previous state of this item:** it listed "finiteness unprovable"
  as a negative case, but B1 found there was no mechanism behind it; the
  magnitude obligation above is that mechanism.
- **Orphan-golden hygiene:** every new golden must be picked up by the test
  harness; [`scripts/check_orphan_goldens.py`](scripts/check_orphan_goldens.py:1)
  guards this and must stay clean.
- **Coverage:** `bash scripts/coverage.sh` must return to its enforced level
  ([`copilot-instructions.md`](.github/copilot-instructions.md:160)).

## 10. Non-goals recap and risks

**Risks:**

1. **The error budget may be too conservative in practice**, making legitimate
   SNN arithmetic unverifiable. *Mitigation:* the F4 escalation path; measure on
   real SNN-shaped obligations before widening the default.
2. **`Real` + error-term lowering could leak non-linearity** from products of
   error terms. **Revised by review (I5):** the step-3 cross terms
   (`|r_a|·e_b`, `|r_b|·e_a`, `e_a·e_b`) are products of a real by an error
   variable and are bilinear *unless* the magnitude obligation pins the
   coefficients to constants. *Mitigation:* the magnitude obligation supplies the
   constant coefficients; where a coefficient magnitude cannot be pinned, the
   term is out of fragment and is a **hard error** — never a silently non-linear
   query. The implementation issue must test both directions
   (`float_mul_cross_term_margin`, and a hard-error case for an unpinnable
   magnitude).
3. **The solver has no timeout** ([`solver.cpp`](src/verification/solver.cpp:35)),
   so any theory drift shows up as a hang rather than a clean failure.
   *Mitigation:* the F4 issue introduces a timeout on the opt-in path only, with
   the `unknown`-is-failure discipline preserved.
4. **Canonicalization/determinism:** error terms must be built in a deterministic
   order so that obligation bytes (and thus goldens) are stable. Existing golden
   discipline applies.
5. **Float in the bundle/chunk codec** touches a format under
   [`compatibility-policy.json`](.github/compatibility-policy.json:17).
   *Mitigation:* reviewed explicitly in F2; layout is a non-guarantee, format
   version is not repurposed.
6. **`Libm`-free hosts:** no float formatting/hosted print is proposed, so this
   risk is deferred with the feature.

**Open questions for the implementation issue to answer:**

- The exact `MAX(F32)`/`MAX(F64)` constants and the exact `rho` shape accepted
  for the divisor floor (B1/I5) — the *rule* is fixed in §4.3; the bounds'
  presentation is not.
- Whether the error budget is computed per-expression or per-basic-block.
- Whether `F32`/`F64` parameters on `extern fn` are allowed (the extern boundary
  assumes contracts, [`Verification-Scope.md`](wiki/Verification-Scope.md:201)),
  and what the floating-point form of the "extern boundary: contract assumed"
  note says.
- Whether the magnitude obligation should be discharged *eagerly* at each float
  binding rather than at compare/return/contract use (a stricter, possibly more
  user-friendly variant of §4.3 step 4). The rule as written is the conservative
  one.

## 11. Uncertainties

U1 and U2 are **resolved and closed** by the verification pass folded in here
(§2.4); U3 remains genuinely open; U4–U6 are unchanged. **U7 is added by the
adversarial review (2026-09-11) and is an explicit open decision.**

| # | Uncertainty | Status / what would resolve it |
|---|---|---|
| U1 | Which Z3 the local build actually uses (system `libz3-dev` vs the vendored 4.12.5 pin), and thus the exact effective version | **Resolved — closed.** The build links the **system shared `libz3` 4.13.3.0** (`pkg-config`, `z3_version.h:7`, `CMakeCache.txt:637`, `ldd`); `GIT_TAG z3-4.12.5` is an unused FetchContent fallback for hosts with no system Z3. See §2.4 and the evidence log below. |
| U2 | Whether the Z3 that is actually linked was built with FPA enabled | **Resolved — closed, in the stronger direction.** FPA is present in the linked library, not merely reachable in principle: `z3++.h` FPA anchors, C API declarations in `z3_fpa.h` (not `z3_api.h`), and 63 exported `Z3_mk_fpa_*` symbols in the linked `libz3.so`. See §2.4 and the evidence log below. |
| U3 | Whether the floating-point theory (`QF_FP`) can decide SNN-shaped obligations within an edit-time budget | **Still open.** Not confirmable from the installed headers (`QF_FP` occurs 0 times under `/usr/include/`), the `z3` CLI is not installed, and no benchmark was run. Only relevant if F4 is pursued; explicitly *not* assumed here. |
| U4 | Whether GCC emits libgcc soft-float/`__floatdidf`-family calls for the emitted float C on i386 | Compile a float probe with the exact CI flags and inspect undefined symbols. Strong expectation (x87 excess precision; no helpers shipped) but unmeasured — §5.5 errs conservative regardless. |
| U5 | Whether the same call shape appears on x86_64 (SSE2 conversions are native) | Same probe. Assumed native; not asserted. |
| U6 | The exact cost of adding a `ValueKind` to the chunk codec w.r.t. bundle goldens | Run the bundle golden tests after a prototype. Deliberately not prototyped here (no code changes). |
| U7 | **Open decision (added by review, B4): should the motivation itself be rescoped?** Option A: keep §1's motivation as the *goal* and accept that the MVP delivers only the weight-free / literal-weighted linear contract, with the weighted sum routed to the follow-up "verifier-visible immutable `ingest` constants" issue (§4.6). Option B: add a verifier-visible-constants phase to #305/#306 so the SNN weighted sum is in scope, at the cost of a fragment expansion (constants visible to predicates), a #287 statics-opacity carve-out, its own Issue + tests + wiki update, and a longer critical path. Option C: relax §4.3 to admit bilinear float terms under the higher-power opt-in (`CURLEE_VERIFY_HIGHER_POWER` shape), at the cost of non-linear solver queries and the edit-time determinism promise (§3 value 3). | **Not decided here.** This doc records the option and its cost rather than silently rewriting the goal; the recommendation remains Option A, and the owner must choose before the follow-up issues are filed (it changes their scope). |

### Evidence log (verified 2026-09-11)

Probes behind the §2.4 text and the U1/U2 resolutions. Environment: system shared
`libz3` **4.13.3.0**; hosted/hosted-VM build `curlee 1.3.0 sha=34891536
build=Debug`. The `/usr/include` header lines and the `CMakeCache.txt` lines
below were opened and confirmed directly while folding this evidence in; the
`pkg-config` / `ldd` / `nm` / `--version` outputs are from the verification pass.

| Fact | Command | Result |
|---|---|---|
| Effective Z3 version | `pkg-config --modversion z3` | `4.13.3.0` |
| Version header | `grep -n 'Z3_FULL_VERSION' /usr/include/z3_version.h` | `#define Z3_FULL_VERSION "4.13.3.0"` (line 7) |
| Build uses system Z3 | `grep -n 'CURLEE_USE_SYSTEM_Z3\|Z3_INCLUDE_DIR\|Z3_LIBRARY\|PC_Z3_VERSION' build/linux-debug/CMakeCache.txt` | `CURLEE_USE_SYSTEM_Z3:BOOL=ON` (:297); `Z3_INCLUDE_DIR:PATH=/usr/include` (:366); `Z3_LIBRARY:FILEPATH=/usr/lib/x86_64-linux-gnu/libz3.so` (:378); `PC_Z3_VERSION:INTERNAL=4.13.3.0` (:637) |
| Linked library | `ldd ./build/linux-debug/curlee \| grep -i z3` | `libz3.so.4 => /lib/x86_64-linux-gnu/libz3.so.4` |
| Binary version | `./build/linux-debug/curlee --version` | `curlee 1.3.0 sha=34891536 build=Debug` |
| Vendored tree absent | `ls third_party` | no such directory — the `GIT_TAG z3-4.12.5` branch is never exercised locally |
| FPA C++ surface present | `grep -c 'fpa_' /usr/include/z3++.h` | 74 matches |
| FPA C++ anchors | `grep -n 'fpa_sort\|fpa_rounding_mode_sort\|fpa_const\|fpa_val\|fpa_nan\|fpa_inf\|mk_is_nan\|mk_is_inf\|mk_is_subnormal\|mk_to_ieee_bv\|Z3_mk_fpa_to_fp_bv' /usr/include/z3++.h` | `fpa_sort` :290 / :3489; `fpa_rounding_mode_sort` :299; `fpa_const` :392 / :3773; `fpa_val` :427-428 / :3817-3818; `fpa_nan` :429 / :3819; `fpa_inf` :430 / :3820; `mk_is_inf` :939 (member definition; its body's C API call `Z3_mk_fpa_is_infinite` is at :941); `mk_is_nan` :949; `mk_is_subnormal` :969; `mk_to_ieee_bv` :989; `Z3_mk_fpa_to_fp_bv` :1001 |
| FPA header split | `grep -c 'Z3_fpa_' /usr/include/z3_api.h` | 0 — the C API declarations are in `/usr/include/z3_fpa.h` (e.g. `Z3_mk_fpa_to_ieee_bv` at line 1319) |
| FPA exported symbols | `nm -D --defined-only /usr/lib/x86_64-linux-gnu/libz3.so \| grep -c 'Z3_mk_fpa_'` | 63 (incl. `Z3_mk_fpa_to_ieee_bv`, `Z3_mk_fpa_to_fp_float`, `Z3_mk_fpa_numeral_double`) |
| Logic-name probe | `grep -rn 'QF_FP' /usr/include/` | no matches — logic strings are passed by name via `Z3_solver_set_params` (`z3_api.h:6899`), so headers cannot confirm the logic name |
| CLI probe | `z3 --version` | `z3: not found` — the CLI is not installed, so a `z3 -in` probe is **not** runnable in this environment |

### Review log (2026-09-11)

An **independent adversarial technical review** was run over this doc and
[`plans/issues/11-constant-array-ingestion.md`](plans/issues/11-constant-array-ingestion.md:1)
by a separate session. Verdict: **CHANGES REQUIRED** — the core direction
(the obligation-position margin rule, the IEEE-754 stance, the naming/literal
decisions, and the provenance boundaries) was judged sound and retained; the
defects below were fixed in this revision. Recorded here so the revision history
is auditable alongside the evidence log above.

| Item | What changed in this revision |
|---|---|
| B1 | Finiteness is now an **obligation** (`\|r\| <= MAX(F)` plus the operand-magnitude bounds), discharged on compare/return/contract use, unprovable ⇒ verification failure (§4.3 step 4, §5.6, §4.4 bullet, F3 test `float_magnitude_unprovable_fails`). |
| B2 | Float comparisons in `if`/`while` conditions now install **asymmetric branch facts** (§4.3 step 6); float comparisons elsewhere in `Bool` position are a hard error; `where`-refinement rules restated (§5.3, §5.6); F3 names the `checker.cpp` sites and tests. |
| B3 | §6's example replaced with an in-fragment linear contract (`v + bias`, plus the literal-scaled `3.0 * v`); the symbolic weight × state product is now stated prominently as **out of fragment** (§6, §7). |
| B4 | New §4.6 "Joint limits with #306" discloses that no weight-dependent contract is verifiable under the two decisions; §4.2's client-match overclaim corrected; §1 and §7 flag it; the follow-up is routed symmetrically in both docs; U7 records the motivation-rescoping option as an open decision. |
| I5 | §4.3 step 3 now gives the **exact per-operator bounds** (`*` cross terms and the `/` scaling), requires a **positive divisor floor** (not merely non-zero), states the fragment cost against Risk #2, and adds the cross-term regression test. |
| I6 | §4.3 step 1 requires a **distinctly tagged `(r, e)` carrier** (not an `Int`-typed term), adds the `Int`/`Bool`-position hard error, and names the touched signatures; F3 lists them. |
| I7–I10, M18 | Fixed in the sibling doc (§11 review log there) — this doc only depends on the resulting caps and domains. |
| M11 | §2.3 and §4.3 step 3 stop attributing the error budget to `CostModel`; F3 no longer lists `cost_model.cpp`. |
| M12 | F1's definition of done corrected: `check` must succeed; `build`/`run` are what fail until F2. |
| M13 | §5.4 restated against the compatibility policy's own names (`bundle_format_backward_compatibility_within_major`, `internal_vm_bytecode_layout`, `diagnostic_wording_stability`, `bundle.format_version`), dropping the "container" wording. |
| M14 | §5.6 subnormal row reworded to the enforceable rule (subnormal literals rejected; subnormal-range results/bounds ⇒ verification failure via B1). |
| M15 | Terminology sweep: bare `Float` replaced by `F32`/`F64` where it denotes the type family. |
| M16 | Discharge citation re-anchored to live `check_obligation` ([`checker.cpp`](src/verification/checker.cpp:2447), `solver_.add(!obligation)` at [`checker.cpp`](src/verification/checker.cpp:2460)). |
| M17 | §12 and §14 restate #305 AC1 as **x86_64 freestanding** for the F1/F2 follow-up issues. |
| — | Unchanged by review, deliberately: the recommendation (option (b)), the `Real`+error abstraction's core margin rule, the IEEE-754 table's spirit, `F32`/`F64` naming, the literal syntax/defaulting rules, the `.npy` decision (sibling doc), the provenance boundaries. |

### F1 implementation log (2026-09-11)

**Phase F1 (front end: lexer + type spelling + type-check) is implemented and
accepted with follow-ups.** This log records what F1 actually delivered, the three
adversarial verification rounds that found real defects in it, and what it left
open. **Status correction (2026-09-11 close-out): everything it describes is
committed on branch `issues/305-306-float-and-ingest`, unpushed** — not merged
`master`, and no longer uncommitted working-tree state. Nothing below should be
read as a description of what is on `master` today.

**What F1 delivered:**

- `FloatLiteral` is a lexer token kind ([`token.h`](include/curlee/lexer/token.h:26)),
  scanned from `DIGITS '.' DIGITS [exp]` or `DIGITS exp` with `_` separators
  tolerated ([`lexer.cpp`](src/lexer/lexer.cpp:322), exponent scan at
  [`lexer.cpp`](src/lexer/lexer.cpp:259)). `1.` and `1e`/`1e+` are **lex errors**,
  never floats, and hex floats are out of scope.
- `F32` and `F64` are `TypeKind` members ([`type.h`](include/curlee/types/type.h:41)),
  resolvable by name ([`type.h`](include/curlee/types/type.h:255)) and classified by
  `is_float_kind` ([`type.h`](include/curlee/types/type.h:298)). **No bare `Float`**
  (§5.1): `Float` stays an unknown type. `FloatExpr` keeps the lexeme verbatim
  ([`ast.h`](include/curlee/parser/ast.h:126)) and is contextually typed (the
  annotating position's type, else `F64`).
- **Type rules:** arithmetic and comparison on same-typed floats; `%`, the
  bitwise/shift family, mixed `F32`/`F64` operands and mixed `Int`/float operands
  are span-precise **hard errors**; conversion is **explicit-only** via
  `f32(...)`/`f64(...)`.
- **Hard-error set for every out-of-scope float construct** — float values in
  contracts/refinements/predicates, float comparisons outside a condition/
  refinement/contract position, float array element kinds, `Float` as a type name,
  float ghost snapshots — all rejected with a precise span, never silently skipped
  or downgraded.
- **`curlee check` passes; `curlee run` and `curlee build` fail closed.** A float
  program that needs no float *contract* satisfies `curlee check`
  ([`check_float_ok.curlee`](tests/fixtures/check_float_ok.curlee:1), positive case
  wired at [`cli_diagnostics_golden_tests.cpp`](tests/cli_diagnostics_golden_tests.cpp:2130));
  `curlee run` reports "floating-point values are not supported in the VM yet"
  ([`run_float_not_supported.golden`](tests/cli_diagnostics/run_float_not_supported.golden:1))
  and freestanding `build` reports "type 'F64' is not supported in freestanding
  target" ([`build_float_not_supported.golden`](tests/cli_diagnostics/build_float_not_supported.golden:1)).
  That split is F1's intended boundary: `check` needs no float *carrier* for these
  programs, while execution is F2 and float contracts are F3 (M12's corrected DoD).
- **Fixtures/goldens:** 25 float-named fixtures under `tests/fixtures/` (24
  `check_float_*.curlee` plus `build_float_local_not_supported.curlee`) and the
  non-float regression twin
  [`check_unsigned_callee_arg_bounds.curlee`](tests/fixtures/check_unsigned_callee_arg_bounds.curlee:1),
  with their goldens under `tests/cli_diagnostics/`, wired **explicitly** in the
  float block of
  [`cli_diagnostics_golden_tests.cpp`](tests/cli_diagnostics_golden_tests.cpp:2130)
  through
  [`cli_diagnostics_golden_tests.cpp`](tests/cli_diagnostics_golden_tests.cpp:2335)
  (the harness is not auto-globbing for this directory). There is **no `tests/run/`
  float fixture** — the VM cannot execute floats until F2 — so the fail-closed
  `run`/`build` cases above drive [`check_float_ok.curlee`](tests/fixtures/check_float_ok.curlee:1)
  as their input.
- **Gates at the end of F1:** `ctest --preset linux-debug` **100/100**, `bash
  scripts/smoke.sh` **ok**, `scripts/check_orphan_goldens.py` **0 orphans**,
  `scripts/quality_audit.py` **0 error-severity violations**, and the positive
  fixtures byte-identical to their goldens. The **coverage gate was red before and
  after** this work (≈92.6% line at F1; **≈91.5% after the F2/F3 work**, issue
  #302) against the 94% script default,
  [`coverage.sh`](scripts/coverage.sh:7), and the 100% CI target,
  [`docs/README.md`](docs/README.md:56)) — pre-existing, tracked separately, see
  "Open items carried forward".

**The three verification rounds.** Three adversarial verification rounds were run
over the F1 change, each finding a real defect; each is now pinned by a regression
fixture/golden. The round labels are the `blocker`/`FU-` identifiers already used in
the fixture comments.

| Round | Defect found | Root cause | Fix | Regression artefact |
|---|---|---|---|---|
| 1 | A whole function body could be skipped, silently dropping its array-bounds and call-site `requires` obligations | Float-bearing function signatures were not registered in the verifier's signature table, so the body was treated as unknown | Keep float-bearing signatures registered; `collect_signatures` hard-errors their clauses instead of dropping the function | [`check_float_body_bounds.curlee`](tests/fixtures/check_float_body_bounds.curlee:1), [`check_float_body_call_requires.curlee`](tests/fixtures/check_float_body_call_requires.curlee:1), [`check_float_main_bounds.curlee`](tests/fixtures/check_float_main_bounds.curlee:1), [`check_float_predicate.curlee`](tests/fixtures/check_float_predicate.curlee:1) |
| 1 | Obligations inside a float-typed `let`/assignment initializer were never walked | The float branch of the binding handlers recorded the name and returned without lowering or walking the initializer | `check_float_expr_obligations()` walks a float initializer and lowers its **non-float** sub-expressions ([`checker.cpp`](src/verification/checker.cpp:2743)), called from both binding paths | [`check_float_let_index_bounds.curlee`](tests/fixtures/check_float_let_index_bounds.curlee:1), [`check_float_let_index_bounds_float_fn.curlee`](tests/fixtures/check_float_let_index_bounds_float_fn.curlee:1), [`check_float_assign_index_bounds.curlee`](tests/fixtures/check_float_assign_index_bounds.curlee:1) |
| 1 | Arguments to a float-signature callee were not walked, and a fail-closed diagnostic was discarded | `check_call` returned early on a float-bearing signature before lowering the arguments | `walk_call_args_for_obligations()` runs before that early return, and the lowering diagnostic is reported rather than dropped | [`check_float_callee_arg_bounds.curlee`](tests/fixtures/check_float_callee_arg_bounds.curlee:1), [`check_float_callee_arg_assign_bounds.curlee`](tests/fixtures/check_float_callee_arg_assign_bounds.curlee:1), [`check_float_callee_int_let_arg_bounds.curlee`](tests/fixtures/check_float_callee_int_let_arg_bounds.curlee:1) |
| 2 (FU-1) | Legal float code inside `unsafe { }` was wrongly **rejected** | Every expression in an `unsafe` body kept expression id 0, so `TypeInfo` could not report its type and the verifier saw a float binding as non-float | The parser walks an `unsafe` body as a block so its expressions get ids ([`parser.cpp`](src/parser/parser.cpp:133)) | [`check_float_unsafe_phys.curlee`](tests/fixtures/check_float_unsafe_phys.curlee:1) |
| 3 (FU-2) | The `cannot model the result of 'X'` guard was **over-broad** for a direct clause-free float-signature call and **under-broad** for a compound expression | The guard keyed on the expression's surface shape rather than on whether a *modelled* value can reach the unmodelled result | `is_handled_direct_call()` ([`checker.cpp`](src/verification/checker.cpp:2692)) accepts a direct clause-free float-signature call that has no modelled (`Int`/`Bool`) parameter — soundly unconstrained — and lets everything else fall through to fail closed | [`check_float_signature_call_direct.curlee`](tests/fixtures/check_float_signature_call_direct.curlee:1), [`check_float_signature_call_assign_direct.curlee`](tests/fixtures/check_float_signature_call_assign_direct.curlee:1), [`check_float_signature_call_compound.curlee`](tests/fixtures/check_float_signature_call_compound.curlee:1), [`check_float_signature_call_mixed.curlee`](tests/fixtures/check_float_signature_call_mixed.curlee:1), [`check_float_signature_call_assign.curlee`](tests/fixtures/check_float_signature_call_assign.curlee:1) |

**Beneficial side effect of round 2 — record it as an improvement, not a
regression.** Giving `unsafe`-body expressions real ids also fixed an **LSP hover**
defect: hovering a `Phys<T>` read/write inside `unsafe` reported the `Phys` type
where the element type was expected, and it now reports the element type. That is
why the round-2 artefact is a *positive* `check` case
([`check_float_unsafe_phys.curlee`](tests/fixtures/check_float_unsafe_phys.curlee:1))
rather than a diagnostic golden.

**F1 status:** implemented and **accepted with follow-ups**. **Status correction
(2026-09-11 close-out):** the work was committed on branch
`issues/305-306-float-and-ingest` and is **unpushed** (the branch has no upstream;
`origin/develop` exists and has diverged). It is no longer uncommitted, and no
GitHub issue or PR was mutated. Commit subject used:
`feat(float): F32/F64 front end — literals, type rules, hard errors (issue #305 phase F1)`.

**Open items carried forward:**

- **FU-3 — owned by F3 (report-only today).** In `check_float_expr_obligations()`
  ([`checker.cpp`](src/verification/checker.cpp:2743)) the `ArrayLiteralExpr` arm
  ([`checker.cpp`](src/verification/checker.cpp:2783)) is **unreachable** (float
  array element kinds are rejected before it can run) and the `MemberExpr` arm
  ([`checker.cpp`](src/verification/checker.cpp:2776)) only produces a misleading
  `unknown name 'v'`. F3 should delete both or make them precise.
- **FU-4 — owned by F3 (latent today).** `walk_expr_for_obligations()`
  ([`checker.cpp`](src/verification/checker.cpp:2806)) never visits
  `StructLiteralExpr`; it is latent only because struct-typed parameters are
  rejected. Its comment claiming "every leaf is a boundary" is inaccurate.
- **Pre-existing bare-`return` bounds hole — separate issue, owned by neither F2
  nor F3.** A bare `return q[i];` in a function **without** an `ensures` clause is
  never bounds-checked. **Pre-existing at `HEAD` and unrelated to floats** — F1 did
  not introduce it and does not fix it. Reproducer and recommended issue text
  below.
- **Chronically red coverage gate — separate issue.** ≈92.6% line coverage against
  the 94% default ([`coverage.sh`](scripts/coverage.sh:7)) and the 100% CI target;
  red before F1 and red after it. No phase of this plan owns it.

**F3 guidance — supersede the tripwire, do not extend it.** The round-1
`float_vars` name-set ([`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:61),
populated at [`checker.cpp`](src/verification/checker.cpp:3603)) is a **tripwire,
not a foundation**: it exists only so that a predicate, refinement or condition
mentioning a float fails closed with a float-specific span instead of an incidental
`unknown name`. F3's `(r, e)` carrier must **supersede** it, not grow out of it —
and the rewritten float arms must still discharge the **non-float**
sub-obligations of float-typed initializers (`f64(q[i])` must keep discharging the
bounds obligation on `q[i]`, exactly as
[`check_float_let_index_bounds.curlee`](tests/fixtures/check_float_let_index_bounds.curlee:1)
pins). Do not inherit the round-1 "scan for calls, then return" shape as the model
of a float expression: it was a stopgap for a verifier with no float carrier, and
F3 has one.

**Bare-`return` bounds hole — reproducer.** Pre-existing at `HEAD`, `Int`-return
reproducible, **no float reproducer exists** (float programs fail closed at
`run`/`build` before this path matters, and float contracts are F3):

```curlee
// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
// Pre-existing at HEAD (not float-related, present before F1): a bare
// `return q[i];` in a function WITHOUT an `ensures` clause is never bounds-checked.
fn pick(i: Int) -> Int {
  let q: [Int; 8] = [0; 8];
  return q[i];        // i is unconstrained; no obligation is raised here ...
}

fn main() -> Int {
  return pick(99);    // ... so this out-of-bounds access is accepted by `check`
}
```

The same index in a `let` initializer **is** checked — the canonical negative case
is [`check_array_oob_unproven.curlee`](tests/fixtures/check_array_oob_unproven.curlee:1),
which fails with `array index out of bounds for 'q' (array length 8)`. Two halves
cause the gap and both must be fixed: a returned expression's bounds obligation
comes from *lowering* it, but [`check_return()`](src/verification/checker.cpp:3330)
returns immediately when the signature has no `ensures`
([`checker.cpp`](src/verification/checker.cpp:3345)), and the `ReturnStmt` handler
([`checker.cpp`](src/verification/checker.cpp:3789)) only scans the expression for
calls — it never walks it for obligations the way a `let` initializer is walked
([`walk_expr_for_obligations()`](src/verification/checker.cpp:2806)).

**Recommended issue text** (for whoever owns the tracker; file verbatim):

- **Title:** `verifier: a bare 'return q[i];' in a function without an 'ensures' clause is not bounds-checked`
- **Labels:** `bug`, `soundness`, `status:ready` — no float dependency.
- **Repro:** the fenced program above; `curlee check` on it succeeds (rc 0, no diagnostic).
- **Expected:** `curlee check` fails with `array index out of bounds for 'q' (array length 8)`, matching [`check_array_oob_unproven.curlee`](tests/fixtures/check_array_oob_unproven.curlee:1).
- **Impact:** an out-of-bounds access the verifier is supposed to catch is silently accepted whenever the enclosing function declares no `ensures`. That is soundness-relevant to the "no proof, no run" claim, not a diagnostic-quality nit.
- **Hypothesis:** bounds obligations are discharged only on paths that call `lower_expr` on the indexed expression. [`check_return()`](src/verification/checker.cpp:3330) bails out early on `func->ensures.empty()` ([`checker.cpp`](src/verification/checker.cpp:3345)) before lowering the returned expression, and its caller ([`checker.cpp`](src/verification/checker.cpp:3789)) walks the expression for calls only. Likely fix: walk the returned expression for obligations (as the `let` path does via [`walk_expr_for_obligations()`](src/verification/checker.cpp:2806)) or lower it unconditionally for obligation purposes, using the lowered value only when `ensures` clauses exist.
- **Note:** pre-existing at `HEAD`; found by the F1 verification rounds, not introduced by them.

**Scope caveat on this log.** The gate numbers above are the F1 session's final-run
results as reported; this close-out had no shell, so `ctest`, `smoke.sh`, the
orphan-golden audit, the quality audit and the coverage run were **not re-executed**
while writing this log. Every `file:line` cited here was opened and confirmed
against the working tree during the close-out.

### F2 implementation log (2026-09-11)

**Phase F2 (execution: VM + codegen) is implemented and accepted with
follow-ups.** Tracker issue **#307**. What shipped, the one verification defect
(the x87 `--link` divergence), the standing limitations, and the gate numbers.
Every `file:line` below was opened and confirmed during this close-out; the gate
numbers are as reported by the F2 session.

**What F2 delivered (concise):**

- **VM float carrier.** Two new `ValueKind`s `F32`/`F64`
  ([`value.h`](include/curlee/vm/value.h:47)); one `double` payload field with the
  kind as the width tag, and an `F32` value is rounded to binary32 before storage
  so a `Value` is never "a double that happens to hold an F32"
  ([`value.h`](include/curlee/vm/value.h:112)). Equality follows IEEE (`-0.0 ==
  0.0`, `NaN != NaN`) ([`value.h`](include/curlee/vm/value.h:307)).
- **13 float opcodes** ([`bytecode.h`](include/curlee/vm/bytecode.h:95)):
  `AddFloat`, `SubFloat`, `MulFloat`, `DivFloat`, `NegFloat`, `EqualFloat`,
  `NotEqualFloat`, `LessFloat`, `LessEqualFloat`, `GreaterFloat`,
  `GreaterEqualFloat`, `ToF32`, `ToF64`. Arithmetic runs at the operand's width
  so every result is single-rounded; comparisons push `Bool`; `ToF32`/`ToF64`
  are the explicit conversions.
- **Shortest-round-trip decimal formatter** ([`float_format.h`](include/curlee/base/float_format.h:37)),
  used by the freestanding emitter and the VM's value display; the emitted text
  always carries a `.`, an exponent, or a non-finite spelling, so appending the
  `f` suffix for a `float` literal is always valid C.
- **Chunk codec constant kinds 4/5** — f32 as a 4-byte binary32 bit pattern
  ([`chunk_codec.cpp`](src/vm/chunk_codec.cpp:202)), f64 as an 8-byte binary64 bit
  pattern ([`chunk_codec.cpp`](src/vm/chunk_codec.cpp:209)), **version-gated to
  v2**: a v1 chunk carrying one is rejected as `unknown constant kind`, the
  pre-F2 behaviour ([`chunk_codec.cpp`](src/vm/chunk_codec.cpp:489)). Additive:
  the format version stays 2, every previously-encoded chunk still decodes, and
  `bundle.format_version` is untouched ([`chunk_codec.h`](include/curlee/vm/chunk_codec.h:51)).
- **Freestanding x86_64 emission.** `F32`→`float`, `F64`→`double`
  ([`codegen.cpp`](src/codegen/codegen.cpp:360)); float literals emitted with the
  shortest round-tripping text ([`codegen.cpp`](src/codegen/codegen.cpp:1973)).
- **i386 freestanding rejection** with the §5.5 diagnostic
  ([`codegen.cpp`](src/codegen/codegen.cpp:765)) and the **x86_64 `--link`
  rejection** ([`codegen.cpp`](src/codegen/codegen.cpp:756)), latched once at the
  first float use ([`codegen.cpp`](src/codegen/codegen.cpp:748)).
- **Artefacts.** Codegen goldens `tests/codegen/float.expected` and
  `ingest_u8_16.expected` registered at
  [`codegen_tests.cpp`](tests/codegen_tests.cpp:159); CLI goldens
  `run_float_ok.*`, `run_float_value.*`, `build_float_value.stdout.golden`,
  `build_float_i386_not_supported.stderr.golden`,
  `build_float_link_not_supported.stderr.golden`, wired at
  [`cli_diagnostics_golden_tests.cpp`](tests/cli_diagnostics_golden_tests.cpp:2431)
  through [`cli_diagnostics_golden_tests.cpp`](tests/cli_diagnostics_golden_tests.cpp:2483).

**The F2 verification defect.**

| Defect | Cause | Fix | Pinning artefact |
|---|---|---|---|
| `curlee build --link` produced a kernel that would **disagree with the verified VM** on any float program — a false guarantee, since it built successfully | The x86_64 `--link` target compiled the emitted C with the boot flag set `-mno-sse -mno-sse2` (the boot stub never set `CR4.OSFXSR`), forcing x87 / 80-bit excess precision, while the VM and `--target freestanding-c` use SSE single/double rounding, so the single-rounding model of §4.3 did not hold | **Fail closed first, then lift (issue #314)**: `--link` rejected any `F32`/`F64` with a span-precise diagnostic until the boot path enabled SSE (`crt0.S` now sets `CR4.OSFXSR`; the kernel compiles with SSE2 plus `-ffp-contract=off`); the float-kernel qemu boot step in `scripts/freestanding_ci.sh` asserts the kernel bits (`e254d850`) match the VM | The old fail-closed pin (`build_float_link_not_supported` fixture + golden) is removed; the lift is pinned by [`float_link_boot.curlee`](tests/codegen/float_link_boot.curlee:1) + [`float_crt0.S`](tests/freestanding/float_crt0.S:1) |

**Standing limitations (F2):**

- **i386 freestanding** rejects `F32`/`F64` (F5, §5.5).
- **`curlee build --link`** accepts `F32`/`F64` on x86_64 since **#314** (SSE
  on the boot path); `--arch i386` still rejects them.
- **`F32`/`F64` are not array element kinds** — `[F32; N]` is a hard error
  (§5.3); tracker issue **#310**.

**Gates at the end of the F2/F3 work** (as reported by the sessions; this
close-out had no shell and did **not** re-run them):
`ctest --preset linux-debug` **105/105**; `scripts/smoke.sh` **passed**;
`scripts/freestanding_ci.sh` **passed**; `scripts/check_orphan_goldens.py` **0
orphans**; `scripts/quality_audit.py` **49 total violations, all soft, +2 net**
versus the pre-work baseline (3 new `file.loc` soft warnings on pre-existing files
— `include/curlee/parser/ast.h`, `src/verification/predicate_lowering.cpp`,
`tests/chunk_codec_tests.cpp` — and one duplicate-window violation removed). The
**coverage gate is chronically red** (≈91.5% line against the 94% script default
and the 100% CI target) — pre-existing and tracked separately, issue **#302**.
No pre-existing golden was modified or deleted. Nothing was pushed.

**F2 status:** implemented and committed on branch
`issues/305-306-float-and-ingest`; the branch has **no upstream** and the work is
**unpushed** (`origin/develop` exists and has diverged).

### F3 implementation log (2026-09-11)

**Phase F3 (verification: the Real + error-budget model) is implemented and
accepted with named limitations.** Tracker issue **#308**. Four false proofs were
found by the F3 verification and fixed; each is pinned by a fixture. Every
`file:line` below was opened and confirmed during this close-out.

**What F3 delivered (concise):**

- **Distinctly tagged `(r, e)` carrier.** `PredType::Float`
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:52)) and a
  `TypedExpr` carrying a `FloatTerm` plus the optional `BranchFacts`
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:64));
  `FloatTerm` and `BranchFacts` are declared in the header
  ([`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:63),
  [`predicate_lowering.h`](include/curlee/verification/predicate_lowering.h:90)).
  A float atom in an `Int`/`Bool` position is a span-precise hard error, so a
  float predicate can never slip through an `Int`-tagged gate.
- **Linear real + error budget.** Exact per-operator bounds including the `*`
  cross terms and the `/` divisor floor
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:485));
  `float_unit_roundoff` = 2^-24 (F32) / 2^-53 (F64)
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:292));
  `float_max_finite` = 2^104 / 2^971
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:303));
  `float_exact_int_limit` = 2^24 / 2^53
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:275)).
- **Magnitude/finiteness obligation** (§4.3 step 4), raised for every float term a
  proved clause depends on, with operand-magnitude bounds pinned; unprovable ⇒
  verification failure ([`checker.cpp`](src/verification/checker.cpp:1970)).
  Buffered obligations (the `§4.3` divisor floor, the `§5.2` `Int`→float
  exactness limit) are drained on every path
  ([`checker.cpp`](src/verification/checker.cpp:1931),
  [`checker.cpp`](src/verification/checker.cpp:1999)).
- **The per-operator assume/prove/deny truth table**
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:588)) and
  the **negation rule** ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:833));
  §4.3 steps 5–6 are corrected to exactly this table.
- **The non-trivial contract verifies end to end.**
  [`check_float_contract_linear.curlee`](tests/fixtures/check_float_contract_linear.curlee:1)
  (`v + bias` and the literal-scaled `3.0 * v`), golden
  `check_float_contract_linear.golden` wired at
  [`cli_diagnostics_golden_tests.cpp`](tests/cli_diagnostics_golden_tests.cpp:2618).

**The four false proofs (defect → cause → fix → pinning artefact).**

| # | Defect | Cause | Fix | Pinning artefact |
|---|---|---|---|---|
| 1 | A float-bearing function's **whole body could be skipped**, silently dropping its array-bounds and call-site `requires` obligations — an unverified body reported as verified | Float-bearing signatures were not registered in the verifier's signature table, so the body was treated as unknown (the same class as F1's round-1 finding; re-confirmed in the F3 pass) | Keep float-bearing signatures registered, and hard-error their clauses instead of dropping the function | [`check_float_body_bounds.curlee`](tests/fixtures/check_float_body_bounds.curlee:1), [`check_float_body_call_requires.curlee`](tests/fixtures/check_float_body_call_requires.curlee:1), [`check_float_main_bounds.curlee`](tests/fixtures/check_float_main_bounds.curlee:1), [`check_float_predicate.curlee`](tests/fixtures/check_float_predicate.curlee:1) |
| 2a | Strict `>` / `<` used the **non-strict** margin in `prove`, so `ensures result > 0.0` was discharged with `result == 0.0` | The `prove` side reused the `>=`/`<=` margin instead of the strict one | `prove` for `>` / `<` is now **strict** (`r_a − e_a > r_b + e_b`); minimal repro: `v` pinned to exactly `0.0`, `ensures result > 0.0` | [`check_float_strict_prove_gt.curlee`](tests/fixtures/check_float_strict_prove_gt.curlee:1), [`check_float_strict_prove_lt.curlee`](tests/fixtures/check_float_strict_prove_lt.curlee:1); positive control [`check_float_strict_margin_ok.curlee`](tests/fixtures/check_float_strict_margin_ok.curlee:1) |
| 2b | Strict `>` / `<` used the **strict** relation in `deny`, so the else-branch fact was contradictory for equal operands and **the else branch could prove anything** | `deny` reused the strict margin; `x_a <= x_b` implies only the **non-strict** `r_a − e_a <= r_b + e_b` | `deny` for `>` / `<` is now **non-strict**; minimal repro: `a == b == 1.0`, `if (a > b) … else return 5.0`, `ensures result <= 0.0` | [`check_float_else_leak.curlee`](tests/fixtures/check_float_else_leak.curlee:1), [`check_float_while_deny.curlee`](tests/fixtures/check_float_while_deny.curlee:1) |
| 3 | `prove(!A)` used `deny(A)`, which is only **necessary** for `¬A`, so `ensures !(…)` was discharged from a strictly weaker relation | The role table had no negation rule; it used `{deny, deny, assume}` for `!A` | `prove(!A) = ¬assume(A)` (the contrapositive of `A ⇒ assume(A)`), `assume(!A) = deny(A)`, `deny(!A) = assume(A)` | [`check_float_neg_clause_repro.curlee`](tests/fixtures/check_float_neg_clause_repro.curlee:1); controls [`check_float_neg_clause_ok.curlee`](tests/fixtures/check_float_neg_clause_ok.curlee:1), [`check_float_neg_clause_boundary_mid1.curlee`](tests/fixtures/check_float_neg_clause_boundary_mid1.curlee:1), [`check_float_neg_clause_boundary_mid100.curlee`](tests/fixtures/check_float_neg_clause_boundary_mid100.curlee:1) |
| 4 | **Loop-carried and branch-joined float bindings leaked the pre-loop fact** into the continuation, so a loop's body could set the value and the continuation still proved the pre-loop claim — a false proof | The loop/branch handler reused the binding's pre-loop `(r, e)` carrier instead of a fresh one | A fresh per-iteration / per-join `(r, e)` carrier, exactly as for `Int`/`Bool`; minimal repro: `t` starts `0.0`, loop body sets `t = 5.0`, `ensures result <= 0.0` | [`check_float_loop_poststate.curlee`](tests/fixtures/check_float_loop_poststate.curlee:1) (`<`, `>`, F32 and F64 variants); positive controls [`check_float_loop_ok.curlee`](tests/fixtures/check_float_loop_ok.curlee:1), [`check_float_cond_branch_fact.curlee`](tests/fixtures/check_float_cond_branch_fact.curlee:1) |

**Standing limitations (F3), recorded as limitations rather than fixed:**

- **A computed float cannot be compared for equality** — `==`/`!=` on computed
  floats is a span-precise hard error (an interval cannot prove equality);
  [`check_float_reject_computed_equality.curlee`](tests/fixtures/check_float_reject_computed_equality.curlee:1).
- **A symbolic weight × state product is out of fragment** (§4.6): a product of
  two symbolic floats is rejected as non-linear, whether the weights are
  parameters or ingested constants;
  [`check_float_reject_nonlinear_product.curlee`](tests/fixtures/check_float_reject_nonlinear_product.curlee:1).
  Routing: **#312**.
- **The `Int → F32/F64` exactness obligation is not raised for a bare discarded
  `let t: F64 = f64(n);`** — the obligation machinery exists
  ([`predicate_lowering.cpp`](src/verification/predicate_lowering.cpp:275),
  drained at [`checker.cpp`](src/verification/checker.cpp:1931)) but nothing
  consumes it on that path, so an out-of-exact-range discarded conversion is not
  flagged. Known gap.
- **The fragment is deliberately conservative and rejects some true claims.**
  Concretely, §6's `3.0 * v` bound needs **`301.0`, not `300.0`**, because the
  §4.3 step-5 margin rule requires the proved gap to dominate the accumulated
  error budget ([`check_float_contract_linear.curlee`](tests/fixtures/check_float_contract_linear.curlee:18)).
- **FU-3 / FU-4** (the unreachable `ArrayLiteralExpr` arm and misleading
  `MemberExpr` diagnostic in `check_float_expr_obligations()`, and the missing
  `StructLiteralExpr` visit in `walk_expr_for_obligations()`) were recorded by the
  F1 log as F3-owned cleanup. This close-out did **not** re-verify their status.

**Gates at the end of the F2/F3 work:** identical to the F2 log above —
`ctest --preset linux-debug` **105/105**, smoke and freestanding CI **passed**, **0
orphan goldens**, quality audit **49 soft violations (+2 net)**, coverage
**chronically red** (≈91.5% vs 94%/100%, issue **#302**), no pre-existing golden
modified or deleted.

**F3 status:** implemented and committed on branch
`issues/305-306-float-and-ingest`; **unpushed**. The wiki fragment page
`wiki/Verification-Scope.md` §4.7 (the float fragment) is written and committed in
the wiki repo (three commits, unpushed) — see §13.

## 12. Gating note

Per repo policy, code changes require an Issue gated `status:ready`
([`copilot-instructions.md`](.github/copilot-instructions.md:81)) and any fragment
expansion requires an Issue with acceptance criteria + tests + a wiki update
([`copilot-instructions.md`](.github/copilot-instructions.md:24)). **Status
correction (2026-09-11 close-out):** implementation has since happened under the
`status:ready` follow-ups (#307 = F2, #308 = F3, #311 = the #306 track-1 ingestion
phase), and all of it is **committed on branch
`issues/305-306-float-and-ingest`, unpushed**. The original gating text below is
retained as the plan of record: #305's "decided and written up" criterion is
satisfied by §4, and the §12.2 table is the current tracker state.

**Revised by review (M17):** the proposed follow-up issues must restate #305's
acceptance criterion 1 as **"parses, type-checks and codegens for **x86_64**
freestanding"** — *not* "for VM and freestanding" as the issue currently words
it. The spec (§5.5) rejects `F32`/`F64` on the i386 freestanding target as a hard
error, so the F1/F2 phases cannot be accepted against wording they cannot meet.
The restatement belongs in the F1 and F2 issue bodies; the i386 lifting work is
F5, a separate issue.

### 12.1 Follow-up `status:ready` issues (tracker work implied by F1)

Cumulative list: F1 adds the entries below and changes nothing above. Details,
reproducers and evidence live in the F1 implementation log (§11).

- **Bare-`return` bounds check — new, pre-existing hole, file as its own issue.**
  A `return q[i];` in a function without an `ensures` clause is never
  bounds-checked: **pre-existing at `HEAD`**, soundness-relevant, no float
  dependency. Reproducer, impact and hypothesis are in §11; the issue is owned by
  neither F2 nor F3. **Tracker: #313 (open, pre-existing).**
- **FU-3 and FU-4 — absorbed into the F3 issue, not filed separately.**
  **Status: not re-verified in the F2/F3 close-out.** The
  unreachable `ArrayLiteralExpr` arm and the misleading `MemberExpr` diagnostic in
  [`check_float_expr_obligations()`](src/verification/checker.cpp:2743)
  ([`checker.cpp`](src/verification/checker.cpp:2783),
  [`checker.cpp`](src/verification/checker.cpp:2776)), and the missing
  `StructLiteralExpr` visit plus the inaccurate "every leaf is a boundary" comment
  in [`walk_expr_for_obligations()`](src/verification/checker.cpp:2806), belong in
  the F3 issue body as cleanup/acceptance text.
- **Coverage gate — tracked separately, owned by no phase here.** **Status
  correction (2026-09-11): issue #302.** The gate was ≈92.6% line at the end of F1
  and is **≈91.5%** after the F2/F3 work, against the 94% script default
  ([`coverage.sh`](scripts/coverage.sh:7)) and the 100% CI target — chronically
  red, before F1 and still red. It needs its own issue rather than a phase in this
  plan.

### 12.2 Tracker state after F1/F2/F3 (2026-09-11)

The follow-up list now matches the tracker. The §12.1 entries above are not
renumbered or deleted; this table corrects their status and adds the F2/F3 issues.

| Issue | Scope | Status |
|---|---|---|
| **#307** | F2 — codegen (freestanding C) + VM execution | **Delivered** on `issues/305-306-float-and-ingest` (unpushed); detail: the §11 F2 implementation log. |
| **#308** | F3 — verifier: the Real + error-term abstraction | **Delivered** on the same branch (unpushed); detail: the §11 F3 implementation log. Four false proofs found and fixed. |
| **#309** | F4 — `CURLEE_VERIFY_FP=1` exact `QF_FP` escalation path | **Open.** Default path unchanged; the `QF_FP` edit-time benchmark is still open (§2.4 U3). |
| **#310** | Float array element kinds (`[F32; N]` / `[F64; N]`) | **Open.** `F32`/`F64` are not in the array element allowlist (§5.3); #306 phase I-B depends on it. |
| **#312** | Verifier-visible immutable `ingest`-initialised constants | **Open.** Closes the §4.6 weighted-sum limit (together with #310). |
| **#313** | Bare `return q[i];` in a function without an `ensures` clause is not bounds-checked | **Open, pre-existing at `HEAD`.** The §12.1 entry above; reproducer in §11. |
| **#314** | SSE on the boot path (lifting the `-mno-sse -mno-sse2` boot flag set for x86_64) | **Implemented in the worktree, awaiting CI** (issue left open; no close/commit per task constraints). `crt0.S` sets `CR4.OSFXSR`, `--link` compiles x86_64 kernels with SSE2 plus `-ffp-contract=off`, and the float-kernel qemu boot step asserts VM agreement. |
| **#315** | Bare-relative-filename + `import` SIGABRT in the CLI | **Open, pre-existing.** Not float-related; recorded here because it surfaced during the same verification work. |

**Ingestion (the sibling doc's I-A phase)** was implemented under tracker issue
**#311** (the implementation issue for #306 track 1) — see
[`plans/issues/11-constant-array-ingestion.md`](plans/issues/11-constant-array-ingestion.md:1)
and its own I-A implementation log.

## 13. Blast radius on the wiki

- [`wiki/Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:1) —
  **recorded now** (decision + not-implemented label, §1 and §3.5 tables).
- [`wiki/Language-Syntax.md`](wiki/Language-Syntax.md:1) — **recorded** for the
  `F32`/`F64` syntax; the locked `core_type` production
  ([`Language-Syntax.md`](wiki/Language-Syntax.md:303)) is left unchanged so it
  continues to describe shipped behaviour.
- [`wiki/Verification-Scope.md`](wiki/Verification-Scope.md:1) — **§4.7 (the float
  fragment) is now written and committed in the wiki repo (three commits,
  unpushed)**, satisfying the F3 phase's policy requirement
  ([`copilot-instructions.md`](.github/copilot-instructions.md:132)). **Status
  correction (2026-09-11):** the earlier line here said Verification-Scope was
  "not touched now"; that described the pre-F3 state and is superseded.
- **Wiki caveat recorded now (review M19b):** the
  [`Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:100)
  entry summarised "explicit-only `Int`↔`Float` … conversions" without the
  contract-side caveat, so it read as *more* permissive than §5.2 decides. The
  wiki now says the `F32`/`F64` → `Int` truncating conversion is
  computation-only and **out of scope in contracts**.
- If this decision were rejected in favour of `QF_FP`, the same wiki pages change
  again, plus the fragment lists in `Verification-Scope.md` §4.1/§4.3 and the
  removal of the escalation env var from the records.

## 14. Acceptance criteria for #305 (traceability)

| Issue criterion | Where satisfied |
|---|---|
| Float literal + arithmetic parses, type-checks, codegens for VM and freestanding | Phases F1 + F2 (§8) — **Revised by review (M17: "codegens for VM and **x86_64** freestanding"; i386 freestanding is the §5.5 hard error, not a target this phase can meet)** |
| At least one non-trivial `requires`/`ensures` contract over `Float` verifies end to end | Phase F3 (§8) — **Revised by review (B3/B4: the contract must be weight-free or literal-weighted **linear**; a symbolic weight × state product is out of fragment, §4.6)** |
| Verification-strategy question decided and written up, tradeoff in the wiki alongside Stability-and-Supported-Fragment | §4 (this doc) + [`wiki/Stability-and-Supported-Fragment.md`](wiki/Stability-and-Supported-Fragment.md:1) |
| `curlee check`/`curlee run` fixtures + golden diagnostics | §9 |
