# Stability and supported fragment

Linux is the supported compiler host;
the freestanding output targets are x86-64 and i386. Host and runtime
requirements are in [platform support](platform-support.md).

## Language and execution

| Surface | Current boundary | Evidence |
| --- | --- | --- |
| Functions, assignment, conditionals and loops | VM and freestanding C | `tests/run/`, `tests/codegen/` |
| Imports, aliases and shared declarations | One merged program; duplicate names and cycles are rejected | [Modules](modules.md), `tests/cli_check_import_*` |
| Cross-module contracts and explicit interfaces | Retained imported contracts; `Post => Pre` chaining; bottom-up verification; `interface` conformance (scalar clauses) | [Modules](modules.md), `tests/fixtures/import_contracts/`, `tests/cli_check_import_contract_tests.cpp` |
| Integer and Boolean expressions | Arithmetic, bitwise operations and comparisons | `tests/codegen/bitwise.curlee`, `scripts/verify_trunc_divmod.sh` |
| Fixed-size integer arrays | Local and module bindings, indexed reads/writes; reference parameters have separate alias rules | [Contracts](contract-language.md), `scripts/verify_ref_array.sh` |
| Single-owner `Box<[T]>` | Scalar owners from `box_new::<T>`; VM and freestanding C (bounded 1 MiB / 64-slot arena descriptors, issues #353/#354). Stored/nested/extern Box unsupported | `tests/contracts/box/*.curlee`, `scripts/verify_box_arena.sh` |
| Slices `&[T]` / `&mut [T]` and `len()` | Parameter-only borrowed views of fixed arrays (scalar and scalar-field struct elements); symbolic-length bounds proofs for reads and (for `&mut [T]`) writes; reference-parameter alias rules; VM and freestanding C (pointer + length). Slicing expressions and stored slices are unsupported | [Slices design](../plans/slices-heap-design.md), `tests/contracts/array_reads/slice_*.curlee`, `scripts/verify_slice_len.sh` |
| Scalar constants and array list literals | Compile-time constants; a list-initialized `static` remains mutable | `tests/cli_check_const_*`, `tests/cli_check_static_list_tests.cpp` |
| `F32` and `F64` scalars | VM and x86-64 C emission (including x86-64 linked kernels with SSE2); fixed-size float arrays in x86-64 C emission; i386 floats and i386 linked float kernels remain unsupported | [Float design](../plans/issues/10-float-type-verification.md) |
| Integer `.npy` ingestion | Build-time loading into fixed-size module arrays | `tests/ingest_robustness_tests.cpp`, [ingestion design](../plans/issues/11-constant-array-ingestion.md) |
| Physical memory, port I/O and extern functions | Freestanding trust boundaries; require the documented capabilities and unsafe context | `tests/audit/`, [execution](Running-Programs.md) |
| Hosted I/O and containers | Supported VM builtins and standard-library wrappers; unavailable to freestanding C | `stdlib/v1/std/`, `tests/vm_tests.cpp` |
| General `Vec<T>` | `T` in `Int, Bool, String, U8, U16, U32, U64, F32, F64`; explicit kind-suffixed builtins, capacity-bounded, runtime-checked; unavailable to both C targets | [Structured data](Structured-Data-%28Future%29.md), `tests/vm_issue390_tests.cpp`, `tests/types_issue390_tests.cpp` |
| `Option<T>` / `Result<T>` / `?` | `Some`/`None`, `Ok`/`Err(String)` with explicit kind suffixes; postfix `?` early-returns from same-kind enclosing functions; VM-only | [Structured data](Structured-Data-%28Future%29.md), `tests/vm_issue390_tests.cpp`, `tests/types_issue390_tests.cpp` |
| String-keyed `Map<V>` | `V` in the general element set; capacity-bounded, insertion-ordered, runtime-checked; VM-only | [Structured data](Structured-Data-%28Future%29.md), `tests/vm_issue390_tests.cpp`, `tests/types_issue390_tests.cpp` |
| Typestates and `@linear` parameters | `state` machines, `File<Open>` arguments, signature-declared transitions, exactly-once consumption; states erase to opaque handles in freestanding C | [Syntax](Language-Syntax.md), `tests/fixtures/check_state_*.curlee`, `tests/fixtures/check_linear_*.curlee` |

The table identifies tested feature families; it does not promise every
combination is supported. Fixed-size arrays do not imply dynamically sized
arrays, arbitrary pointer operations or heap proofs. A `&[T]` or `&mut [T]` slice
is only a borrowed view of a fixed array; it does not imply heap
allocation, ownership, or temporal (use-after-free) proofs.

## Verification

The [verification scope](Verification-Scope.md) describes the implemented
model and known gaps. Contracts include `requires`, `ensures`, refinements,
bounded `forall`, frame clauses, array reads and static-array invariants.
[Loop contracts](loop-contracts.md) and [fuel contracts](fuel-contracts.md)
describe their separate obligations and limits. Relational `equiv`
declarations are proved by product construction within the straight-line
fragment; loop-bearing equivalence fails closed.

A successful proof concerns the declared property under that model. It does
not cover hardware behavior, external function bodies, integer overflow
safety outside the model, or the correctness of the compiler itself.

## Compatibility

The machine-readable [compatibility policy](../.github/compatibility-policy.json)
defines the versioned guarantees. Internal VM bytecode layout and diagnostic
wording are not covered by the bundle-format guarantee. Do not infer an
internal chunk version from the outer bundle format version.

The [earlier wiki snapshot](archive/wiki-2026-08/Stability-and-Supported-Fragment.md)
is retained for history. Its older restrictions are not current support rules.
