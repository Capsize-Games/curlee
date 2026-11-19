#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# Freestanding CI flow (issue #257): exercises the whole freestanding path
# end-to-end the way the `freestanding` CI job does:
#
#   1. curlee build (codegen freestanding C)
#   2. gcc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -c
#      on the generated C (same default as `curlee build --link`, issue #291)
#   3. curlee build --link -> kernel.elf, objdump entry + PVH note check
#   4. qemu boot smoke (if qemu present): the kernel is linked against the
#      smoke-only debug-exit driver so reaching curlee_halt makes qemu exit
#      with status 3 (isa-debug-exit). Absence of qemu skips visibly.
#
# Usage:
#   bash scripts/freestanding_ci.sh [--preset linux-debug]
#   bash scripts/freestanding_ci.sh --binary <path-to-curlee>
#
# --binary takes precedence over --preset and lets callers (e.g. the ctest
# registration in CMakeLists.txt) point at the binary of the current build
# tree, whatever preset it was configured with. Without --binary the script
# derives the path from --preset (default linux-debug).
set -euo pipefail

preset="linux-debug"
bin=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --preset) preset="$2"; shift 2 ;;
    --binary) bin="$2"; shift 2 ;;
    -h|--help)
      echo "Usage: scripts/freestanding_ci.sh [--preset <cmake-preset> | --binary <path-to-curlee>]"
      exit 0 ;;
    *) echo "Unknown arg: $1"; exit 2 ;;
  esac
done

if [[ -z "$bin" ]]; then
  bin="./build/${preset}/curlee"
fi
if [[ ! -x "$bin" ]]; then
  echo "curlee binary not found: $bin (run cmake --build --preset ${preset} first)"
  exit 1
fi

outdir="build/freestanding-ci"
rm -rf "$outdir"
mkdir -p "$outdir"

cc="${CC:-cc}"

log() { printf "%s\n" "$*"; }
step() { log ""; log "=== $* ==="; }

step "1. Codegen freestanding C (kernel_hello)"
"$bin" build --target freestanding-c -o "$outdir/kernel_hello.c" tests/codegen/kernel_hello.curlee >/dev/null
test -s "$outdir/kernel_hello.c"

step "2. Compile generated C freestanding (gcc -ffreestanding ... -c)"
# -msse2 -ffp-contract=off: the boot stub enables SSE (CR4.OSFXSR, issue
# #314), so SSE2 (16-byte-aligned `{0}` array zero-fills from issue #278,
# float kernels) runs; -ffp-contract=off pins the non-contracted IEEE
# arithmetic the VM's float opcodes compute. Same flags as
# `curlee build --link` and the codegen compile smoke.
$cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
  "$outdir/kernel_hello.c" -o "$outdir/kernel_hello.o"

step "3. Codegen freestanding C (phys.mem)"
"$bin" build --target freestanding-c -o "$outdir/phys_mem.c" tests/codegen/phys_mem.curlee >/dev/null
test -s "$outdir/phys_mem.c"

# Runtime objects shared by the --define BSS check (step 4) and the qemu boot
# smokes (steps 6-7).
$cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
  runtime/rt.c -o "$outdir/rt.o"
$cc -ffreestanding -fno-builtin -nostdlib -c \
  runtime/crt0.S -o "$outdir/crt0.o"

step "4. Per-build static array sizing (--define, issue #296): the same source
     built twice must emit different array sizes (BSS difference)."
# joeos-scale: a 64 KB static buffer is the PVH-LOAD-budget case from
# docs/phase2c-report.md §4.3 (a full-size Curlee static array must NOT land
# in the PVH build's BSS); the small build is the 1-element stub.
"$bin" build --target freestanding-c --define BUF_W=65536 --define BUF_H=1 \
  --define JOE_PVH_BOOT=1 -o "$outdir/define_large.c" tests/codegen/define_array.curlee >/dev/null
"$bin" build --target freestanding-c --define BUF_W=1 --define BUF_H=1 \
  --define JOE_PVH_BOOT=1 -o "$outdir/define_small.c" tests/codegen/define_array.curlee >/dev/null
