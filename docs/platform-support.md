# Platform support

Linux is the supported build and test host. This is an evidence boundary, not
a promise for every Linux distribution, architecture, or compiler. Windows
and macOS are currently unsupported and have no CI matrix.

The `linux-debug` and `linux-release` presets are configured for Linux. The
repository CI workflow uses self-hosted Linux x64 runners for its debug,
release, freestanding, and Z3 jobs. CMake warns when the host is not Linux;
that warning does not establish that other hosts work. The runtime also uses
POSIX executable-path facilities. See [`CMakePresets.json`](../CMakePresets.json),
[`CMakeLists.txt`](../CMakeLists.txt), [CI](../.github/workflows/ci.yml), and
[`src/vm/vm_helpers.h`](../src/vm/vm_helpers.h).

The freestanding output targets x86-64 or i386 kernel ELF formats; these are
output targets, not additional supported build hosts. `curlee build --link`
has a float-type restriction documented in the [supported fragment](Stability-and-Supported-Fragment.md).
The hosted output (`--target hosted-c|hosted-exe`) is a normal Linux executable:
hosted C plus `runtime/rt_hosted.c`, compiled and linked with the host C
toolchain against libc. It runs without the `curlee` binary.

A platform should be called supported only after its compiler/dependency
setup, clean configure and build, test suite, and documented CLI workflows
pass in CI on that platform.

The VM has a `bwrap` path for the Python sandbox, but v1 rejects the Python FFI
and sandbox capabilities; they are not part of the supported user surface. If
that sandbox capability is enabled in a later version, `bwrap` is a runtime
assumption that must be documented and tested. The C++ compiler/runtime does
not consume a Python service or shared Python runtime in its normal CLI path.
Python-related source is a disabled v1 interop boundary and a separate runner
protocol/test harness. No shared Capsize Python utility dependency was
identified in the current source; revisit this boundary if Python interop
becomes a supported feature.
