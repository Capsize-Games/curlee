# SPDX-License-Identifier: Apache-2.0
# Hosted link-and-execute smoke test for the curlee hosted runtime
# (runtime/rt_hosted.c + runtime/rt_hosted.h).
#
# Usage:
#   cmake -Dcurlee_cc=<hosted C compiler, e.g. gcc>
#         -Dcurlee_rt_dir=<directory containing rt_hosted.c and rt_hosted.h>
#         -Dcurlee_workdir=<scratch dir>
#         -P cmake/hosted_link_smoke.cmake
#
# Verifies the hosted-exe acceptance criteria:
#   1. rt_hosted.c compiles under a normal hosted `cc` invocation with the
#      repo's warning policy (-Wall -Wextra -Wpedantic) + -Werror — i.e.
#      with NO -ffreestanding, NO -fno-builtin, NO -nostdlib.
#   2. rt_hosted.h includes cleanly from both C and C++ (the extern "C"
#      guard), so generated hosted C and host test drivers can share it.
#   3. A hosted executable links with a normal `cc` link — NO -nostdlib,
#      NO boot stub (crt0.S), NO linker script — runs to completion, and
#      produces the exact expected stdout with exit status 0. This pins
#      the hosted link shape (libc-backed runtime, plain `cc` link).
#   4. The panic path reports the message on stderr and exits non-zero
#      (this is also the bounds-guard failure path: emitted guards lower
#      to curlee_panic).

if(NOT DEFINED curlee_cc)
  message(FATAL_ERROR "curlee_cc not set")
endif()
if(NOT DEFINED curlee_rt_dir)
  message(FATAL_ERROR "curlee_rt_dir not set")
endif()
if(NOT DEFINED curlee_workdir)
  message(FATAL_ERROR "curlee_workdir not set")
endif()

file(MAKE_DIRECTORY "${curlee_workdir}")

set(_rt_obj "${curlee_workdir}/rt_hosted.o")
set(_hello_c "${curlee_workdir}/hosted_hello.c")
set(_hello_exe "${curlee_workdir}/hosted_hello")
set(_panic_c "${curlee_workdir}/hosted_panic.c")
set(_panic_exe "${curlee_workdir}/hosted_panic")

# 1. Compile the hosted runtime with a plain hosted cc invocation.
execute_process(
  COMMAND "${curlee_cc}" -O2 -std=c11
    -Wall -Wextra -Wpedantic -Werror -c "${curlee_rt_dir}/rt_hosted.c" -o "${_rt_obj}"
  RESULT_VARIABLE _cc_rc
  OUTPUT_VARIABLE _cc_out
  ERROR_VARIABLE _cc_err
)
if(NOT _cc_rc EQUAL 0)
  message(FATAL_ERROR
    "hosted compile of rt_hosted.c failed:\n${_cc_out}\n${_cc_err}")
endif()

# 2. The header must include cleanly from C and from C++.
file(WRITE "${curlee_workdir}/include_check.c" [[
#include "rt_hosted.h"
int main(void)
{
    (void)curlee_fs_path_valid("x", 1);
    return 0;
}
]])
execute_process(
  COMMAND "${curlee_cc}" -std=c11
    -Wall -Wextra -Wpedantic -Werror -I "${curlee_rt_dir}"
    -c "${curlee_workdir}/include_check.c" -o "${curlee_workdir}/include_check_c.o"
  RESULT_VARIABLE _inc_c_rc
  OUTPUT_VARIABLE _inc_c_out
  ERROR_VARIABLE _inc_c_err
)
if(NOT _inc_c_rc EQUAL 0)
  message(FATAL_ERROR
    "rt_hosted.h failed to compile from C:\n${_inc_c_out}\n${_inc_c_err}")
endif()