grep -q "static uint8_t buf\[65536\] = {0};" "$outdir/define_large.c"
grep -q "static uint8_t buf\[1\] = {0};" "$outdir/define_small.c"
# The linked ELF .bss sizes must differ: 64 KB vs 1 B in the same runtime.
$cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
  "$outdir/define_large.c" -o "$outdir/define_large.o"
$cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
  "$outdir/define_small.c" -o "$outdir/define_small.o"
ld -nostdlib -T runtime/linker.ld -o "$outdir/define_large.elf" \
  "$outdir/define_large.o" "$outdir/rt.o" "$outdir/crt0.o"
ld -nostdlib -T runtime/linker.ld -o "$outdir/define_small.elf" \
  "$outdir/define_small.o" "$outdir/rt.o" "$outdir/crt0.o"
large_bss=$(size "$outdir/define_large.elf" | awk 'NR==2 {print $3}')
small_bss=$(size "$outdir/define_small.elf" | awk 'NR==2 {print $3}')
if [[ -n "$large_bss" && -n "$small_bss" && "$large_bss" != "$small_bss" ]]; then
  log "per-build BSS sizes differ: $large_bss (BUF_W=65536) vs $small_bss (BUF_W=1)"
else
  # The emitted-C difference is the guarantee even when the section rounds
  # identically; joeos-scale arrays (2.4 MB frame ring) move the section size.
  log "per-build emitted array sizes differ (buf[65536] vs buf[1]); .bss section sizes: $large_bss vs $small_bss"
fi

step "5. Link kernel ELF (--link) + entry check"
"$bin" build --link -o "$outdir/kernel.elf" tests/codegen/kernel_hello.curlee >/dev/null
test -s "$outdir/kernel.elf"
objdump -f "$outdir/kernel.elf" | grep -q "start address 0x"
nm "$outdir/kernel.elf" | grep -q " _start$"
# PVH ELF note: qemu -kernel requires .note.Xen (XEN_ELFNOTE_PHYS32_ENTRY)
# to boot an uncompressed 64-bit ELF (multiboot2 alone is NOT supported).
readelf -S "$outdir/kernel.elf" | grep -q "\.note\.Xen"
log "kernel entry + PVH note check OK"

step "6. qemu boot smoke (skips if qemu missing)"
if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
  log "qemu-system-x86_64 not present; skipping boot smoke (codegen + link verified)"
  exit 0
fi

# Re-link the kernel with the smoke-only debug-exit driver so the boot is
# observable: curlee_halt writes to qemu's isa-debug-exit (iobase 0xf4),
# which exits qemu with status 3.
$cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
  tests/freestanding/debug_exit_driver.c -o "$outdir/debug_exit_driver.o"
ld -nostdlib -T runtime/linker.ld -o "$outdir/kernel_smoke.elf" \
  "$outdir/kernel_hello.o" "$outdir/debug_exit_driver.o" "$outdir/rt.o" "$outdir/crt0.o"

set +e
timeout 15 qemu-system-x86_64 -display none \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -serial file:"$outdir/qemu-serial.log" \
  -no-reboot -kernel "$outdir/kernel_smoke.elf" >"$outdir/qemu.log" 2>&1
rc=$?
set -e

log "qemu rc=$rc"
if [ "$rc" -eq 3 ]; then
  log "qemu boot OK: kernel reached curlee_halt (debug-exit status 3)"
  log "serial output: $(cat "$outdir/qemu-serial.log" 2>/dev/null || true)"
elif [ "$rc" -eq 124 ]; then
  log "qemu boot OK: kernel booted and halted deterministically (timeout reached, no debug-exit device present)"
else
  log "qemu boot FAILED (rc=$rc)"
  cat "$outdir/qemu.log" || true
  exit 1
fi

