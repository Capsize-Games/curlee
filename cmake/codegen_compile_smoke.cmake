# SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
# Compile-smoke test for the freestanding C codegen target.
#
# Usage:
#   cmake -Dcurlee_binary=<path to curlee>
#         -Dcurlee_fixture=<path to .curlee fixture>
#         -Dcurlee_cc=<freestanding C compiler, e.g. gcc>
#         -Dcurlee_workdir=<scratch dir for output .c>
#         -P cmake/codegen_compile_smoke.cmake
#
# Runs `curlee build -o - <fixture>`, writes the emitted C to a temp file,
# then compiles it with `gcc -ffreestanding -fno-builtin -nostdlib -c`.
# A successful freestanding compile is itself the primary test: it proves the
# emitted C depends only on freestanding headers (no libc, no libgcc).

if(NOT DEFINED curlee_binary)
  message(FATAL_ERROR "curlee_binary not set")
endif()
if(NOT DEFINED curlee_fixture)
  message(FATAL_ERROR "curlee_fixture not set")
endif()
if(NOT DEFINED curlee_cc)
  message(FATAL_ERROR "curlee_cc not set")
endif()
if(NOT DEFINED curlee_workdir)
  message(FATAL_ERROR "curlee_workdir not set")
endif()

# Extra target flags for the compile step. Defaults to the `curlee build
# --link` kernel flag set (-msse2 -ffp-contract=off: the boot stub enables
# SSE since issue #314). -ffp-contract=off pins the non-contracted IEEE
# arithmetic the VM's float opcodes compute (gcc's C default is
# -ffp-contract=fast, which may fuse `a * b + c` into an FMA).
if(NOT DEFINED curlee_extra_flags)
  set(curlee_extra_flags "-msse2;-ffp-contract=off")
endif()

get_filename_component(_base "${curlee_fixture}" NAME_WE)
set(_out_file "${curlee_workdir}/curlee_codegen_${_base}.c")

# 1. Emit C from the verified fixture.
execute_process(
  COMMAND "${curlee_binary}" build -o - "${curlee_fixture}"
  RESULT_VARIABLE _build_rc
  OUTPUT_VARIABLE _c_source
  ERROR_VARIABLE _build_err
)
if(NOT _build_rc EQUAL 0)
  message(FATAL_ERROR
    "curlee build failed for ${curlee_fixture}:\n${_build_err}")
endif()

file(WRITE "${_out_file}" "${_c_source}")

# 2. Compile the emitted C freestanding under strict C11. `-pedantic` turns
#    GNU extensions (empty unions, empty structs, void members) into errors so
#    any extension-dependent emission is a hard failure. -msse2
#    -ffp-contract=off mirror the `curlee build --link` flags: the boot stub
#    enables SSE (CR4.OSFXSR, issue #314), so SSE2 (e.g. 16-byte-aligned
#    `{0}` array zero-fills from issue #278) runs at boot.
execute_process(
  COMMAND "${curlee_cc}" -ffreestanding -fno-builtin -nostdlib -std=c11
    ${curlee_extra_flags} -Wall -Werror -pedantic -c "${_out_file}" -o "${_out_file}.o"
  RESULT_VARIABLE _cc_rc
  OUTPUT_VARIABLE _cc_out
  ERROR_VARIABLE _cc_err
)
if(NOT _cc_rc EQUAL 0)
  message(FATAL_ERROR
    "freestanding compile of ${_out_file} failed:\n${_cc_out}\n${_cc_err}")
endif()

message(STATUS "freestanding compile OK: ${curlee_fixture}")
