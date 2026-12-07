# Curlee

[![CI](https://github.com/Capsize-Games/curlee/actions/workflows/ci.yml/badge.svg)](https://github.com/Capsize-Games/curlee/actions/workflows/ci.yml)
[![license: Apache-2.0](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE)
[![Discord](https://img.shields.io/badge/Discord-Join%20the%20community-5865F2?logo=discord&logoColor=white)](https://discord.gg/7254Hkzc4T)
[![last commit](https://img.shields.io/github/last-commit/Capsize-Games/curlee)](https://github.com/Capsize-Games/curlee/commits/master)
[![release](https://img.shields.io/github/v/release/Capsize-Games/curlee)](https://github.com/Capsize-Games/curlee/releases)

Curlee is a C++23 implementation of a verification-first programming language. It checks contracts with Z3 before `run` or `build` proceeds. **No proof, no run.**

Curlee limits what it accepts on purpose. The verifier must prove every contract before `run` or `build` proceeds, and proof is only possible inside a bounded fragment. Instead of silently compiling what it cannot prove, Curlee rejects it with a diagnostic naming the exact limitation. Every program that compiles has had its stated properties proven; array and arithmetic failures become explicit errors (proven bounds or runtime guards) rather than undefined behavior, and the boundary never moves silently: the table below is the contract. The v1.12.0 production-readiness sweep closed the exit-alpha gate; the measured results are in the [exit-alpha record](docs/Exit-Alpha-v1.12.0.md).

### Language surface

| Status | Construct | Notes |
| --- | --- | --- |
| Supported | Functions, assignment, conditionals, loops | VM and freestanding C |
| Supported | Imports, aliases, shared declarations | one merged program; duplicates and cycles rejected |
| Supported | Contracts: `requires`/`ensures`, refinements, bounded `forall`, frame clauses, loop invariants/variants, fuel bounds | checked by Z3 before anything runs |
| Supported | Integer and Boolean arithmetic, bitwise ops, comparisons | includes `strict_overflow` checking |
| Supported | Fixed-size integer arrays | reads/writes proven in bounds or runtime-guarded |
| Supported | Single-owner `Box<[T]>` | bounded 1 MiB / 64-slot arena descriptors |
| Supported | Slices `&[T]` / `&mut [T]`, `len()` | borrowed views of fixed arrays only |
| Supported | Scalar constants, array list literals | compile-time constants |
| Supported | `F32` / `F64` scalars | VM and x86-64 emission (including x86-64 linked kernels with SSE2); fixed-size float arrays in x86-64 C |
| Supported | `Result<T>` / `Option<T>` / `?`, string-keyed `Map<V>`, general `Vec<T>` | VM-only; capacity-bounded, runtime-checked |
| Supported | Typestates, `@linear` parameters | exactly-once consumption, checked at signatures |
| Supported | Physical memory, port I/O, `extern` functions | freestanding trust boundaries; need capabilities and `unsafe` |
| Supported | Hosted I/O and standard-library wrappers | VM; `stdlib/v1/std/` |
| Supported | Build-time `int64` `.npy` ingestion | loads into fixed-size module arrays |
| Supported | `curlee fmt`, full LSP server, installer, benchmarks | v1 tooling |
| Unsupported | Dynamically sized or unbounded arrays | use capacity-bounded `Vec<T>` instead |
| Unsupported | General pointer arithmetic |  |
| Unsupported | General heap and temporal (use-after-free) proofs | slices never confer ownership |
| Unsupported | Stored or nested `Box`, stored slices, slicing expressions |  |
| Unsupported | Unrestricted quantification | bounded `forall` only |
| Unsupported | Arbitrary nonlinear arithmetic |  |
| Unsupported | i386 float emission and i386 linked float kernels |  |
| Unsupported | Windows or macOS hosts | Linux-only |
| Unsupported | Hosted-only features in freestanding C | `Vec`/`Map`/`Option` runtime, hosted I/O |
| Unsupported | General generics | explicit kind-suffixed builtins instead; see [Structured data](docs/Structured-Data-%28Future%29.md) |

The table is the boundary. Full rules, evidence links and target restrictions live in the [supported fragment](docs/Stability-and-Supported-Fragment.md) and [verification scope](docs/Verification-Scope.md).

## Provenance

The Curlee syntax was designed by a human. The implementation was written by automated AI coding agents working under the maintainer's direction, except for contributions attributed to the community.

## Who it is for

- Developers of small freestanding kernel and driver functions whose contracts are checked before code runs or is emitted as C.
- Language and verification researchers who want a bounded, fail-closed fragment instead of unrestricted quantification and general heap reasoning.
- Integrators evaluating Curlee on a named, reproducible workload; the first documented case is the JOE OS kernel/driver port ([adoption roadmap](docs/adoption-roadmap.md)).

If the table above covers what you need, the [Getting Started](docs/Getting-Started.md) guide gets you running in minutes.

## 5-minute quickstart

The supported host is Linux; Windows and macOS are unsupported. On Ubuntu/Debian, install the build dependencies exactly as in [Getting Started](docs/Getting-Started.md):

```bash
sudo apt-get update
sudo apt-get install -y cmake ninja-build g++ libz3-dev pkg-config
```

Configure and build:

```bash
cmake --preset linux-debug
CMAKE_BUILD_PARALLEL_LEVEL=1 cmake --build --preset linux-debug
```

Check and run a verified example. `check` verifies a source file; `run` verifies first, then executes the supported VM subset:

```bash
./build/linux-debug/curlee check examples/mvp_run_int.curlee
./build/linux-debug/curlee run examples/mvp_run_int.curlee
```

See [Getting Started](docs/Getting-Started.md), [Running Programs](docs/Running-Programs.md), and [platform support](docs/platform-support.md) for details and limits. If `libz3-dev` is not installed, CMake can build its pinned Z3 dependency instead; see [Getting Started](docs/Getting-Started.md).

## Examples

These files exist under [`examples/`](examples/) today:

| Example | What it shows |
| --- | --- |
| [`examples/mvp_run_int.curlee`](examples/mvp_run_int.curlee) | Smallest verified program: an `ensures result == 1 + 2` contract on `main`, used in the quickstart above |
| [`examples/mvp_run_control_flow.curlee`](examples/mvp_run_control_flow.curlee) | Verified control flow across a helper call, `if`/`else`, and a loop return |
| [`examples/enum_variant_ops.curlee`](examples/enum_variant_ops.curlee) | Enum variant check and unwrap on a `Maybe` value |
| [`examples/pilot_budget_gate.curlee`](examples/pilot_budget_gate.curlee) | A `requires`-guarded budget projection with named constants |
| [`examples/linear_capability.curlee`](examples/linear_capability.curlee) | Linear capability flow sketch; its own header comment marks it not executable yet |
| [`examples/linear_ownership.curlee`](examples/linear_ownership.curlee) | Ownership-transfer sketch; not presented as a runnable VM example |

Sketches marked non-executable are design notes, not runnable examples; the support boundary is the table above.

## Supported workflows

- Check function contracts, refinements, array bounds and declared loop/fuel obligations within the [verification scope](docs/Verification-Scope.md).
- Run supported programs on the fuel-bounded VM.
- Emit freestanding C and link x86-64 or i386 kernel images, subject to the [target restrictions](docs/Stability-and-Supported-Fragment.md).
- Manage local packages with pinned dependencies (`curlee deps lock` / `curlee deps verify`); see [Packages](docs/Packages.md).

The compiler resolves imports, checks types and sends proof obligations to Z3 before VM bytecode or C generation. [CONTRIBUTING.md](CONTRIBUTING.md) contains the full build and test commands.

## Project status

The current workflows and known limits are described in the [supported fragment](docs/Stability-and-Supported-Fragment.md). Verification covers only the implemented model; hardware, external function bodies, the host, and toolchain remain outside a Curlee proof. The [verification roadmap](docs/verification-roadmap.md) records a concrete use case and rules for deciding scope, and the [adoption roadmap](docs/adoption-roadmap.md) records how the fragment, external validation, and downstream integration are intended to grow.

The **Production support matrix** and **Exit-alpha criteria** in the [release checklist](docs/Release-Checklist-and-Versioning.md) define the policy targets; exit-alpha was measured for v1.12.0 in the [exit-alpha record](docs/Exit-Alpha-v1.12.0.md). Current work is tracked in the [JOE OS Driver-Port Language Support milestone](https://github.com/Capsize-Games/curlee/milestone/1) and [Performance milestone](https://github.com/Capsize-Games/curlee/milestone/2).

## Documentation and contributing

Maintained documentation is in [`docs/README.md`](docs/README.md). It includes the syntax, verification, execution, bundle, and platform references. The GitHub Wiki has been migrated; its page-level provenance is in [`docs/wiki-migration-history.md`](docs/wiki-migration-history.md).

See [CONTRIBUTING.md](CONTRIBUTING.md) for contribution guidance (including the bounded-task process), [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) for community standards, and [SECURITY.md](SECURITY.md) for vulnerability reporting (do not open a public issue for a security vulnerability).

## License

Curlee is licensed under the Apache License 2.0; see [LICENSE](LICENSE). Compiler output is not encumbered by that license: programs you write in Curlee, and the code, bytecode, bundles, and freestanding images the compiler emits from them, are yours and are not subject to Apache-2.0 as a result of being produced by Curlee. Runtime files you redistribute as part of Curlee itself remain under Apache-2.0.

Versions previously published under the prior MIT license retain those terms; the prior notice is preserved in [licenses/MIT-legacy.txt](licenses/MIT-legacy.txt), and those earlier MIT grants are not withdrawn. Contributions are accepted under the Developer Certificate of Origin (sign off with `git commit -s`); inbound contributions are licensed outbound under Apache-2.0, with no separate contributor license agreement.