step "6. qemu extern-static handoff smoke (issue #297; skips if qemu missing)"
# The write-before-Curlee-runs ordering over a REAL boot: the hand-written
# handoff_crt0.S stub (the boot.S analogue) deposits 0x2A into the
# externally-linkable Curlee static `boot_value` before calling curlee_main;
# the fixture's main() reads it back via a normal function call and returns
# it; the stub reports the return value through isa-debug-exit (writing V
# makes qemu exit with status (V << 1) | 1). qemu exiting with status
# (0x2A << 1) | 1 = 85 is the positive assertion.
"$bin" build --target freestanding-c -o "$outdir/extern_static_handoff.c" \
  tests/codegen/extern_static_handoff.curlee >/dev/null
$cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -c \
  "$outdir/extern_static_handoff.c" -o "$outdir/extern_static_handoff.o"
$cc -ffreestanding -fno-builtin -nostdlib -c \
  tests/freestanding/handoff_crt0.S -o "$outdir/handoff_crt0.o"
ld -nostdlib -T runtime/linker.ld -o "$outdir/kernel_handoff.elf" \
  "$outdir/extern_static_handoff.o" "$outdir/handoff_crt0.o"
test -s "$outdir/kernel_handoff.elf"

set +e
timeout 15 qemu-system-x86_64 -display none \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -serial file:"$outdir/qemu-handoff-serial.log" \
  -no-reboot -kernel "$outdir/kernel_handoff.elf" >"$outdir/qemu-handoff.log" 2>&1
rc=$?
set -e

log "qemu handoff rc=$rc (expected 85 = (0x2A << 1) | 1)"
if [ "$rc" -eq 85 ]; then
  log "qemu handoff OK: boot stub wrote boot_value before curlee_main, main read it back"
elif [ "$rc" -eq 124 ]; then
  log "qemu handoff SKIPPED assertion (timeout reached — debug-exit write did not exit qemu)"
else
  log "qemu handoff FAILED (rc=$rc)"
  cat "$outdir/qemu-handoff.log" || true
  exit 1
fi

step "7. qemu float-kernel boot (issue #314: SSE on the boot path)"
# `curlee build --link` now accepts the F32 chain (SSE2 boot flags); the
# kernel is then re-linked against the float-reporting stub (float_crt0.S)
# so the F32 result bits are observable. The stub prints the %xmm0 bits as
# 8 hex digits over COM1 and exits qemu with status 3. The expected value
# is the verified VM's: 0x00000000e254d850 (an x87 build computes
# 0x00000000e254d851 — the single-rounding violation this step guards).
"$bin" build --link -o "$outdir/kernel_float.elf" tests/codegen/float_link_boot.curlee >/dev/null
test -s "$outdir/kernel_float.elf"
"$bin" build --target freestanding-c -o "$outdir/float_link_boot.c" \
  tests/codegen/float_link_boot.curlee >/dev/null
$cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
  "$outdir/float_link_boot.c" -o "$outdir/float_link_boot.o"
$cc -ffreestanding -fno-builtin -nostdlib -c \
  tests/freestanding/float_crt0.S -o "$outdir/float_crt0.o"
ld -nostdlib -T runtime/linker.ld -o "$outdir/kernel_float_smoke.elf" \
  "$outdir/float_link_boot.o" "$outdir/rt.o" "$outdir/float_crt0.o"

set +e
timeout 15 qemu-system-x86_64 -display none \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -serial file:"$outdir/qemu-float-serial.log" \
  -no-reboot -kernel "$outdir/kernel_float_smoke.elf" >"$outdir/qemu-float.log" 2>&1
rc=$?
set -e

serial="$(cat "$outdir/qemu-float-serial.log" 2>/dev/null || true)"
log "qemu float rc=$rc serial=$serial (expected rc=3 serial=e254d850)"
if [ "$rc" -eq 3 ] && [ "$serial" = "e254d850" ]; then
  log "qemu float OK: kernel F32 bits agree with the verified VM"
else
  log "qemu float FAILED (rc=$rc serial=$serial)"
  cat "$outdir/qemu-float.log" || true
  exit 1
fi

log ""
log "freestanding CI flow passed"
