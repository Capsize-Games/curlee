# Curlee

![status: pre-alpha](https://img.shields.io/badge/status-pre--alpha-red)
[![license: proprietary](https://img.shields.io/badge/license-proprietary-red)](LICENSE)

Curlee is a C++23 implementation of a verification-first programming language. It checks contracts with Z3 before `run` or `build` proceeds. **No proof, no run.** The current language and target limits are documented in the [supported fragment](docs/Stability-and-Supported-Fragment.md) and [verification scope](docs/Verification-Scope.md).

Curlee is pre-alpha research software undergoing **production-readiness stabilization**. Expect language and toolchain changes. The repository is private and proprietary; see [LICENSE](LICENSE) and [LICENSE_SCOPE.md](LICENSE_SCOPE.md).

## Build and try it

The supported host is Linux; Windows and macOS are unsupported. Install CMake, Ninja, a C++23 compiler, `pkg-config`, and Z3 development files, then run:

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug --output-on-failure
build/linux-debug/curlee check examples/mvp_run_int.curlee
build/linux-debug/curlee run examples/mvp_run_int.curlee
```

The `check` command verifies a source file. `run` verifies first, then executes the supported VM subset. See [Getting Started](docs/Getting-Started.md), [Running Programs](docs/Running-Programs.md), and [platform support](docs/platform-support.md) for details and limits.

## Project status

The current workflows and known limits are described in the [supported fragment](docs/Stability-and-Supported-Fragment.md). Verification covers only the implemented model; hardware, external function bodies, the host, and toolchain remain outside a Curlee proof. The [verification roadmap](docs/verification-roadmap.md) records a concrete use case and rules for deciding scope.

The **Production support matrix** and **Exit-alpha criteria** in the [release checklist](docs/Release-Checklist-and-Versioning.md) are policy targets, not claims that those criteria have been met. Current work is tracked in the [JOE OS Driver-Port Language Support milestone](https://github.com/w4ffl35/curlee/milestone/1) and [Performance milestone](https://github.com/w4ffl35/curlee/milestone/2).

## Documentation and contributing

Maintained documentation is in [`docs/README.md`](docs/README.md). It includes the syntax, verification, execution, bundle, and platform references. The GitHub Wiki has been migrated; its page-level provenance is in [`docs/wiki-migration-history.md`](docs/wiki-migration-history.md).

See [CONTRIBUTING.md](CONTRIBUTING.md) for contribution guidance. Curlee is licensed under the proprietary terms in [LICENSE](LICENSE); no rights are granted without separate written permission.
