# Assurance registry

Everything a Curlee proof trusts without proving. Each row names the
assumption, its owner, what invalidates it, and the re-check that runs
after invalidation. A new trust assumption without a row here fails
review ([issue #344](https://github.com/Capsize-Games/curlee/issues/344)).

| Component | Assumption | Owner | Invalidated by | Re-check |
| --- | --- | --- | --- | --- |
| CPU semantics (x86-64, i386) | Integer and bitwise operations behave per the target ISA | Curlee maintainer | Target change or erratum affecting modeled ops | Codegen smoke corpus plus `scripts/verify_trunc_divmod.sh` |
| Boot chain (`runtime/crt0.S`, bootloader handoff) | Entry state matches what the VM model and codegen assume | Curlee maintainer | Any edit to `crt0.S` or handoff layout | `scripts/freestanding_ci.sh` including the boot smoke |
| Neighboring C drivers | C code beside a Curlee port preserves Curlee-owned memory and invariants | JOE OS driver owner | Driver edit touching shared regions | Port audit fixtures in `tests/audit/` |
| External function bodies | `extern fn` meets its contract and touches only listed `modifies` statics and physical ranges (ranges are trusted annotations, never proved) | External code owner | Body change or new `extern fn` | Contract re-check of callers plus trust-boundary review |
| Freestanding image authority (`curlee build`) | The deployed image exercises exactly the capabilities its signatures declare; host `--cap` grants are enforced for `run` and bundles but not at `build` time (issue #345) | Image integrator (deployment owner) | Adding effectful code or capabilities without updating the deployment's authority record | `curlee check` plus review of the declared `cap` signatures before flashing |
| Z3 solver and result parsing | Pinned solver answers are sound; parsing maps them correctly | Curlee maintainer | Z3 pin bump or solver-flag change | Full `ctest` verification suite on the pinned version |
| Host toolchain (C++/C compilers, linker) | Lowering and linking preserve verified-program semantics | Curlee maintainer | Toolchain upgrade or flag change | Rebuild plus `scripts/smoke.sh` on both presets |

Registry changes ship in the same change as the assumption they add.
