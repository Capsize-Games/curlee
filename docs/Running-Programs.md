# Running Programs

Curlee’s execution model is:

1) `curlee check` (static pipeline + verification)
2) `curlee run` (only if check passes)

The maintained [supported fragment](Stability-and-Supported-Fragment.md) and
[verification scope](Verification-Scope.md) describe current restrictions.

## Freestanding target (`curlee build`)

For the freestanding surface (`Phys<T>`, `extern fn`, see [Language Syntax](Language-Syntax.md)), execution is
**not** through the VM. The freestanding execution path is:

- `curlee build <entry.curlee>`: verify, then emit freestanding C (default `out.c`).
- `curlee build --target freestanding-c <entry.curlee>`: the default target; the flag
  exists for explicitness and forward compatibility.
- `curlee build --link -o kernel.elf <entry.curlee>`: emit C, compile it with
  `gcc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -c` (issue #291),
  assemble `runtime/crt0.S`, and link with
  `runtime/linker.ld` into a bootable x86-64 kernel ELF. `--arch i386` selects the separate 32-bit runtime.
  `--opt-level <0|1|2|3|s|z>` (or `-O<level>`) overrides the default `-O2`.
- `-o -` writes the C to stdout (not valid with `--link`).

## Hosted target (`curlee build --target hosted-c|hosted-exe`)

Hosted programs (no `Phys<T>`, no `extern fn`, no port I/O) compile to a
normal Linux executable through the host C toolchain, requiring only libc at
run time and no `curlee` binary:

- `curlee build --target hosted-c [-o out] <entry.curlee>`: verify, then emit hosted C.
- `curlee build --target hosted-exe --link -o <exe> <entry.curlee>`: emit hosted C,
  compile it with a plain `cc -O2 -std=c11` (no `-ffreestanding`, no `-nostdlib`,
  no boot stub, no linker script) together with `runtime/rt_hosted.c`, and link a native
  executable. `--opt-level` selects the optimization level as for kernels.
- `main` returns `Int` (used as the process exit status) or `Unit` (exit status 0).
  `print`, file/stdin/stdout, TTY, and seeded-RNG builtins lower to libc calls.

Capabilities are baked into the binary at build time and checked the same way as `run`:

- `--cap <capability>` (repeatable; `--capability` is an alias, `--cap=<capability>` the
  `=` form) grants a capability to the binary. Every capability the program requires must
  be baked; a missing grant fails with `capability not granted: <cap>` and a `--cap` hint.
  `phys.mem` is freestanding-only and is rejected for hosted targets.
- `--seed <n>` (or `--seed=<n>`) bakes the RNG seed. Baking `rng.seeded` without `--seed`
  fails with `missing RNG seed; pass --seed <n>`; a `--seed` without the baked capability
  is ignored, like `run`.
- At run time `CURLEE_CAPS` (comma/space-separated) may narrow the baked allowlist,
  never widen it.

Verification gate:

- `curlee build` runs the full pipeline first (lex → parse → resolve → type-check → verify).
- **No proof, no build**: on verification or codegen failure, nothing is emitted and the exit
  code is non-zero.

`phys.mem` capability:

- `phys.mem` is a real freestanding capability granting `Phys<T>` `read()`/`write()` MMIO
  access under `unsafe`. It is **not** v1-forbidden (it is not a Python-interop capability).
- The VM never runs freestanding programs: `curlee run` rejects `Phys`/`extern` bodies (the
  front-end emits `Phys is freestanding-only and not supported in the VM`). Use `curlee build`
  for the freestanding execution path.

qemu boot steps (hello-kernel):

```bash
./build/linux-debug/curlee build --link -o kernel.elf tests/codegen/kernel_hello.curlee
qemu-system-x86_64 -kernel kernel.elf
```

- The image carries a **multiboot2 header** (for GRUB) **and a PVH ELF note**
  (`XEN_ELFNOTE_PHYS32_ENTRY` in `.note.Xen`, for QEMU). The boot stub handles entry in 32-bit protected mode by switching to long mode,
  and also has a direct long-mode entry path. The headers are emitted by
  `runtime/crt0.S` and kept by `runtime/linker.ld`. Loader behavior depends on
  its version and boot protocol; use the repository boot smoke to validate it.
- `kernel_hello` prints `Hi` via the runtime's weak `curlee_putc` and halts deterministically
  via `curlee_halt`.
- The qemu smoke (CI `freestanding` job / `scripts/freestanding_ci.sh`) links a smoke-only
  driver that overrides the weak `curlee_putc`/`curlee_halt` to write to COM1 and QEMU's
  `isa-debug-exit` device, so a successful boot is asserted by exit status 3.

Bundle workflow (v1):

- `curlee bundle build ... <entry.curlee> <out.bundle>` produces a manifest and encoded bytecode artifact. The optional proof field is informational; it is not a solver certificate.
- `curlee bundle verify <out.bundle>` validates integrity.
- `curlee run --bundle <out.bundle> <entry.curlee>` executes bundled bytecode deterministically.

## Trust path (where a proof ends)

A proof covers Curlee's model of the source. It does not cover:

- the VM bytecode encoding of that model (`curlee run` path);
- the emitted C and its compilation by the host C compiler and
  linker (`curlee build` path);
- the bundle encoding (the proof field is informational, not a
  solver certificate);
- boot, hardware, drivers, extern bodies, the solver, and the
  toolchain (see [Assurance-Registry](Assurance-Registry.md)).

Correspondence evidence today: the VM/C differential corpus
(`curlee_verify_*` ctest cases compare the verifier's proof, the VM,
and the compiled-and-executed emitted C), the freestanding CI boot
smoke, and fixed-seed deterministic runs. Bounds-check correspondence
for array codegen is validated both ways: accesses the verifier proves
emit no guard, and accesses it leaves unproven emit
`curlee_bounds_guard` in the C and trap in the VM
(see [issue #343](https://github.com/Capsize-Games/curlee/issues/343)). No
new lowering or optimization lands without a validation argument.

## Determinism

Curlee’s VM is designed to be deterministic (see [Glossary](Glossary.md)): given the same bytecode and inputs, it produces the same results.

Seeded RNG is deterministic when both bytecode and seed are fixed:

- `__rng_next_int(max_exclusive, rng)` requires capability `rng.seeded`.
- `curlee run --seed <n> ...` provides deterministic RNG state for that run.
- Missing `--seed` with `rng.seeded` usage fails deterministically with a runtime error.
- `max_exclusive` must be `> 0`; otherwise runtime fails deterministically.

## Resource bounds (fuel)

Execution is resource-bounded via a **fuel** budget (see [Glossary](Glossary.md)). When fuel is exhausted, the VM halts deterministically.

By default, the CLI uses a fixed deterministic fuel budget (`10000`) when running bytecode.

You can override it:

`curlee run --fuel <n> <file.curlee>`

You can also pass deterministic RNG seed material:

`curlee run --seed <n> <file.curlee>`

If fuel is exhausted, `curlee run` fails with a runtime error message that includes `out of fuel`.

## Runtime errors and spans

Runtime failures include an error message and (when available) a source span (see [Glossary](Glossary.md)) derived from opcode span mapping.

Interactive reads are capability-gated:

- `__read_line(...)` requires `io.stdin`.
- Missing grants fail deterministically with a runtime capability error.
- `std.io.read_line(...)` is the stdlib API wrapper over `__read_line(...)`.
- EOF is deterministic and returns empty string (`""`).
- Over-limit lines fail deterministically with `stdin line too long`.

Terminal control is also capability-gated:

- `__tty_clear(...)`, `__tty_write_at(...)`, and `__tty_flush(...)` require `io.tty`.
- Missing `io.tty` grant fails deterministically with a capability error.
- `__tty_write_at(row, col, text, ...)` uses zero-based coordinates and enforces deterministic
	bounds (`0..999` for each axis).
- TTY output ordering is deterministic: entries are buffered in execution order and emitted only
	at `__tty_flush(...)`.

Filesystem effects are capability-gated:

- `__fs_read_text(path, ...)` requires `fs.read`.
- `__fs_write_text(path, content, ...)` requires `fs.write`.
- Path validation is deterministic and rejects invalid paths (absolute paths, traversal via `..`,
	and invalid/empty paths).
- Deterministic failure modes include:
	- `fs file not found`
	- `fs access denied`
	- `fs file too large`
	- `fs content too large`

## Experimental graphics backend (Linux)

Curlee supports an **experimental** Linux window backend in `run` mode:

- `curlee run --graphics=window --cap gfx.window <file.curlee>`

Rules:

- The backend is opt-in via `--graphics=window`.
- You must explicitly grant `gfx.window`; missing grant fails with a deterministic capability diagnostic.
- Runtime backend failures (init/present) are surfaced as deterministic runtime diagnostics.
- Bundled runs use the same capability gate:
	- `curlee run --graphics=window --cap gfx.window --bundle <file.bundle> <entry.curlee>`

Deterministic playback:

- For the same bytecode + inputs + capability set, graphics command playback is deterministic.
- The experimental backend emits a stable command stream (`init` then `present`) on successful runs.

## Structured diagnostics (v1)

Curlee supports structured diagnostic output for incident tooling:

`curlee <lex|parse|check|run|build> --diag-format <text|json> ...`

When `--diag-format json` is selected, each diagnostic is emitted as a single JSON object with stable fields:

- `kind` (always `diagnostic`)
- `severity` (`error`, `warning`, `note`)
- `message`
- `file`
- `span` (`null` or `{ "start": <byte>, "end": <byte> }`)
- `notes` (array of `{ "message", "span" }`)

This format is intended for log aggregation and deterministic post-processing.

## Profiling runbook (v1)

Curlee supports deterministic runtime profiling telemetry for `run` paths:

- `curlee run --profile ...`
- `curlee run --profile-format <text|json> ...`

Profile payload fields:

- `steps`
- `fuel_limit`
- `fuel_used`
- `fuel_remaining`
- `rng_seed` (`null`/`none` if unset)
- `ok`

Notes:

- Profile output is bounded and deterministic (no wall-clock timing fields).
- Profiling output is emitted for both success and runtime-failure outcomes.
- In text mode, profile records are emitted as `curlee profile: ...` lines.
- In JSON mode, profile records are emitted as a single `{"kind":"profile", ...}` object.

## Interop safety (Python)

Python interop is **not part of the Curlee v1 surface**.

- Source usage of `python_ffi.*` is rejected at compile/check time with a deterministic diagnostic.
- There is no supported `curlee run` path for Python execution in v1.
- Bundle/runtime enforcement also rejects:
	- bundle manifests that declare `python.ffi` / `python.sandbox`,
	- bundle bytecode containing the `PythonCall` opcode.

Design notes and post-v1 direction remain documented in [Python Interop (Future)](Python-Interop-%28Future%29.md).

## Notes

- Verification is separate from execution: a program that cannot be proven within the supported fragment is rejected.
- Capabilities (see [Glossary](Glossary.md)) are part of the long-term model; see [Stdlib and Capabilities](Stdlib-and-Capabilities.md).
- Versioning/deprecation guarantees for CLI/runtime behavior are defined in [Release Checklist and Versioning](Release-Checklist-and-Versioning.md).
