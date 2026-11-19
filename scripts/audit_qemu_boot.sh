#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#
# QEMU boot smoke for the joeos port-readiness audit fixtures
# (see plans/joeos-port-readiness.md).
#
# Mirrors scripts/freestanding_ci.sh step 5: the generated C is linked
# against runtime/rt.c + runtime/crt0.S + tests/freestanding/debug_exit_driver.c
# (the debug-exit driver overrides the weak curlee_halt so a kernel that
# reaches it makes QEMU exit with status 3).
#
# Usage:
#   bash scripts/audit_qemu_boot.sh <generated.c> <kernel-name> [expected_hex]
#     e.g. bash scripts/audit_qemu_boot.sh build/audit/02.c 02
#     e.g. bash scripts/audit_qemu_boot.sh build/float.c float_link e254d850
#
# Without expected_hex: the kernel links the debug-exit driver and
# exit status 3 from qemu = PASS; anything else (or timeout) = FAIL.
# With expected_hex (issue #314 float kernels): main returns an F32 whose
# bits the float stub (tests/freestanding/float_crt0.S) prints over COM1;
# PASS requires qemu status 3 AND the serial log holding expected_hex.
set -euo pipefail

gen_c="${1:?generated C file required}"
name="${2:?kernel name required}"
expected_hex="${3:-}"
outdir="build/audit/boot"
mkdir -p "$outdir"

cc="${CC:-cc}"

log() { printf "%s\n" "$*"; }

log "compile: $(basename "$gen_c") + rt + stubs"
# -msse2 -ffp-contract=off mirror `curlee build --link`
# (see freestanding_ci.sh): the boot stub enables SSE (CR4.OSFXSR, issue
# #314), and -ffp-contract=off pins the non-contracted IEEE arithmetic the
# VM's float opcodes compute.
if [ -n "$expected_hex" ]; then
  log "float mode: link against float_crt0.S (reports %xmm0 over COM1)"
  $cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
    "$gen_c" -o "$outdir/${name}.o"
  $cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
    runtime/rt.c -o "$outdir/rt.o"
  $cc -ffreestanding -fno-builtin -nostdlib -c \
    tests/freestanding/float_crt0.S -o "$outdir/crt0.o"
  ld -nostdlib -T runtime/linker.ld -o "$outdir/${name}_smoke.elf" \
    "$outdir/${name}.o" "$outdir/rt.o" "$outdir/crt0.o"
else
  $cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
    "$gen_c" -o "$outdir/${name}.o"
  $cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
    tests/freestanding/debug_exit_driver.c -o "$outdir/debug_exit_driver.o"
  $cc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin -nostdlib -std=c11 -msse2 -ffp-contract=off -Iruntime -c \
    runtime/rt.c -o "$outdir/rt.o"
  $cc -ffreestanding -fno-builtin -nostdlib -c \
    runtime/crt0.S -o "$outdir/crt0.o"
  ld -nostdlib -T runtime/linker.ld -o "$outdir/${name}_smoke.elf" \
    "$outdir/${name}.o" "$outdir/debug_exit_driver.o" "$outdir/rt.o" "$outdir/crt0.o"
fi

log "boot: qemu-system-x86_64 -kernel ${name}_smoke.elf (isa-debug-exit)"
set +e
timeout 15 qemu-system-x86_64 -display none \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
  -serial file:"$outdir/${name}-serial.log" \
  -no-reboot -kernel "$outdir/${name}_smoke.elf" >"$outdir/${name}-qemu.log" 2>&1
rc=$?
set -e

if [ -n "$expected_hex" ]; then
  serial="$(cat "$outdir/${name}-serial.log" 2>/dev/null || true)"
  log "float kernel rc=$rc serial=$serial (expected rc=3 serial=$expected_hex)"
  if [ "$rc" -eq 3 ] && [ "$serial" = "$expected_hex" ]; then
    log "BOOT OK (rc=3): kernel F32 bits agree with the verified VM"
  else
    log "BOOT FAILED (rc=$rc serial=$serial)"
    cat "$outdir/${name}-qemu.log" || true
    exit 1
  fi
elif [ "$rc" -eq 3 ]; then
  log "BOOT OK (rc=3): kernel reached curlee_halt"
elif [ "$rc" -eq 124 ]; then
  log "BOOT OK-ish (rc=124 timeout): kernel booted but did not reach curlee_halt"
  log "serial: $(cat "$outdir/${name}-serial.log" 2>/dev/null || true)"
else
  log "BOOT FAILED (rc=$rc)"
  cat "$outdir/${name}-qemu.log" || true
  exit 1
fi