file(WRITE "${curlee_workdir}/include_check.cpp" [[
#include "rt_hosted.h"
int main()
{
    (void)curlee_fs_path_valid("x", 1);
    return 0;
}
]])
execute_process(
  COMMAND "${curlee_cc}" -std=c++17
    -Wall -Wextra -Wpedantic -Werror -I "${curlee_rt_dir}"
    -c "${curlee_workdir}/include_check.cpp" -o "${curlee_workdir}/include_check_cpp.o"
  RESULT_VARIABLE _inc_cxx_rc
  OUTPUT_VARIABLE _inc_cxx_out
  ERROR_VARIABLE _inc_cxx_err
)
if(NOT _inc_cxx_rc EQUAL 0)
  message(FATAL_ERROR
    "rt_hosted.h failed to compile from C++:\n${_inc_cxx_out}\n${_inc_cxx_err}")
endif()

# 3. Link-and-execute with a normal cc link (no -nostdlib, no crt0, no
#    linker script). The driver mimics the hosted codegen shape: a
#    curlee_main entry point reached through the normal hosted main,
#    printing via the hosted runtime (curlee_print_str appends '\n').
file(WRITE "${_hello_c}" [[
#include "rt_hosted.h"

static int curlee_main(void)
{
    curlee_print_str(curlee_str_from_cstr("hosted-hello"));
    return 0;
}

int main(void)
{
    curlee_hosted_init("io.stdout", 0, 0);
    return curlee_main();
}
]])

execute_process(
  COMMAND "${curlee_cc}" -O2 -std=c11
    -Wall -Wextra -Wpedantic -Werror -I "${curlee_rt_dir}"
    "${_hello_c}" "${_rt_obj}" -o "${_hello_exe}"
  RESULT_VARIABLE _ld_rc
  OUTPUT_VARIABLE _ld_out
  ERROR_VARIABLE _ld_err
)
if(NOT _ld_rc EQUAL 0)
  message(FATAL_ERROR
    "hosted link of hosted_hello failed (must use plain cc, no -nostdlib):\n${_ld_out}\n${_ld_err}")
endif()

execute_process(
  COMMAND "${_hello_exe}"
  RESULT_VARIABLE _run_rc
  OUTPUT_VARIABLE _run_out
  ERROR_VARIABLE _run_err
)
if(NOT _run_rc EQUAL 0)
  message(FATAL_ERROR
    "hosted_hello exited with status ${_run_rc}, expected 0:\nstdout: ${_run_out}\nstderr: ${_run_err}")
endif()
if(NOT _run_out STREQUAL "hosted-hello\n")
  message(FATAL_ERROR
    "hosted_hello stdout mismatch, expected 'hosted-hello\\n', got: '${_run_out}'")
endif()

# 4. Panic path: message on stderr, non-zero exit.
file(WRITE "${_panic_c}" [[
#include "rt_hosted.h"

int main(void)
{
    curlee_panic("boom-guard");
    return 0;
}
]])

execute_process(
  COMMAND "${curlee_cc}" -O2 -std=c11
    -Wall -Wextra -Wpedantic -Werror -I "${curlee_rt_dir}"
    "${_panic_c}" "${_rt_obj}" -o "${_panic_exe}"
  RESULT_VARIABLE _pld_rc
  OUTPUT_VARIABLE _pld_out
  ERROR_VARIABLE _pld_err
)
if(NOT _pld_rc EQUAL 0)
  message(FATAL_ERROR
    "hosted link of hosted_panic failed:\n${_pld_out}\n${_pld_err}")
endif()

execute_process(
  COMMAND "${_panic_exe}"
  RESULT_VARIABLE _panic_rc
  OUTPUT_VARIABLE _panic_out
  ERROR_VARIABLE _panic_err
)
if(_panic_rc EQUAL 0)
  message(FATAL_ERROR "hosted_panic exited 0, expected non-zero")
endif()
if(NOT _panic_err MATCHES "boom-guard")
  message(FATAL_ERROR
    "hosted_panic stderr missing 'boom-guard', got: '${_panic_err}'")
endif()

message(STATUS "hosted runtime link smoke OK: compile, C/C++ include, hello stdout+exit 0, panic stderr+non-zero exit")
