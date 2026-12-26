# Install smoke test (issue #388): a clean install prefix must run
# check/run/build on examples with no source-tree help.
#
# The working directory is a scratch dir (never the source root), and
# CURLEE_RUNTIME_DIR / CURLEE_STDLIB_ROOT are emptied, so the installed
# binaries prove they resolve the install layout
# (<prefix>/share/curlee/{runtime,stdlib}) on their own.
if(NOT DEFINED curlee_build_dir)
  message(FATAL_ERROR "curlee_build_dir not set")
endif()

if(NOT DEFINED curlee_source_dir)
  message(FATAL_ERROR "curlee_source_dir not set")
endif()

if(NOT DEFINED curlee_bindir)
  set(curlee_bindir "bin")
endif()

set(prefix "${curlee_build_dir}/install-smoke-prefix")
file(REMOVE_RECURSE "${prefix}")
file(MAKE_DIRECTORY "${prefix}")

set(workdir "${curlee_build_dir}/install-smoke-work")
file(REMOVE_RECURSE "${workdir}")
file(MAKE_DIRECTORY "${workdir}")

# Scrub source-tree overrides: the install layout must stand alone.
set(ENV{CURLEE_RUNTIME_DIR} "")
set(ENV{CURLEE_STDLIB_ROOT} "")

find_program(smoke_cc NAMES cc REQUIRED
  DOC "C toolchain for the installed hosted-exe link check")

macro(smoke_build_target _target)
  set(_cmd "${CMAKE_COMMAND}" --build "${curlee_build_dir}"
    --target "${_target}")
  if(DEFINED curlee_config AND NOT "${curlee_config}" STREQUAL "")
    list(APPEND _cmd --config "${curlee_config}")
  endif()
  execute_process(
    COMMAND ${_cmd}
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "build ${_target} failed (rc=${_rc})\n${_out}\n${_err}")
  endif()
endmacro()

smoke_build_target(curlee)
smoke_build_target(curlee_lsp)

set(install_cmd "${CMAKE_COMMAND}" --install "${curlee_build_dir}"
  --prefix "${prefix}")
if(DEFINED curlee_config AND NOT "${curlee_config}" STREQUAL "")
  list(APPEND install_cmd --config "${curlee_config}")
endif()

execute_process(
  COMMAND ${install_cmd}
  RESULT_VARIABLE rc
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err
  WORKING_DIRECTORY "${workdir}")
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "install failed (rc=${rc})\nstdout:\n${out}\nstderr:\n${err}")
endif()

set(curlee_bin "${prefix}/${curlee_bindir}/curlee")
if(NOT EXISTS "${curlee_bin}")
  message(FATAL_ERROR "expected installed binary at: ${curlee_bin}")
endif()

set(lsp_bin "${prefix}/${curlee_bindir}/curlee_lsp")
if(NOT EXISTS "${lsp_bin}")
  message(FATAL_ERROR "expected installed binary at: ${lsp_bin}")
endif()

macro(smoke_expect_ok _label)
  execute_process(
    COMMAND ${ARGN}
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err
    WORKING_DIRECTORY "${workdir}")
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR
      "smoke '${_label}' failed (rc=${_rc})\nstdout:\n${_out}\nstderr:\n${_err}")
  endif()
  message(STATUS "smoke ok: ${_label}")
endmacro()

macro(smoke_expect_rc _label _want_rc)
  execute_process(
    COMMAND ${ARGN}
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err
    WORKING_DIRECTORY "${workdir}")
  if(NOT _rc EQUAL ${_want_rc})
    message(FATAL_ERROR
      "smoke '${_label}' failed (rc=${_rc}, want ${_want_rc})\nstdout:\n${_out}\nstderr:\n${_err}")
  endif()
  message(STATUS "smoke ok: ${_label}")
endmacro()

smoke_expect_ok("installed curlee --help" "${curlee_bin}" --help)
file(WRITE "${workdir}/empty_stdin.txt" "")
execute_process(
  COMMAND "${lsp_bin}" --help
  INPUT_FILE "${workdir}/empty_stdin.txt"
  RESULT_VARIABLE _lsp_rc
  OUTPUT_VARIABLE _lsp_out
  ERROR_VARIABLE _lsp_err
  WORKING_DIRECTORY "${workdir}")
if(NOT _lsp_rc EQUAL 0)
  message(FATAL_ERROR
    "smoke 'installed curlee_lsp --help' failed (rc=${_lsp_rc})\nstdout:\n${_lsp_out}\nstderr:\n${_lsp_err}")
endif()
message(STATUS "smoke ok: installed curlee_lsp --help")

# check/run on plain examples (no imports, no runtime link).
smoke_expect_ok("check mvp_run_int"
  "${curlee_bin}" check "${curlee_source_dir}/examples/mvp_run_int.curlee")
smoke_expect_ok("run mvp_run_control_flow"
  "${curlee_bin}" run "${curlee_source_dir}/examples/mvp_run_control_flow.curlee")

# check/run on a runnable stdlib program: proves the installed default
# stdlib root resolves without --stdlib-root, at both check time
# (verifier) and run time (VM). (examples/linear_capability.curlee also
# imports std, but it declares no main and does not parse today, so the
# fixture below carries the stdlib run proof.)
smoke_expect_ok("check run_read_line (stdlib)"
  "${curlee_bin}" check "${curlee_source_dir}/tests/fixtures/run_read_line.curlee")
file(WRITE "${workdir}/smoke_stdin.txt" "hello install\n")
execute_process(
  COMMAND "${curlee_bin}" run --cap io.stdin
    "${curlee_source_dir}/tests/fixtures/run_read_line.curlee"
  INPUT_FILE "${workdir}/smoke_stdin.txt"
  RESULT_VARIABLE _stdin_rc
  OUTPUT_VARIABLE _stdin_out
  ERROR_VARIABLE _stdin_err
  WORKING_DIRECTORY "${workdir}")
if(NOT _stdin_rc EQUAL 0)
  message(FATAL_ERROR
    "smoke 'run run_read_line (stdlib)' failed (rc=${_stdin_rc})\nstdout:\n${_stdin_out}\nstderr:\n${_stdin_err}")
endif()
if(NOT _stdin_out STREQUAL "curlee run: result hello install\n")
  message(FATAL_ERROR
    "smoke 'run run_read_line (stdlib)' wrong output: '${_stdin_out}'")
endif()
message(STATUS "smoke ok: run run_read_line (stdlib)")

# build hosted-c, then link a hosted exe against the installed
# runtime: proves runtime discovery outside the source tree.
smoke_expect_ok("build hosted-c"
  "${curlee_bin}" build --target hosted-c -o
  "${workdir}/smoke_hosted.c"
  "${curlee_source_dir}/examples/mvp_run_int.curlee")
smoke_expect_ok("build --link hosted-exe"
  "${curlee_bin}" build --target hosted-exe --link -o
  "${workdir}/smoke_hosted_exe"
  "${curlee_source_dir}/examples/mvp_run_int.curlee")

# mvp_run_int returns 1 + 2, so the linked executable exits 3.
smoke_expect_rc("run linked hosted-exe" 3 "${workdir}/smoke_hosted_exe")
